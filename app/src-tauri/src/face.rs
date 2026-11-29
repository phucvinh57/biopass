//! The user's enrolled faces: the ones saved in the store
//! (/var/lib/biopass/users/<uid>/faces) and the ones captured or removed
//! since the last Save, which wait in memory (store::PendingState) and never
//! touch the disk before biopass-store writes them.

use base64::{engine::general_purpose, Engine as _};
use serde::Serialize;
use tauri::State;

use crate::store::{self, Pending, PendingState, MAX_FACES};

#[derive(Debug, Serialize, Clone, PartialEq, specta::Type)]
pub struct FaceEntry {
    pub name: String,
    /// Captured but not saved yet.
    pub pending: bool,
}

/// Saved faces not marked for removal, then unsaved captures.
fn merged_faces(saved: &[String], pending: &Pending) -> Vec<FaceEntry> {
    let saved = saved
        .iter()
        .filter(|name| !pending.removed.contains(*name))
        .map(|name| FaceEntry {
            name: name.clone(),
            pending: false,
        });
    let added = pending.added.iter().map(|(name, _)| FaceEntry {
        name: name.clone(),
        pending: true,
    });
    saved.chain(added).collect()
}

#[tauri::command]
#[specta::specta]
pub fn list_faces(pending: State<'_, PendingState>) -> Result<Vec<FaceEntry>, String> {
    let snap = store::snapshot()?;
    Ok(merged_faces(&snap.faces, &pending.lock()))
}

/// Adds a captured face to the unsaved ones. Errors when the store would
/// then hold more faces than biopass-store accepts.
pub fn add_pending_face(
    saved: &[String],
    pending: &mut Pending,
    name: String,
    jpeg: Vec<u8>,
) -> Result<(), String> {
    let faces = merged_faces(saved, pending);
    if faces.len() >= MAX_FACES {
        return Err(format!(
            "You can enroll at most {MAX_FACES} faces. Remove one first."
        ));
    }
    if !store::is_face_name(&name) || faces.iter().any(|f| f.name == name) {
        return Err(format!("Cannot use the face name {name}"));
    }
    pending.added.push((name, jpeg));
    Ok(())
}

/// Removes a face: an unsaved capture is forgotten, a saved one is removed
/// from the store by the next Save.
fn remove_face(saved: &[String], pending: &mut Pending, name: &str) -> Result<(), String> {
    if let Some(i) = pending.added.iter().position(|(n, _)| n == name) {
        pending.added.remove(i);
        return Ok(());
    }
    if !saved.iter().any(|n| n == name) {
        return Err(format!("Not a face image: {name}"));
    }
    pending.removed.insert(name.to_string());
    Ok(())
}

#[tauri::command]
#[specta::specta]
pub fn delete_face(pending: State<'_, PendingState>, name: String) -> Result<(), String> {
    let snap = store::snapshot()?;
    remove_face(&snap.faces, &mut pending.lock(), &name)
}

fn data_url(name: &str, bytes: &[u8]) -> String {
    let mime = if name.to_ascii_lowercase().ends_with(".png") {
        "image/png"
    } else {
        "image/jpeg"
    };
    format!(
        "data:{mime};base64,{}",
        general_purpose::STANDARD.encode(bytes)
    )
}

/// A face image as a data: URL, from memory (unsaved) or the store. The
/// webview has no file access to either.
#[tauri::command]
#[specta::specta]
pub fn get_face_image(pending: State<'_, PendingState>, name: String) -> Result<String, String> {
    if let Some((_, bytes)) = pending.lock().added.iter().find(|(n, _)| *n == name) {
        return Ok(data_url(&name, bytes));
    }
    let bytes = store::snapshot()?.read_face(&name)?;
    Ok(data_url(&name, &bytes))
}

