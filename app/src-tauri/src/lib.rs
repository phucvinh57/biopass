pub mod bindings;
pub mod blocking;
pub mod config;
pub mod face;
pub mod face_session;
pub mod fingerprint;
pub mod fingerprint_ffi;
#[cfg(test)]
mod golden;
pub mod keyring;
pub mod models;
pub mod paths;
pub mod pkexec;
pub mod store;
pub mod system;

use face_session::PreviewState;
use store::PendingState;

#[cfg_attr(mobile, tauri::mobile_entry_point)]
pub fn run() {
    tauri::Builder::default()
        .plugin(tauri_plugin_opener::init())
        .plugin(tauri_plugin_dialog::init())
        .manage(PreviewState::default())
        .manage(PendingState::default())
        .setup(|_app| {
            #[cfg(target_os = "linux")]
            {
                // The webview needs no browser permissions: the camera preview
                // is captured natively and streamed as JPEG over IPC. Deny
                // every request (camera, mic, geolocation, notifications, ...).
                use tauri::Manager;
                use webkit2gtk::{PermissionRequestExt, WebViewExt};
                if let Some(window) = _app.get_webview_window("main") {
                    let _ = window.with_webview(|webview| {
                        webview.inner().connect_permission_request(
                            |_view, request: &webkit2gtk::PermissionRequest| {
                                request.deny();
                                true
                            },
                        );
                    });
                }
            }

            Ok(())
        })
        .invoke_handler(bindings::builder().invoke_handler())
        .run(tauri::generate_context!())
        .expect("error while running tauri application");
}
