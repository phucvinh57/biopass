//! The root-owned store (/var/lib/biopass, see auth/core/user_store.h). The
//! app reads users/<uid> through an ACL. Only `pkexec biopass-store` writes it,
//! one request per Save. Unsaved changes wait in memory (`PendingState`).

use std::collections::{BTreeMap, BTreeSet};
use std::fs;
use std::io::{self, Read, Write};
use std::path::{Path, PathBuf};
use std::sync::{Mutex, MutexGuard};

use serde::{Deserialize, Serialize};
use tauri::{AppHandle, Manager, State};

use crate::blocking::run_blocking;
use crate::config::{self, BiopassConfig, IrCalibration};
use crate::models::{self, CustomModels};
use crate::pkexec;
use crate::system::get_current_username;

pub const STORE_ROOT: &str = "/var/lib/biopass";
const STORE_TOOL: &str = "/usr/libexec/biopass/biopass-store";
const TASK: &str = "Save";

// Same bounds as auth/core/user_store.h and store_request.h.
const MAX_META_BYTES: u64 = 4096;
const MAX_CONFIG_BYTES: u64 = 1 << 20;
const MAX_MODELS_YAML_BYTES: u64 = 256 << 10;
pub const MAX_FACES: usize = 64;
pub const MAX_FACE_BYTES: usize = 32 << 20;
const MAX_REQUEST_BYTES: usize = 64 << 20;

pub const SAVE_CANCELLED: &str = pkexec::CANCELLED;
pub const SAVE_CONFLICT: &str =
    "Your settings were changed somewhere else. Reload them and try again.";

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, specta::Type)]
#[serde(rename_all = "lowercase")]
pub enum StoreState {
    Absent,
    Ok,
    /// Written for another account name (the uid was reused).
    Stale,
    Unreadable,
}

#[derive(Deserialize)]
struct Meta {
    username: String,
    generation: u64,
}

/// One read of the store. Everything but `state` is empty unless it is Ok.
#[derive(Debug)]
pub struct Snapshot {
    pub state: StoreState,
    pub generation: u64,
    pub config: Option<String>,
    pub models: Option<String>,
    pub faces: Vec<String>,
    dir: PathBuf,
}

impl Snapshot {
    fn empty(state: StoreState, dir: PathBuf) -> Self {
        Snapshot {
            state,
            generation: 0,
            config: None,
            models: None,
            faces: Vec::new(),
            dir,
        }
    }

    pub fn read_face(&self, name: &str) -> Result<Vec<u8>, String> {
        if !self.faces.iter().any(|f| f == name) {
            return Err(format!("Not a saved face: {name}"));
        }
        read_capped(&self.dir.join("faces").join(name), MAX_FACE_BYTES as u64)
            .map_err(|e| format!("Failed to read {name}: {e}"))
    }

    pub fn config(&self) -> Result<BiopassConfig, String> {
        match &self.config {
            Some(text) => config::parse_config(text)
                .map_err(|e| format!("{}: {e}", self.dir.join("config.yaml").display())),
            None => Ok(BiopassConfig::default()),
        }
    }

    pub fn custom_models(&self) -> Result<CustomModels, String> {
        match &self.models {
            Some(text) => models::parse_models_yaml(text)
                .map_err(|e| format!("{}: {e}", self.dir.join("models.yaml").display())),
            None => Ok(CustomModels::new()),
        }
    }
}

/// A regular file (never a symlink) of at most `max` bytes.
fn read_capped(path: &Path, max: u64) -> io::Result<Vec<u8>> {
    let meta = fs::symlink_metadata(path)?;
    if !meta.file_type().is_file() || meta.len() > max {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            "not a regular file of the expected size",
        ));
    }
    let mut out = Vec::new();
    fs::File::open(path)?.take(max + 1).read_to_end(&mut out)?;
    if out.len() as u64 > max {
        return Err(io::Error::new(io::ErrorKind::InvalidData, "file too large"));
    }
    Ok(out)
}

