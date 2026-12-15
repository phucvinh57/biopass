use std::ffi::{c_void, CStr, CString};
use std::os::raw::c_char;

#[link(name = "biopass_fingerprint")]
extern "C" {
    fn fingerprint_auth_new() -> *mut c_void;
    fn fingerprint_auth_free(auth: *mut c_void);
    fn fingerprint_is_available(auth: *mut c_void) -> bool;
    fn fingerprint_list_enrolled_fingers(
        auth: *mut c_void,
        username: *const c_char,
        count: *mut i32,
    ) -> *mut *mut c_char;

    fn fingerprint_free_string_array(array: *mut *mut c_char, count: i32);

    fn fingerprint_enroll(
        auth: *mut c_void,
        username: *const c_char,
        finger_name: *const c_char,
        callback: Option<
            unsafe extern "C" fn(done: bool, status: *const c_char, user_data: *mut c_void),
        >,
        user_data: *mut c_void,
    ) -> bool;

    fn fingerprint_remove_finger(
        auth: *mut c_void,
        username: *const c_char,
        finger_name: *const c_char,
    ) -> bool;
}

/// Owns a C++ `biopass::FingerprintAuth`. `inner` may be null when its
/// constructor threw; every C entry point checks for that.
pub struct FingerprintAuth {
    inner: *mut c_void,
}

impl FingerprintAuth {
    pub fn new() -> Self {
        // SAFETY: no arguments; the result is freed once, in Drop.
        let inner = unsafe { fingerprint_auth_new() };
        FingerprintAuth { inner }
    }

    pub fn is_available(&self) -> bool {
        // SAFETY: `inner` is null or the live object from `new`.
        unsafe { fingerprint_is_available(self.inner) }
    }

    pub fn list_enrolled_fingers(&self, username: &str) -> Result<Vec<String>, String> {
        let username_c = CString::new(username).map_err(|_| "Invalid username".to_string())?;

        let mut count = 0i32;
        // SAFETY: both pointers outlive the call, and the string ends in NUL.
        let array = unsafe {
            fingerprint_list_enrolled_fingers(self.inner, username_c.as_ptr(), &mut count)
        };

        // count is -1 when fprintd couldn't be asked. That must not look like
        // "no fingers", enroll's duplicate check relies on the list.
        if count < 0 {
            return Err("Failed to read enrolled fingerprints from fprintd".to_string());
        }
        if array.is_null() {
            return Ok(Vec::new());
        }

        let mut result = Vec::new();

        for i in 0..count {
            // SAFETY: `array` holds `count` entries, each a C string or null.
            let ptr = unsafe { *array.add(i as usize) };
            if !ptr.is_null() {
                // SAFETY: a non-null entry is a NUL-terminated string.
                let finger_name = unsafe { CStr::from_ptr(ptr) }.to_string_lossy().to_string();
                result.push(finger_name);
            }
        }

        // SAFETY: `array` and `count` are what the list call returned, freed once.
        unsafe {
            fingerprint_free_string_array(array, count);
        }

        Ok(result)
    }

    pub fn enroll(
        &self,
        username: &str,
        finger_name: &str,
        app_handle: &tauri::AppHandle,
    ) -> Result<bool, String> {
        let username_c = CString::new(username).map_err(|_| "Invalid username".to_string())?;
        let finger_name_c =
            CString::new(finger_name).map_err(|_| "Invalid finger name".to_string())?;

        // SAFETY (for the caller): `user_data` must point to a live AppHandle
        // and `status` to a C string.
        unsafe extern "C" fn enroll_callback(
            done: bool,
            status: *const c_char,
            user_data: *mut c_void,
        ) {
            use tauri::Emitter;
            let app = &*(user_data as *const tauri::AppHandle);
            let status_str = CStr::from_ptr(status).to_string_lossy().into_owned();

            #[derive(serde::Serialize, Clone)]
            struct ProgressPayload {
                done: bool,
                status: String,
            }

            app.emit(
                "fingerprint-enroll-status",
                ProgressPayload {
                    done,
                    status: status_str,
                },
            )
            .ok();
        }

        // SAFETY: fingerprint_enroll only calls the callback before it returns,
        // so `app_handle` outlives every use of `user_data`. The callback only
        // reads through the pointer.
        let success = unsafe {
            fingerprint_enroll(
                self.inner,
                username_c.as_ptr(),
                finger_name_c.as_ptr(),
                Some(enroll_callback),
                app_handle as *const tauri::AppHandle as *mut c_void,
            )
        };

        Ok(success)
    }

    pub fn remove_finger(&self, username: &str, finger_name: &str) -> Result<bool, String> {
        let username_c = CString::new(username).map_err(|_| "Invalid username".to_string())?;
        let finger_name_c =
            CString::new(finger_name).map_err(|_| "Invalid finger name".to_string())?;

        // SAFETY: both strings outlive the call.
        let success = unsafe {
            fingerprint_remove_finger(self.inner, username_c.as_ptr(), finger_name_c.as_ptr())
        };

        Ok(success)
    }
}

impl Default for FingerprintAuth {
    fn default() -> Self {
        Self::new()
    }
}

impl Drop for FingerprintAuth {
    fn drop(&mut self) {
        // SAFETY: `inner` came from fingerprint_auth_new and is not used again.
        unsafe {
            fingerprint_auth_free(self.inner);
        }
    }
}