/// Same rule as auth's biopass::hasImageExtension (core/auth_config.h), so
/// the app lists exactly the faces auth matches against: .jpg, .jpeg or .png
/// (ASCII case-insensitive) after a non-empty stem.
pub(crate) fn has_image_extension(name: &[u8]) -> bool {
    let Some(dot) = name.iter().rposition(|&b| b == b'.') else {
        return false;
    };
    if dot == 0 {
        return false;
    }
    let ext = &name[dot + 1..];
    [&b"jpg"[..], b"jpeg", b"png"]
        .iter()
        .any(|want| ext.eq_ignore_ascii_case(want))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn names(faces: &[FaceEntry]) -> Vec<(&str, bool)> {
        faces.iter().map(|f| (f.name.as_str(), f.pending)).collect()
    }

    fn saved() -> Vec<String> {
        vec!["a.jpg".to_string(), "b.png".to_string()]
    }

    #[test]
    fn list_is_saved_minus_removed_plus_captured() {
        let mut pending = Pending::default();
        assert_eq!(
            names(&merged_faces(&saved(), &pending)),
            [("a.jpg", false), ("b.png", false)]
        );

        add_pending_face(&saved(), &mut pending, "face_1.jpg".into(), vec![1]).unwrap();
        remove_face(&saved(), &mut pending, "a.jpg").unwrap();
        assert_eq!(
            names(&merged_faces(&saved(), &pending)),
            [("b.png", false), ("face_1.jpg", true)]
        );
    }

    #[test]
    fn removing_a_capture_forgets_it() {
        let mut pending = Pending::default();
        add_pending_face(&saved(), &mut pending, "face_1.jpg".into(), vec![1]).unwrap();
        remove_face(&saved(), &mut pending, "face_1.jpg").unwrap();
        assert!(pending.added.is_empty());
        // Nothing to remove from the store for it.
        assert!(pending.removed.is_empty());
    }

    #[test]
    fn only_listed_faces_can_be_removed() {
        let mut pending = Pending::default();
        for name in ["missing.jpg", "../config.yaml", "/etc/passwd", ""] {
            assert!(remove_face(&saved(), &mut pending, name).is_err(), "{name}");
        }
        assert!(pending.removed.is_empty());
    }

    #[test]
    fn captures_need_a_new_valid_name() {
        let mut pending = Pending::default();
        for name in ["a.jpg", "../x.jpg", "x.txt", ".x.jpg"] {
            assert!(
                add_pending_face(&saved(), &mut pending, name.into(), vec![1]).is_err(),
                "{name}"
            );
        }
        add_pending_face(&saved(), &mut pending, "c.jpg".into(), vec![1]).unwrap();
        assert!(add_pending_face(&saved(), &mut pending, "c.jpg".into(), vec![1]).is_err());
    }

    #[test]
    fn face_count_is_capped() {
        let saved: Vec<String> = (0..MAX_FACES - 1).map(|i| format!("f{i}.jpg")).collect();
        let mut pending = Pending::default();
        add_pending_face(&saved, &mut pending, "new_1.jpg".into(), vec![1]).unwrap();
        assert!(add_pending_face(&saved, &mut pending, "new_2.jpg".into(), vec![1]).is_err());
        // Removing a saved one makes room.
        remove_face(&saved, &mut pending, "f0.jpg").unwrap();
        add_pending_face(&saved, &mut pending, "new_2.jpg".into(), vec![1]).unwrap();
    }

    #[test]
    fn data_url_mime_follows_the_extension() {
        assert_eq!(data_url("a.jpg", b"abc"), "data:image/jpeg;base64,YWJj");
        assert!(data_url("a.PNG", b"abc").starts_with("data:image/png;base64,"));
    }

    /// Same table as auth's face_image_name test, so app and auth list the
    /// same faces.
    #[test]
    fn image_names_match_auth_table() {
        let table = include_str!("../../../auth/test/face_image_name/cases.txt");
        let mut cases = 0;
        for line in table.lines() {
            if line.is_empty() || line.starts_with('#') {
                continue;
            }
            let (name, want) = line.split_once(' ').expect("<name> <1|0>");
            let want = match want {
                "1" => true,
                "0" => false,
                _ => panic!("bad line: {line}"),
            };
            assert_eq!(has_image_extension(name.as_bytes()), want, "{name}");
            cases += 1;
        }
        assert!(cases > 0);
    }
}