fn read_text(path: &Path, max: u64) -> io::Result<Option<String>> {
    match read_capped(path, max) {
        Ok(bytes) => String::from_utf8(bytes)
            .map(Some)
            .map_err(|e| io::Error::new(io::ErrorKind::InvalidData, e)),
        Err(e) if e.kind() == io::ErrorKind::NotFound => Ok(None),
        Err(e) => Err(e),
    }
}

/// Same rule as auth's isFaceName (core/user_store.h): 1-64 characters of
/// [A-Za-z0-9_.-], not starting with a dot, with an image extension.
pub fn is_face_name(name: &str) -> bool {
    (1..=64).contains(&name.len())
        && !name.starts_with('.')
        && name
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || matches!(b, b'_' | b'.' | b'-'))
        && has_image_extension(name.as_bytes())
}

/// Must match auth's biopass::hasImageExtension (core/auth_config.h).
fn has_image_extension(name: &[u8]) -> bool {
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

fn list_faces(dir: &Path) -> io::Result<Vec<String>> {
    let entries = match fs::read_dir(dir) {
        Ok(entries) => entries,
        Err(e) if e.kind() == io::ErrorKind::NotFound => return Ok(Vec::new()),
        Err(e) => return Err(e),
    };
    let mut names = Vec::new();
    for entry in entries {
        let entry = entry?;
        // DirEntry::file_type does not follow symlinks.
        if !entry.file_type()?.is_file() {
            continue;
        }
        if let Some(name) = entry.file_name().to_str().filter(|n| is_face_name(n)) {
            names.push(name.to_string());
        }
    }
    names.sort();
    // As the helper: a store with more faces than the limit has none.
    if names.len() > MAX_FACES {
        names.clear();
    }
    Ok(names)
}

pub fn read_store(root: &Path, uid: u32, username: &str) -> Snapshot {
    let dir = root.join("users").join(uid.to_string());
    let meta = match read_text(&dir.join("meta.yaml"), MAX_META_BYTES) {
        Ok(Some(text)) => yaml_serde::from_str::<Meta>(&text).ok(),
        Ok(None) => {
            // No meta.yaml: no store, unless the directory is there anyway.
            let state = match fs::symlink_metadata(&dir) {
                Err(e) if e.kind() == io::ErrorKind::NotFound => StoreState::Absent,
                _ => StoreState::Unreadable,
            };
            return Snapshot::empty(state, dir);
        }
        Err(_) => None,
    };
    let Some(meta) = meta else {
        return Snapshot::empty(StoreState::Unreadable, dir);
    };
    if meta.username != username {
        return Snapshot::empty(StoreState::Stale, dir);
    }
    let read = || -> io::Result<Snapshot> {
        Ok(Snapshot {
            state: StoreState::Ok,
            generation: meta.generation,
            config: read_text(&dir.join("config.yaml"), MAX_CONFIG_BYTES)?,
            models: read_text(&dir.join("models.yaml"), MAX_MODELS_YAML_BYTES)?,
            faces: list_faces(&dir.join("faces"))?,
            dir: dir.clone(),
        })
    };
    read().unwrap_or_else(|_| Snapshot::empty(StoreState::Unreadable, dir.clone()))
}

pub fn snapshot() -> Result<Snapshot, String> {
    Ok(read_store(
        Path::new(STORE_ROOT),
        pkexec::current_uid()?,
        &get_current_username()?,
    ))
}

pub struct IrCalibrationCapture {
    pub camera: Option<String>,
    pub ir_camera: Option<String>,
    pub calibration: IrCalibration,
}

#[derive(Default)]
pub struct Pending {
    pub added: Vec<(String, Vec<u8>)>,
    pub ir_captures: BTreeMap<String, IrCalibrationCapture>,
    pub removed: BTreeSet<String>,
    pub models: Option<CustomModels>,
}

/// What one save sent to biopass-store.
struct Sent {
    faces: Vec<String>,
    removed: BTreeSet<String>,
    models: Option<CustomModels>,
}

impl Pending {
    fn is_empty(&self) -> bool {
        self.added.is_empty()
            && self.removed.is_empty()
            && self.models.is_none()
            && self.ir_captures.is_empty()
    }

    pub fn record_ir_calibration(
        &mut self,
        name: String,
        capture: IrCalibrationCapture,
    ) -> IrCalibration {
        self.ir_captures.insert(name.clone(), capture);
        let current = &self.ir_captures[&name];
        let mut sum = 0.0;
        let mut count = 0;
        for capture in self.ir_captures.values() {
            if capture.camera == current.camera
                && capture.ir_camera == current.ir_camera
                && capture.calibration.rgb_size == current.calibration.rgb_size
                && capture.calibration.ir_size == current.calibration.ir_size
            {
                sum += f64::from(capture.calibration.area_ratio);
                count += 1;
            }
        }
        IrCalibration {
            area_ratio: (sum / f64::from(count)) as f32,
            ..current.calibration.clone()
        }
    }

    fn sent(&self) -> Sent {
        Sent {
            faces: self.added.iter().map(|(name, _)| name.clone()).collect(),
            removed: self.removed.clone(),
            models: self.models.clone(),
        }
    }

    /// Drops what was saved. Anything changed while the password prompt was
    /// open stays.
    fn forget(&mut self, sent: &Sent) {
        self.added.retain(|(name, _)| !sent.faces.contains(name));
        self.ir_captures
            .retain(|name, _| !sent.faces.contains(name));
        self.removed.retain(|name| !sent.removed.contains(name));
        if self.models == sent.models {
            self.models = None;
        }
    }
}

#[derive(Default)]
pub struct PendingState(Mutex<Pending>);

impl PendingState {
    pub fn lock(&self) -> MutexGuard<'_, Pending> {
        self.0.lock().unwrap_or_else(|e| e.into_inner())
    }
}

#[derive(Default)]
pub struct Change<'a> {
    pub expect_generation: u64,
    pub replace_stale: bool,
    pub config: Option<&'a str>,
    pub models: Option<&'a str>,
    pub add_faces: &'a [(String, Vec<u8>)],
    pub remove_faces: Vec<&'a str>,
}

/// The stdin format of biopass-store (auth/core/store_request.h).
pub fn encode_request(change: &Change) -> Vec<u8> {
    let mut out = Vec::new();
    let payload = |out: &mut Vec<u8>, record: String, bytes: &[u8]| {
        out.extend_from_slice(format!("{record} {}\n", bytes.len()).as_bytes());
        out.extend_from_slice(bytes);
    };
    out.extend_from_slice(b"BIOPASS-STORE 1\n");
    out.extend_from_slice(format!("expect-generation {}\n", change.expect_generation).as_bytes());
    if change.replace_stale {
        out.extend_from_slice(b"replace-stale\n");
    }
    if let Some(config) = change.config {
        payload(&mut out, "config".to_string(), config.as_bytes());
    }
    if let Some(models) = change.models {
        payload(&mut out, "models".to_string(), models.as_bytes());
    }
    for (name, bytes) in change.add_faces {
        payload(&mut out, format!("add-face {name}"), bytes);
    }
    for name in &change.remove_faces {
        out.extend_from_slice(format!("remove-face {name}\n").as_bytes());
    }
    out.extend_from_slice(b"end\n");
    out
}

const TOOL: pkexec::Tool = pkexec::Tool {
    path: STORE_TOOL,
    not_authorized: pkexec::NOT_AUTHORIZED,
    codes: &[
        (
            2,
            "Internal error: biopass-store was called with bad arguments.",
        ),
        (3, "biopass-store must be started through pkexec."),
        (4, "Biopass refused these settings, models or faces."),
        (5, SAVE_CONFLICT),
        (
            6,
            "The saved data belongs to a previous account with the same user id.",
        ),
        (9, "Could not write to /var/lib/biopass."),
        (10, "Your account was not found."),
        (11, "/var/lib/biopass has unsafe ownership or permissions."),
    ],
};

fn apply(request: &[u8]) -> Result<(), String> {
    if request.len() > MAX_REQUEST_BYTES {
        return Err("Too much to save at once. Save fewer new faces at a time.".to_string());
    }
    TOOL.run(&["apply"], |stdin| stdin.write_all(request))
}

#[derive(Serialize, specta::Type)]
pub struct PendingSummary {
    faces_added: u32,
    faces_removed: u32,
    models_changed: bool,
}

#[derive(Serialize, specta::Type)]
pub struct StoreView {
    state: StoreState,
    #[specta(type = specta_typescript::Number)]
    generation: u64,
    config: BiopassConfig,
    /// 1.x data is still in the home folder. The user must run `sudo biopass-migrate`.
    legacy_data: bool,
    warnings: Vec<String>,
    pending: PendingSummary,
}

fn legacy_data_present(app: &AppHandle) -> bool {
    let config = app.path().app_config_dir().map(|d| d.join("config.yaml"));
    let faces = app.path().app_data_dir().map(|d| d.join("faces"));
    [config, faces]
        .into_iter()
        .flatten()
        .any(|p| fs::symlink_metadata(p).is_ok())
}

#[tauri::command]
pub fn load_store(app: AppHandle, pending: State<'_, PendingState>) -> Result<StoreView, String> {
    let snap = snapshot()?;
    let config = snap.config()?;
    let pending = pending.lock();
    Ok(StoreView {
        state: snap.state,
        generation: snap.generation,
        legacy_data: snap.state == StoreState::Absent && legacy_data_present(&app),
        warnings: if snap.state == StoreState::Ok {
            config::weaker_than_defaults(&config)
        } else {
            Vec::new()
        },
        config,
        pending: PendingSummary {
            faces_added: pending.added.len() as u32,
            faces_removed: pending.removed.len() as u32,
            models_changed: pending.models.is_some(),
        },
    })
}

#[derive(Deserialize, specta::Type)]
pub struct SaveRequest {
    config: BiopassConfig,
    #[specta(type = specta_typescript::Number)]
    generation: u64,
}

/// One request, one password prompt. Nothing is written if the store changed
/// since it was loaded (SAVE_CONFLICT). Pending changes survive a failure.
#[tauri::command]
pub async fn save_store(
    pending: State<'_, PendingState>,
    request: SaveRequest,
) -> Result<(), String> {
    let SaveRequest { config, generation } = request;
    let config_yaml = config::to_yaml(&config)?;
    // A stale or unreadable store is replaced as a whole. biopass-store checks that too.
    let state = snapshot()?.state;
    let replace_stale = matches!(state, StoreState::Stale | StoreState::Unreadable);
    // Only when the page was loaded in that state too (it then showed the
    // notice that saving replaces the data). A store that was readable when
    // loaded and is not now is a conflict, not something to overwrite.
    if replace_stale && generation != 0 {
        return Err(SAVE_CONFLICT.to_string());
    }

    let (request, sent) = {
        let p = pending.lock();
        let models_yaml = p.models.as_ref().map(models::models_yaml).transpose()?;
        let request = encode_request(&Change {
            expect_generation: if replace_stale { 0 } else { generation },
            replace_stale,
            config: Some(&config_yaml),
            models: models_yaml.as_deref(),
            add_faces: &p.added,
            remove_faces: p.removed.iter().map(String::as_str).collect(),
        });
        (request, p.sent())
    };

    run_blocking(TASK, move || apply(&request)).await?;

    pending.lock().forget(&sent);
    Ok(())
}

#[tauri::command]
pub fn discard_pending(pending: State<'_, PendingState>) -> bool {
    let mut p = pending.lock();
    let had = !p.is_empty();
    *p = Pending::default();
    had
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::os::unix::fs::symlink;

    fn store(meta: Option<&str>) -> (tempfile::TempDir, PathBuf) {
        let root = tempfile::tempdir().unwrap();
        let dir = root.path().join("users").join("1000");
        fs::create_dir_all(dir.join("faces")).unwrap();
        if let Some(meta) = meta {
            fs::write(dir.join("meta.yaml"), meta).unwrap();
        }
        (root, dir)
    }

    const META: &str = "schema_version: 1\nuid: 1000\nusername: alice\ngeneration: 7\n";

    /// The C++ parser test (auth/test/store_request) reads the same bytes.
    #[test]
    fn request_matches_the_fixture_the_tool_parses() {
        let faces = vec![
            ("face_1.jpg".to_string(), b"\xff\xd8\n\0end\n".to_vec()),
            ("b.png".to_string(), b"x".to_vec()),
        ];
        let request = encode_request(&Change {
            expect_generation: 7,
            replace_stale: true,
            config: Some("schema_version: 2\n"),
            models: Some("schema_version: 1\n"),
            add_faces: &faces,
            remove_faces: vec!["old.jpg"],
        });
        let fixture: &[u8] =
            include_bytes!("../../../auth/test/store_request/fixtures/apply_full.bin");
        assert_eq!(request, fixture);
    }

    #[test]
    fn smallest_request() {
        assert_eq!(
            encode_request(&Change::default()),
            b"BIOPASS-STORE 1\nexpect-generation 0\nend\n"
        );
    }

    #[test]
    fn no_directory_is_absent() {
        let root = tempfile::tempdir().unwrap();
        let snap = read_store(root.path(), 1000, "alice");
        assert_eq!(snap.state, StoreState::Absent);
        assert_eq!(snap.generation, 0);
        assert_eq!(snap.config().unwrap(), BiopassConfig::default());
        assert!(snap.custom_models().unwrap().is_empty());
    }

    #[test]
    fn reads_meta_config_models_and_faces() {
        let (root, dir) = store(Some(META));
        fs::write(dir.join("config.yaml"), "schema_version: 2\n").unwrap();
        fs::write(dir.join("faces/b.png"), b"b").unwrap();
        fs::write(dir.join("faces/a.jpg"), b"a").unwrap();
        fs::write(dir.join("faces/notes.txt"), b"x").unwrap();
        fs::write(dir.join("faces/.hidden.jpg"), b"x").unwrap();
        fs::create_dir(dir.join("faces/dir.jpg")).unwrap();
        symlink(dir.join("faces/a.jpg"), dir.join("faces/link.jpg")).unwrap();

        let snap = read_store(root.path(), 1000, "alice");
        assert_eq!(snap.state, StoreState::Ok);
        assert_eq!(snap.generation, 7);
        assert_eq!(snap.config.as_deref(), Some("schema_version: 2\n"));
        assert_eq!(snap.models, None);
        assert_eq!(snap.faces, ["a.jpg", "b.png"]);
        assert_eq!(snap.read_face("a.jpg").unwrap(), b"a");
        assert!(snap.read_face("link.jpg").is_err());
        assert!(snap.read_face("../config.yaml").is_err());
    }

    #[test]
    fn another_account_name_is_stale_and_shows_nothing() {
        let (root, dir) = store(Some(META));
        fs::write(dir.join("config.yaml"), "schema_version: 2\n").unwrap();
        fs::write(dir.join("faces/a.jpg"), b"a").unwrap();
        let snap = read_store(root.path(), 1000, "bob");
        assert_eq!(snap.state, StoreState::Stale);
        assert_eq!(snap.generation, 0);
        assert!(snap.config.is_none() && snap.faces.is_empty());
    }

    #[test]
    fn broken_stores_are_unreadable() {
        let (root, _dir) = store(None);
        assert_eq!(
            read_store(root.path(), 1000, "alice").state,
            StoreState::Unreadable
        );
        for meta in ["", "not: [valid", "username: alice\n", "generation: 1\n"] {
            let (root, _dir) = store(Some(meta));
            assert_eq!(
                read_store(root.path(), 1000, "alice").state,
                StoreState::Unreadable,
                "{meta:?}"
            );
        }
        let (root, dir) = store(None);
        fs::write(dir.join("real.yaml"), META).unwrap();
        symlink(dir.join("real.yaml"), dir.join("meta.yaml")).unwrap();
        assert_eq!(
            read_store(root.path(), 1000, "alice").state,
            StoreState::Unreadable
        );
    }

    #[test]
    fn too_many_faces_are_no_faces() {
        let (root, dir) = store(Some(META));
        for i in 0..=MAX_FACES {
            fs::write(dir.join(format!("faces/f{i}.jpg")), b"x").unwrap();
        }
        assert!(read_store(root.path(), 1000, "alice").faces.is_empty());
    }

    #[test]
    fn face_names() {
        for ok in ["a.jpg", "face_1700000000123.jpg", "A-b.c.PNG", "x.jpeg"] {
            assert!(is_face_name(ok), "{ok}");
        }
        let long = format!("{}.jpg", "a".repeat(61));
        assert!(!is_face_name(&long));
        for bad in [
            "", ".jpg", ".a.jpg", "a", "a.txt", "a b.jpg", "a/b.jpg", "é.jpg",
        ] {
            assert!(!is_face_name(bad), "{bad}");
        }
    }

    fn ir_capture(area_ratio: f32) -> IrCalibrationCapture {
        IrCalibrationCapture {
            camera: Some("/dev/video0".into()),
            ir_camera: Some("/dev/video2".into()),
            calibration: IrCalibration {
                rgb_size: [1280, 720],
                ir_size: [340, 340],
                area_ratio,
            },
        }
    }

    fn record_capture(
        pending: &mut Pending,
        name: &str,
        capture: IrCalibrationCapture,
    ) -> IrCalibration {
        crate::face::add_pending_face(&[], pending, name.into(), vec![1]).unwrap();
        pending.record_ir_calibration(name.into(), capture)
    }

    #[test]
    fn one_pair_is_enough_and_new_pairs_refine_the_mean() {
        let mut pending = Pending::default();
        let first = record_capture(&mut pending, "one.jpg", ir_capture(2.7));
        assert_eq!(first.area_ratio, 2.7);
        let second = record_capture(&mut pending, "two.jpg", ir_capture(2.9));
        assert!((second.area_ratio - 2.8).abs() < 1e-6);
        let third = record_capture(&mut pending, "three.jpg", ir_capture(2.8));
        assert!((third.area_ratio - 2.8).abs() < 1e-6);
    }

    #[test]
    fn ir_calibration_keeps_camera_pairs_and_modes_separate() {
        let mut pending = Pending::default();
        record_capture(&mut pending, "one.jpg", ir_capture(2.7));
        let mut other = ir_capture(1.0);
        other.camera = Some("/dev/video4".into());
        assert_eq!(
            record_capture(&mut pending, "other-camera.jpg", other).area_ratio,
            1.0
        );
        let mut other = ir_capture(1.2);
        other.ir_camera = Some("/dev/video6".into());
        assert_eq!(
            record_capture(&mut pending, "other-ir.jpg", other).area_ratio,
            1.2
        );
        let mut other = ir_capture(1.4);
        other.calibration.rgb_size = [640, 480];
        assert_eq!(
            record_capture(&mut pending, "other-rgb-size.jpg", other).area_ratio,
            1.4
        );
        let mut other = ir_capture(1.6);
        other.calibration.ir_size = [640, 480];
        assert_eq!(
            record_capture(&mut pending, "other-ir-size.jpg", other).area_ratio,
            1.6
        );
        let mean = record_capture(&mut pending, "two.jpg", ir_capture(2.9));
        assert!((mean.area_ratio - 2.8).abs() < 1e-6);
    }

    #[test]
    fn ir_calibration_starts_a_new_series_after_save() {
        let mut pending = Pending::default();
        record_capture(&mut pending, "one.jpg", ir_capture(2.7));
        let sent = pending.sent();
        pending.forget(&sent);
        assert!(pending.is_empty());
        let first = record_capture(&mut pending, "two.jpg", ir_capture(1.7));
        assert_eq!(first.area_ratio, 1.7);
    }

    #[test]
    fn ir_captures_made_while_saving_remain_in_the_new_series() {
        let mut pending = Pending::default();
        record_capture(&mut pending, "one.jpg", ir_capture(2.0));
        let sent = pending.sent();
        record_capture(&mut pending, "two.jpg", ir_capture(2.7));
        pending.forget(&sent);
        assert_eq!(pending.ir_captures.len(), 1);
        let mean = record_capture(&mut pending, "three.jpg", ir_capture(2.9));
        assert!((mean.area_ratio - 2.8).abs() < 1e-6);
    }

    #[test]
    fn changes_made_during_a_save_survive_it() {
        let models = |id: &str| {
            CustomModels::from([(
                id.to_string(),
                models::CustomModel {
                    name: "X".to_string(),
                    task: models::ModelTask::Detection,
                    architecture: None,
                    sha256: "a".repeat(64),
                },
            )])
        };
        let mut pending = Pending::default();
        pending.added.push(("one.jpg".to_string(), vec![1]));
        pending.removed.insert("old.jpg".to_string());
        pending.models = Some(models("first"));
        let sent = pending.sent();

        pending.added.push(("two.jpg".to_string(), vec![2]));
        pending.removed.insert("older.jpg".to_string());
        pending.models = Some(models("second"));
        pending.forget(&sent);

        assert_eq!(pending.added, [("two.jpg".to_string(), vec![2])]);
        assert_eq!(pending.removed, BTreeSet::from(["older.jpg".to_string()]));
        assert_eq!(pending.models, Some(models("second")));

        let sent = pending.sent();
        pending.forget(&sent);
        assert!(pending.is_empty());
    }

    #[test]
    fn oversized_request_is_refused_before_asking_for_a_password() {
        assert!(apply(&vec![0u8; MAX_REQUEST_BYTES + 1]).is_err());
    }

    fn exit_message(code: Option<i32>) -> Option<String> {
        TOOL.exit_message(code)
    }

    /// Every message is shown to the user as it is, so each one is pinned.
    #[test]
    fn exit_messages_are_pinned() {
        let pinned = [
            (2, "Internal error: biopass-store was called with bad arguments."),
            (3, "biopass-store must be started through pkexec."),
            (4, "Biopass refused these settings, models or faces."),
            (5, "Your settings were changed somewhere else. Reload them and try again."),
            (6, "The saved data belongs to a previous account with the same user id."),
            (9, "Could not write to /var/lib/biopass."),
            (10, "Your account was not found."),
            (11, "/var/lib/biopass has unsafe ownership or permissions."),
            (126, "Authentication was cancelled."),
            (127, "Not authorized. Biopass needs a polkit authentication agent to ask for the password."),
        ];
        for (code, message) in pinned {
            assert_eq!(exit_message(Some(code)).as_deref(), Some(message));
        }
        assert_eq!(exit_message(Some(0)), None);
        assert_eq!(
            exit_message(Some(42)).as_deref(),
            Some("biopass-store failed (exit code 42).")
        );
        assert_eq!(
            exit_message(None).as_deref(),
            Some("biopass-store was killed.")
        );
    }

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
