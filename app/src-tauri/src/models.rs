//! Model files live in /var/lib/biopass/models/<sha256>.onnx, shared by all
//! users and writable only by root. The app downloads as the user (into
//! $XDG_RUNTIME_DIR, not the home folder) and streams the file to
//! `pkexec biopass-models install`, which verifies it (auth/models/model_tool.cc).
//! Custom models are saved with the settings (auth/core/user_models.h).

use std::collections::BTreeMap;
use std::fs::File;
use std::io::{self, Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use futures_util::StreamExt;
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use tauri::{AppHandle, Emitter, State};

use crate::blocking::run_blocking;
use crate::config::BiopassConfig;
use crate::paths::ensure_private_dir;
use crate::pkexec;
use crate::store::{self, Pending, PendingState, Snapshot, STORE_ROOT};

const MODELS_TOOL: &str = "/usr/libexec/biopass/biopass-models";
const TASK: &str = "Models";
const ANTI_SPOOFING_ARCHITECTURES: [&str; 2] = ["mobilenetv3", "minifasv2"];
const PROGRESS_EVENT: &str = "model-download-progress";
const DEFAULT_MODELS_EVENT: &str = "default-models-updated";
/// Each built-in model is stored once, under its hash, next to the package
/// repositories. auth/face/fetch-models.sh downloads from the same place.
const MODELS_URL: &str = "https://packages.phucvinh57.dev/biopass/models";
const CONNECT_TIMEOUT: Duration = Duration::from_secs(15);
const READ_TIMEOUT: Duration = Duration::from_secs(30);
const PROGRESS_THROTTLE_MS: u128 = 150;
// Same bounds as auth/core/model_store.h and user_models.h.
const MAX_MODEL_BYTES: u64 = 512 << 20;
const MAX_NAME_LEN: usize = 128;
const MAX_ID_LEN: usize = 64;
const MAX_CUSTOM_MODELS: usize = 64;
const MODELS_SCHEMA_VERSION: u32 = 1;

#[derive(Debug, Serialize, Deserialize, Clone, Copy, PartialEq, Eq, specta::Type)]
#[serde(rename_all = "snake_case")]
pub enum ModelTask {
    Detection,
    Recognition,
    AntiSpoofing,
}

impl ModelTask {
    pub const ALL: &'static [ModelTask] = &[
        ModelTask::Detection,
        ModelTask::Recognition,
        ModelTask::AntiSpoofing,
    ];

    pub fn as_str(self) -> &'static str {
        match self {
            ModelTask::Detection => "detection",
            ModelTask::Recognition => "recognition",
            ModelTask::AntiSpoofing => "anti_spoofing",
        }
    }

    pub fn parse(text: &str) -> Option<Self> {
        Self::ALL.iter().copied().find(|t| t.as_str() == text)
    }
}

#[derive(Debug, Serialize, Clone, Copy, PartialEq, Eq, specta::Type)]
#[serde(rename_all = "lowercase")]
pub enum ModelSource {
    Builtin,
    User,
}

#[derive(Debug, Serialize, Clone, PartialEq, specta::Type)]
pub struct Model {
    pub id: String,
    pub name: String,
    pub task: ModelTask,
    pub architecture: Option<String>,
    /// Names the installed file.
    pub sha256: String,
    pub source: ModelSource,
    pub installed: bool,
}

pub struct KnownModel {
    pub slug: &'static str,
    pub filename: &'static str,
    pub display_name: &'static str,
    pub task: ModelTask,
    pub architecture: Option<&'static str>,
    /// Hex SHA-256 and byte size of the file in the models bucket
    /// (MODELS_URL). Update them together, and with kBuiltinModels in
    /// auth/core/builtin_models.h and auth/face/fetch-models.sh.
    pub sha256: &'static str,
    pub size: u64,
}

pub const KNOWN_MODELS: &[KnownModel] = &[
    KnownModel {
        slug: "yolov8n-face",
        filename: "yolov8n-face.onnx",
        display_name: "YOLOv8n Face",
        task: ModelTask::Detection,
        architecture: None,
        sha256: "3e81709ceaae911db2dd23bed39aa1fc980b6320e8a8bbf8b587b2a8feaa5a5a",
        size: 12667296,
    },
    KnownModel {
        slug: "edgeface-s-gamma-05",
        filename: "edgeface_s_gamma_05.onnx",
        display_name: "EdgeFace S (gamma 0.5)",
        task: ModelTask::Recognition,
        architecture: None,
        sha256: "cdc2ced431b4bf071c92f2fe8bb6ed4b5017be4175b4375eaa6e14b255f831ce",
        size: 14847458,
    },
    KnownModel {
        slug: "edgeface-xs-gamma-06",
        filename: "edgeface_xs_gamma_06.onnx",
        display_name: "EdgeFace XS (gamma 0.6)",
        task: ModelTask::Recognition,
        architecture: None,
        sha256: "619ffe6f9df592e250e900ed135c2de3d620f6bc0a913f7d0432fa0735073a53",
        size: 7319208,
    },
    KnownModel {
        slug: "mobilenetv3-antispoof",
        filename: "mobilenetv3_antispoof.onnx",
        display_name: "MobileNetV3 Anti-Spoof",
        task: ModelTask::AntiSpoofing,
        architecture: Some("mobilenetv3"),
        sha256: "a90d32b1f217658d1eb1ea05d9248d07fbd05c8ee41b4baa4c36b5cde30d40f4",
        size: 12152984,
    },
    KnownModel {
        slug: "minifas-v2",
        filename: "minifas_v2.onnx",
        display_name: "MiniFASNet V2",
        task: ModelTask::AntiSpoofing,
        architecture: Some("minifasv2"),
        sha256: "af2381b88f38769222ed93379e12444e2a50814575de1c46170de570c55a42b6",
        size: 1912594,
    },
];

fn known_model(id: &str) -> Option<&'static KnownModel> {
    KNOWN_MODELS.iter().find(|m| m.slug == id)
}

#[derive(Debug, Serialize, Deserialize, Clone, PartialEq)]
#[serde(deny_unknown_fields)]
pub struct CustomModel {
    pub name: String,
    pub task: ModelTask,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub architecture: Option<String>,
    pub sha256: String,
}

pub type CustomModels = BTreeMap<String, CustomModel>;

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct ModelsFile {
    schema_version: u32,
    #[serde(default)]
    models: Option<CustomModels>,
}

fn is_sha256_hex(text: &str) -> bool {
    text.len() == 64
        && text
            .bytes()
            .all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(&b))
}

/// 1-64 characters of [a-z0-9-], as auth's isModelId.
fn is_model_id(id: &str) -> bool {
    (1..=MAX_ID_LEN).contains(&id.len())
        && id
            .bytes()
            .all(|b| b.is_ascii_lowercase() || b.is_ascii_digit() || b == b'-')
}

fn check_custom_model(id: &str, model: &CustomModel) -> Result<(), String> {
    if !is_model_id(id) || known_model(id).is_some() {
        return Err(format!("'{id}' is not a valid custom model id"));
    }
    validate_name(&model.name)?;
    check_architecture(model.task, model.architecture.as_deref())?;
    if !is_sha256_hex(&model.sha256) {
        return Err(format!("model '{id}' has an invalid sha256"));
    }
    Ok(())
}

/// Parses models.yaml with the rules biopass-store and the helper apply
/// (UserModels::parse in auth/core/user_models.cc). Empty text is no models.
pub fn parse_models_yaml(text: &str) -> Result<CustomModels, String> {
    if text.is_empty() {
        return Ok(CustomModels::new());
    }
    let file: ModelsFile =
        yaml_serde::from_str(text).map_err(|e| format!("models.yaml is not valid: {e}"))?;
    if file.schema_version != MODELS_SCHEMA_VERSION {
        return Err(format!(
            "models.yaml has schema_version {}, not {MODELS_SCHEMA_VERSION}; update Biopass",
            file.schema_version
        ));
    }
    let models = file.models.unwrap_or_default();
    if models.len() > MAX_CUSTOM_MODELS {
        return Err("models.yaml has too many models".to_string());
    }
    for (id, model) in &models {
        check_custom_model(id, model)?;
    }
    Ok(models)
}

pub fn models_yaml(models: &CustomModels) -> Result<String, String> {
    yaml_serde::to_string(&ModelsFile {
        schema_version: MODELS_SCHEMA_VERSION,
        models: Some(models.clone()),
    })
    .map_err(|e| format!("Failed to serialize models: {e}"))
}

fn store_model_path(root: &Path, sha256: &str) -> PathBuf {
    root.join("models").join(format!("{sha256}.onnx"))
}

/// The file is named by its hash and only root can put it there (after
/// hashing it), so being there is enough.
fn is_installed_in(root: &Path, sha256: &str) -> bool {
    is_sha256_hex(sha256)
        && std::fs::symlink_metadata(store_model_path(root, sha256))
            .is_ok_and(|m| m.file_type().is_file())
}

pub(crate) fn is_installed(sha256: &str) -> bool {
    is_installed_in(Path::new(STORE_ROOT), sha256)
}

fn current_custom(pending: &Pending, snap: &Snapshot) -> Result<CustomModels, String> {
    match &pending.models {
        Some(models) => Ok(models.clone()),
        None => snap.custom_models(),
    }
}

fn set_custom(pending: &mut Pending, snap: &Snapshot, models: CustomModels) {
    let saved = snap.custom_models().ok();
    pending.models = (saved.as_ref() != Some(&models)).then_some(models);
}

fn builtin_entry(known: &KnownModel, installed: bool) -> Model {
    Model {
        id: known.slug.to_string(),
        name: known.display_name.to_string(),
        task: known.task,
        architecture: known.architecture.map(str::to_string),
        sha256: known.sha256.to_string(),
        source: ModelSource::Builtin,
        installed,
    }
}

fn custom_entry(id: &str, model: &CustomModel, installed: bool) -> Model {
    Model {
        id: id.to_string(),
        name: model.name.clone(),
        task: model.task,
        architecture: model.architecture.clone(),
        sha256: model.sha256.clone(),
        source: ModelSource::User,
        installed,
    }
}

fn all_models(custom: &CustomModels, installed: impl Fn(&str) -> bool) -> Vec<Model> {
    let builtin = KNOWN_MODELS
        .iter()
        .map(|k| builtin_entry(k, installed(k.sha256)));
    let custom = custom
        .iter()
        .map(|(id, m)| custom_entry(id, m, installed(&m.sha256)));
    builtin.chain(custom).collect()
}

pub fn resolve_sha256(
    pending: &Pending,
    snap: &Snapshot,
    id: &str,
) -> Result<Option<String>, String> {
    if let Some(known) = known_model(id) {
        return Ok(Some(known.sha256.to_string()));
    }
    Ok(current_custom(pending, snap)?
        .get(id)
        .map(|m| m.sha256.clone()))
}

#[tauri::command]
pub fn list_models(
    pending: State<'_, PendingState>,
    task: Option<String>,
) -> Result<Vec<Model>, String> {
    let task = match task.as_deref().map(ModelTask::parse) {
        None => None,
        Some(Some(task)) => Some(task),
        Some(None) => return Ok(Vec::new()),
    };
    let custom = current_custom(&pending.lock(), &store::snapshot()?)?;
    let mut models = all_models(&custom, is_installed);
    models.retain(|m| task.is_none_or(|t| m.task == t));
    Ok(models)
}

#[derive(Clone, Serialize, specta::Type)]
pub struct DownloadProgress {
    id: String,
    // Byte counts. A JS number is exact up to 2^53.
    #[specta(type = specta_typescript::Number)]
    downloaded: u64,
    #[specta(type = Option<specta_typescript::Number>)]
    total: Option<u64>,
}

fn parse_task(task: &str) -> Result<ModelTask, String> {
    ModelTask::parse(task).ok_or_else(|| {
        let names: Vec<&str> = ModelTask::ALL.iter().map(|t| t.as_str()).collect();
        format!("Invalid model task '{}'; expected one of {:?}", task, names)
    })
}

/// Only anti-spoofing models take an architecture (auth picks preprocessing).
fn check_architecture(task: ModelTask, architecture: Option<&str>) -> Result<(), String> {
    match (task, architecture) {
        (ModelTask::AntiSpoofing, Some(arch)) if ANTI_SPOOFING_ARCHITECTURES.contains(&arch) => {
            Ok(())
        }
        (ModelTask::AntiSpoofing, _) => Err(format!(
            "Anti-spoofing models need an architecture; expected one of {:?}",
            ANTI_SPOOFING_ARCHITECTURES
        )),
        (_, None) => Ok(()),
        (_, Some(_)) => Err(format!(
            "{} models do not take an architecture",
            task.as_str()
        )),
    }
}

fn validate_task(task: &str, architecture: Option<&str>) -> Result<ModelTask, String> {
    let task = parse_task(task)?;
    check_architecture(task, architecture)?;
    Ok(task)
}

/// 1-128 bytes without control characters, as models.yaml allows.
fn validate_name(name: &str) -> Result<String, String> {
    let name = name.trim().to_string();
    if name.is_empty() {
        return Err("Model name cannot be empty".to_string());
    }
    if name.len() > MAX_NAME_LEN {
        return Err("Model name is too long".to_string());
    }
    if name.chars().any(char::is_control) {
        return Err("Model name cannot contain control characters".to_string());
    }
    Ok(name)
}

fn slugify(name: &str) -> String {
    let mut slug: String = name
        .trim()
        .to_lowercase()
        .chars()
        .map(|c| if c.is_ascii_alphanumeric() { c } else { '-' })
        .collect();
    while slug.contains("--") {
        slug = slug.replace("--", "-");
    }
    let slug = slug.trim_matches('-').to_string();
    if slug.is_empty() {
        "model".to_string()
    } else {
        slug
    }
}

fn unique_id(name: &str, taken: impl Fn(&str) -> bool) -> String {
    let mut base = slugify(name);
    base.truncate(MAX_ID_LEN - 4);
    let base = base.trim_matches('-');
    if !taken(base) {
        return base.to_string();
    }
    (2..)
        .map(|n| format!("{base}-{n}"))
        .find(|id| !taken(id))
        .expect("an unbounded range")
}

/// Heuristic, not a parse: a serialized ModelProto starts with ir_version
/// (field 1, varint), i.e. byte 0x08. Rejects HTML error pages, JSON, etc.
/// biopass-models does the real check.
fn looks_like_onnx(bytes: &[u8]) -> bool {
    matches!(bytes.first(), Some(0x08))
}

fn hex_encode(bytes: impl AsRef<[u8]>) -> String {
    bytes
        .as_ref()
        .iter()
        .map(|b| format!("{:02x}", b))
        .collect()
}

fn verify_sha256(actual_hex: &str, expected_hex: &str) -> Result<(), String> {
    if actual_hex.eq_ignore_ascii_case(expected_hex) {
        Ok(())
    } else {
        Err(format!(
            "checksum mismatch: expected sha256 {}, got {}",
            expected_hex, actual_hex
        ))
    }
}

fn check_size(bytes: u64, max_bytes: u64) -> Result<(), String> {
    if bytes > max_bytes {
        return Err(format!("Model is larger than the {} byte limit", max_bytes));
    }
    Ok(())
}

/// A download's file is already unlinked, so it is gone when this is dropped.
#[derive(Debug)]
struct ToInstall {
    sha256: String,
    len: u64,
    file: File,
}

fn hash_model_file(mut file: File, max_bytes: u64) -> Result<ToInstall, String> {
    let fail = |e: io::Error| format!("Failed to read model file: {e}");
    file.seek(SeekFrom::Start(0)).map_err(fail)?;
    let mut hasher = Sha256::new();
    let mut buf = vec![0u8; 64 * 1024];
    let mut len: u64 = 0;
    loop {
        let n = file.read(&mut buf).map_err(fail)?;
        if n == 0 {
            break;
        }
        if len == 0 && !looks_like_onnx(&buf[..n]) {
            return Err("File does not look like a valid ONNX model".to_string());
        }
        len += n as u64;
        check_size(len, max_bytes)?;
        hasher.update(&buf[..n]);
    }
    if len == 0 {
        return Err("File does not look like a valid ONNX model".to_string());
    }
    Ok(ToInstall {
        sha256: hex_encode(hasher.finalize()),
        len,
        file,
    })
}

fn write_install_request(out: &mut impl Write, models: &mut [ToInstall]) -> io::Result<()> {
    out.write_all(b"BIOPASS-MODELS 1\n")?;
    for model in models {
        out.write_all(format!("model {} {}\n", model.sha256, model.len).as_bytes())?;
        model.file.seek(SeekFrom::Start(0))?;
        let copied = io::copy(&mut (&mut model.file).take(model.len), out)?;
        if copied != model.len {
            return Err(io::Error::new(
                io::ErrorKind::UnexpectedEof,
                "model file changed while it was being installed",
            ));
        }
    }
    out.write_all(b"end\n")
}

const TOOL: pkexec::Tool = pkexec::Tool {
    path: MODELS_TOOL,
    not_authorized: "Not authorized. Installing models needs an administrator's password.",
    codes: &[
        (2, "Internal error: biopass-models was called with bad arguments."),
        (3, "biopass-models must be started through pkexec."),
        (4, "The model could not be sent to biopass-models (too large, or it took too long)."),
        (5, "The model file changed while it was being installed."),
        (6, "Not a usable ONNX model. Models that keep their weights in a separate file are not supported."),
        (7, "/var/lib/biopass/models has unsafe ownership or permissions."),
        (8, "Could not write to /var/lib/biopass/models."),
    ],
};

fn install(mut models: Vec<ToInstall>) -> Result<(), String> {
    models.retain(|m| !is_installed(&m.sha256));
    if models.is_empty() {
        return Ok(());
    }
    TOOL.run(&["install"], |stdin| {
        write_install_request(stdin, &mut models)
    })
}

/// The user's runtime directory (tmpfs, 0700), never the home folder.
fn download_dir() -> Result<PathBuf, String> {
    let runtime = std::env::var_os("XDG_RUNTIME_DIR")
        .map(PathBuf::from)
        .filter(|p| p.is_absolute());
    let Some(runtime) = runtime else {
        // Files there are created 0600 with O_EXCL and unlinked at once.
        return Ok(std::env::temp_dir());
    };
    let dir = runtime.join("biopass");
    ensure_private_dir(&dir).map_err(|e| format!("Failed to create {}: {e}", dir.display()))?;
    Ok(dir)
}

/// https only, redirects included, so an unpinned user model can't be
/// downgraded to plain http by a redirect. No overall timeout (big models
/// on slow links are fine), but a stalled connection fails.
fn http_client() -> Result<reqwest::Client, String> {
    // The models host's bot protection can refuse a request with no
    // User-Agent, which is reqwest's default.
    reqwest::Client::builder()
        .user_agent(concat!(
            "biopass/",
            env!("CARGO_PKG_VERSION"),
            " (+https://github.com/phucvinh57/biopass)"
        ))
        .https_only(true)
        .connect_timeout(CONNECT_TIMEOUT)
        .read_timeout(READ_TIMEOUT)
        .build()
        .map_err(|e| format!("Failed to create HTTP client: {}", e))
}

async fn download(
    client: &reqwest::Client,
    url: &str,
    dir: &Path,
    max_bytes: u64,
    mut on_progress: impl FnMut(u64, Option<u64>),
) -> Result<ToInstall, String> {
    let response = client
        .get(url)
        .send()
        .await
        .map_err(|e| format!("Failed to start download: {}", e))?;
    if !response.status().is_success() {
        return Err(format!("Download failed with status {}", response.status()));
    }
    let total = response.content_length();
    if let Some(total) = total {
        check_size(total, max_bytes)?;
    }

    let mut file =
        tempfile::tempfile_in(dir).map_err(|e| format!("Failed to create temp file: {e}"))?;
    let mut hasher = Sha256::new();
    let mut downloaded: u64 = 0;
    let mut last_emit = Instant::now();
    let mut header_checked = false;
    let mut stream = response.bytes_stream();

    while let Some(chunk) = stream.next().await {
        let chunk = chunk.map_err(|e| format!("Download error: {}", e))?;
        if !header_checked && !chunk.is_empty() {
            header_checked = true;
            if !looks_like_onnx(&chunk) {
                return Err("Downloaded file does not look like a valid ONNX model".to_string());
            }
        }
        downloaded += chunk.len() as u64;
        check_size(downloaded, max_bytes)?;
        file.write_all(&chunk)
            .map_err(|e| format!("Failed to write model file: {}", e))?;
        hasher.update(&chunk);

        if last_emit.elapsed().as_millis() >= PROGRESS_THROTTLE_MS {
            on_progress(downloaded, total);
            last_emit = Instant::now();
        }
    }
    on_progress(downloaded, total);

    if !header_checked {
        return Err("Downloaded file is empty".to_string());
    }
    Ok(ToInstall {
        sha256: hex_encode(hasher.finalize()),
        len: downloaded,
        file,
    })
}

/// The URL names the file by its pinned hash, so every app version gets the
/// bytes its pins expect, whatever was released since.
fn builtin_model_url(sha256: &str) -> String {
    format!("{MODELS_URL}/{sha256}.onnx")
}

/// Plain http lets anyone on the path swap the model the PAM module will run.
fn require_https(url: &str) -> Result<(), String> {
    let parsed = reqwest::Url::parse(url).map_err(|e| format!("Invalid URL: {}", e))?;
    if parsed.scheme() != "https" || !parsed.has_host() {
        return Err("URL must start with https://".to_string());
    }
    Ok(())
}

/// Changes the unsaved custom-model list, keeping the result only on success.
fn edit_custom<T>(
    pending: &mut Pending,
    snap: &Snapshot,
    change: impl FnOnce(&mut CustomModels) -> Result<T, String>,
) -> Result<T, String> {
    let mut models = current_custom(pending, snap)?;
    let out = change(&mut models)?;
    set_custom(pending, snap, models);
    Ok(out)
}

fn add_custom_in(
    pending: &mut Pending,
    snap: &Snapshot,
    name: String,
    task: ModelTask,
    architecture: Option<String>,
    sha256: String,
) -> Result<Model, String> {
    edit_custom(pending, snap, |models| {
        if models.len() >= MAX_CUSTOM_MODELS {
            return Err(format!(
                "You can have at most {MAX_CUSTOM_MODELS} custom models. Delete one first."
            ));
        }
        let id = unique_id(&name, |id| {
            known_model(id).is_some() || models.contains_key(id)
        });
        let model = CustomModel {
            name,
            task,
            architecture,
            sha256,
        };
        check_custom_model(&id, &model)?;
        let entry = custom_entry(&id, &model, is_installed(&model.sha256));
        models.insert(id, model);
        Ok(entry)
    })
}

fn add_custom(
    pending: &PendingState,
    name: String,
    task: ModelTask,
    architecture: Option<String>,
    sha256: String,
) -> Result<Model, String> {
    let snap = store::snapshot()?;
    add_custom_in(&mut pending.lock(), &snap, name, task, architecture, sha256)
}

/// Installs the model for the computer (administrator prompt) and adds it to
/// the unsaved list.
#[tauri::command]
pub async fn add_model_from_url(
    app: AppHandle,
    pending: State<'_, PendingState>,
    name: String,
    task: String,
    architecture: Option<String>,
    url: String,
) -> Result<Model, String> {
    let task = validate_task(&task, architecture.as_deref())?;
    let name = validate_name(&name)?;
    require_https(&url)?;

    // Progress only: the real id is claimed after the install.
    let id = slugify(&name);
    let client = http_client()?;
    let model = download(
        &client,
        &url,
        &download_dir()?,
        MAX_MODEL_BYTES,
        |downloaded, total| {
            let _ = app.emit(
                PROGRESS_EVENT,
                DownloadProgress {
                    id: id.clone(),
                    downloaded,
                    total,
                },
            );
        },
    )
    .await?;

    let sha256 = model.sha256.clone();
    run_blocking(TASK, move || install(vec![model])).await?;
    add_custom(&pending, name, task, architecture, sha256)
}

/// As add_model_from_url, from a file the user picked, read in place.
#[tauri::command]
pub async fn add_model_from_file(
    pending: State<'_, PendingState>,
    name: String,
    task: String,
    architecture: Option<String>,
    src_path: String,
) -> Result<Model, String> {
    let task = validate_task(&task, architecture.as_deref())?;
    let name = validate_name(&name)?;

    let sha256 = run_blocking(TASK, move || {
        let src = Path::new(&src_path);
        let is_onnx = src
            .extension()
            .and_then(|e| e.to_str())
            .is_some_and(|e| e.eq_ignore_ascii_case("onnx"));
        if !is_onnx {
            return Err("Selected file must have a .onnx extension".to_string());
        }
        let file = File::open(src).map_err(|e| format!("Failed to open model file: {e}"))?;
        let model = hash_model_file(file, MAX_MODEL_BYTES)?;
        let sha256 = model.sha256.clone();
        install(vec![model])?;
        Ok(sha256)
    })
    .await?;
    add_custom(&pending, name, task, architecture, sha256)
}

async fn download_builtin(
    client: &reqwest::Client,
    dir: &Path,
    known: &'static KnownModel,
) -> Result<ToInstall, String> {
    let fail = |e: String| format!("Failed to download {}: {}", known.display_name, e);
    let url = builtin_model_url(known.sha256);
    let model = download(client, &url, dir, known.size, |_, _| {})
        .await
        .map_err(fail)?;
    verify_sha256(&model.sha256, known.sha256).map_err(fail)?;
    Ok(model)
}

/// Installs the missing built-in models with one administrator prompt. If a
/// download fails, the others are still installed and the errors returned.
#[tauri::command]
pub async fn install_default_models(app: AppHandle) -> Result<Vec<String>, String> {
    let dir = download_dir()?;
    let client = http_client()?;
    let mut names = Vec::new();
    let mut models = Vec::new();
    let mut errors = Vec::new();

    for known in KNOWN_MODELS {
        if is_installed(known.sha256) {
            continue;
        }
        match download_builtin(&client, &dir, known).await {
            Ok(model) => {
                names.push(known.display_name.to_string());
                models.push(model);
            }
            Err(e) => errors.push(e),
        }
    }

    if !models.is_empty() {
        match run_blocking(TASK, move || install(models)).await {
            Ok(()) => {
                let _ = app.emit(DEFAULT_MODELS_EVENT, ());
            }
            Err(e) => {
                names.clear();
                errors.push(e);
            }
        }
    }

    if errors.is_empty() {
        Ok(names)
    } else {
        Err(errors.join("; "))
    }
}

/// A disabled method still counts, so re-enabling never resolves to a deleted
/// model. Same rule as `referencedModelIds` in app/src/lib/models.ts.
fn is_model_referenced(config: &BiopassConfig, id: &str) -> bool {
    let face = &config.methods.face;
    !id.is_empty()
        && [
            &face.detection.model_id,
            &face.recognition.model_id,
            &face.anti_spoofing.model.model_id,
        ]
        .iter()
        .any(|m| m.as_str() == id)
}

/// The file stays in /var/lib/biopass/models because other users may name it.
#[tauri::command]
pub fn delete_model(pending: State<'_, PendingState>, id: String) -> Result<(), String> {
    if known_model(&id).is_some() {
        return Err("Default models cannot be deleted".to_string());
    }
    let snap = store::snapshot()?;
    delete_custom_in(&mut pending.lock(), &snap, &id)
}

fn delete_custom_in(pending: &mut Pending, snap: &Snapshot, id: &str) -> Result<(), String> {
    edit_custom(pending, snap, |models| {
        if models.remove(id).is_none() {
            return Err(format!("Model '{}' not found", id));
        }
        if is_model_referenced(&snap.config()?, id) {
            return Err("Model is currently in use and cannot be deleted".to_string());
        }
        Ok(())
    })
}

#[tauri::command]
pub fn rename_model(
    pending: State<'_, PendingState>,
    id: String,
    name: String,
) -> Result<Model, String> {
    let name = validate_name(&name)?;
    if known_model(&id).is_some() {
        return Err("Default models cannot be renamed".to_string());
    }
    let snap = store::snapshot()?;
    rename_custom_in(&mut pending.lock(), &snap, &id, name)
}

fn rename_custom_in(
    pending: &mut Pending,
    snap: &Snapshot,
    id: &str,
    name: String,
) -> Result<Model, String> {
    edit_custom(pending, snap, |models| {
        let model = models
            .get_mut(id)
            .ok_or_else(|| format!("Model '{}' not found", id))?;
        model.name = name;
        Ok(custom_entry(id, model, is_installed(&model.sha256)))
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    const ABC_SHA256: &str = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

    fn custom(name: &str, task: ModelTask, architecture: Option<&str>) -> CustomModel {
        CustomModel {
            name: name.to_string(),
            task,
            architecture: architecture.map(str::to_string),
            sha256: ABC_SHA256.to_string(),
        }
    }

    #[test]
    fn task_and_architecture_are_checked_together() {
        for (task, arch) in [
            ("detection", None),
            ("recognition", None),
            ("anti_spoofing", Some("mobilenetv3")),
            ("anti_spoofing", Some("minifasv2")),
        ] {
            assert!(validate_task(task, arch).is_ok(), "{task} {arch:?}");
        }

        let tasks = r#"["detection", "recognition", "anti_spoofing"]"#;
        let archs = r#"["mobilenetv3", "minifasv2"]"#;
        for (task, arch, err) in [
            (
                "bogus",
                None,
                format!("Invalid model task 'bogus'; expected one of {tasks}"),
            ),
            (
                "Detection",
                None,
                format!("Invalid model task 'Detection'; expected one of {tasks}"),
            ),
            (
                "",
                None,
                format!("Invalid model task ''; expected one of {tasks}"),
            ),
            (
                "anti_spoofing",
                None,
                format!("Anti-spoofing models need an architecture; expected one of {archs}"),
            ),
            (
                "anti_spoofing",
                Some("resnet"),
                format!("Anti-spoofing models need an architecture; expected one of {archs}"),
            ),
            (
                "detection",
                Some("minifasv2"),
                "detection models do not take an architecture".to_string(),
            ),
            (
                "recognition",
                Some("minifasv2"),
                "recognition models do not take an architecture".to_string(),
            ),
        ] {
            assert_eq!(
                validate_task(task, arch).err(),
                Some(err),
                "{task} {arch:?}"
            );
        }
    }

    #[test]
    fn task_json_is_the_yaml_string() {
        for task in ModelTask::ALL {
            assert_eq!(
                serde_json::to_value(task).unwrap(),
                serde_json::Value::from(task.as_str())
            );
        }
    }

    /// The builtin_models ctest (auth/test/builtin_models) checks
    /// kBuiltinModels in auth/core/builtin_models.h against this file.
    #[test]
    fn builtin_models_yaml_is_up_to_date() {
        #[derive(Serialize)]
        struct Pin {
            id: &'static str,
            task: ModelTask,
            architecture: Option<&'static str>,
            sha256: &'static str,
        }
        let pins: Vec<Pin> = KNOWN_MODELS
            .iter()
            .map(|k| Pin {
                id: k.slug,
                task: k.task,
                architecture: k.architecture,
                sha256: k.sha256,
            })
            .collect();
        crate::golden::check(
            "auth/test/config/builtin_models.yaml",
            &format!(
                "# Generated by builtin_models_yaml_is_up_to_date in app/src-tauri/src/models.rs. Do not edit.\n{}",
                yaml_serde::to_string(&pins).unwrap()
            ),
        );
    }

    #[test]
    fn builtin_ids_and_pins_are_well_formed() {
        for known in KNOWN_MODELS {
            assert!(is_model_id(known.slug), "{}", known.slug);
            assert!(is_sha256_hex(known.sha256), "{}", known.filename);
            assert!(
                validate_task(known.task.as_str(), known.architecture).is_ok(),
                "{}",
                known.slug
            );
            assert!(validate_name(known.display_name).is_ok());
        }
    }

    #[test]
    fn models_yaml_round_trips() {
        let mut models = CustomModels::new();
        models.insert(
            "my-detector".to_string(),
            custom("My detector", ModelTask::Detection, None),
        );
        models.insert(
            "spoof-2".to_string(),
            custom("Spoof: #2", ModelTask::AntiSpoofing, Some("minifasv2")),
        );
        let yaml = models_yaml(&models).unwrap();
        assert!(yaml.starts_with("schema_version: 1\n"), "{yaml}");
        assert_eq!(yaml.matches("architecture").count(), 1, "{yaml}");
        assert_eq!(parse_models_yaml(&yaml).unwrap(), models);

        let empty = models_yaml(&CustomModels::new()).unwrap();
        assert!(parse_models_yaml(&empty).unwrap().is_empty());
        assert!(parse_models_yaml("").unwrap().is_empty());
        assert!(parse_models_yaml("schema_version: 1\n").unwrap().is_empty());
        assert!(parse_models_yaml("schema_version: 1\nmodels: ~\n")
            .unwrap()
            .is_empty());
    }

    #[test]
    fn models_yaml_is_strict() {
        let entry = |id: &str, body: &str| format!("schema_version: 1\nmodels:\n  {id}: {body}\n");
        let good = format!("{{name: A, task: detection, sha256: {ABC_SHA256}}}");
        assert!(parse_models_yaml(&entry("a", &good)).is_ok());
        for (what, yaml) in [
            ("not a mapping", "[]".to_string()),
            ("no schema_version", "models: {}\n".to_string()),
            ("newer schema", "schema_version: 2\n".to_string()),
            ("unknown key", "schema_version: 1\nextra: 1\n".to_string()),
            ("built-in id", entry("yolov8n-face", &good)),
            ("bad id", entry("My_Model", &good)),
            (
                "unknown field",
                entry(
                    "a",
                    &format!("{{name: A, task: detection, sha256: {ABC_SHA256}, path: /x}}"),
                ),
            ),
            (
                "bad task",
                entry("a", &format!("{{name: A, task: bogus, sha256: {ABC_SHA256}}}")),
            ),
            (
                "anti-spoofing without architecture",
                entry(
                    "a",
                    &format!("{{name: A, task: anti_spoofing, sha256: {ABC_SHA256}}}"),
                ),
            ),
            (
                "architecture on detection",
                entry(
                    "a",
                    &format!(
                        "{{name: A, task: detection, architecture: minifasv2, sha256: {ABC_SHA256}}}"
                    ),
                ),
            ),
            (
                "uppercase hash",
                entry(
                    "a",
                    &format!(
                        "{{name: A, task: detection, sha256: {}}}",
                        ABC_SHA256.to_uppercase()
                    ),
                ),
            ),
            ("short hash", entry("a", "{name: A, task: detection, sha256: abc}")),
            (
                "empty name",
                entry("a", &format!("{{name: '', task: detection, sha256: {ABC_SHA256}}}")),
            ),
        ] {
            assert!(parse_models_yaml(&yaml).is_err(), "{what}");
        }
    }

    #[test]
    fn list_is_builtins_then_custom_with_install_state() {
        let mut models = CustomModels::new();
        models.insert(
            "mine".to_string(),
            custom("Mine", ModelTask::Recognition, None),
        );
        let list = all_models(&models, |sha| sha == ABC_SHA256);
        assert_eq!(list.len(), KNOWN_MODELS.len() + 1);
        for (model, known) in list.iter().zip(KNOWN_MODELS) {
            assert_eq!(model.id, known.slug);
            assert_eq!(model.source, ModelSource::Builtin);
            assert!(!model.installed);
        }
        let mine = list.last().unwrap();
        assert_eq!(
            (mine.id.as_str(), mine.source, mine.installed),
            ("mine", ModelSource::User, true)
        );
    }

    #[test]
    fn installed_means_a_regular_file_named_by_the_hash() {
        let root = tempfile::tempdir().unwrap();
        let models = root.path().join("models");
        std::fs::create_dir(&models).unwrap();
        assert!(!is_installed_in(root.path(), ABC_SHA256));

        let other = "0".repeat(64);
        std::fs::write(models.join(format!("{other}.onnx")), b"x").unwrap();
        std::os::unix::fs::symlink(
            models.join(format!("{other}.onnx")),
            models.join(format!("{ABC_SHA256}.onnx")),
        )
        .unwrap();
        assert!(is_installed_in(root.path(), &other));
        assert!(!is_installed_in(root.path(), ABC_SHA256), "symlink");
        assert!(!is_installed_in(root.path(), "../x"), "not a hash");
    }

    #[test]
    fn ids_are_unique_and_valid() {
        assert_eq!(unique_id("My Model", |_| false), "my-model");
        assert_eq!(unique_id("My Model", |id| id == "my-model"), "my-model-2");
        assert_eq!(
            unique_id("My Model", |id| id == "my-model" || id == "my-model-2"),
            "my-model-3"
        );
        assert_eq!(
            unique_id("YOLOv8n Face", |id| known_model(id).is_some()),
            "yolov8n-face-2"
        );
        let long = unique_id(&"a-".repeat(100), |id| !id.ends_with("-12"));
        assert!(is_model_id(&long), "{long}");
        assert!(is_model_id(&unique_id("\u{4e2d}\u{6587}", |_| false)));
    }

    #[test]
    fn unsaved_list_is_dropped_when_it_equals_the_saved_one() {
        let root = tempfile::tempdir().unwrap();
        let snap = store::read_store(root.path(), 1000, "alice");
        let mut pending = Pending::default();
        let mut models = CustomModels::new();
        models.insert(
            "mine".to_string(),
            custom("Mine", ModelTask::Detection, None),
        );

        set_custom(&mut pending, &snap, models.clone());
        assert_eq!(pending.models.as_ref(), Some(&models));
        assert_eq!(
            resolve_sha256(&pending, &snap, "mine").unwrap().as_deref(),
            Some(ABC_SHA256)
        );
        assert_eq!(
            resolve_sha256(&pending, &snap, "minifas-v2")
                .unwrap()
                .as_deref(),
            Some(known_model("minifas-v2").unwrap().sha256)
        );
        assert_eq!(resolve_sha256(&pending, &snap, "other").unwrap(), None);

        set_custom(&mut pending, &snap, CustomModels::new());
        assert!(pending.models.is_none());
    }

    #[test]
    fn custom_list_edits_keep_only_what_succeeds() {
        let root = tempfile::tempdir().unwrap();
        let snap = store::read_store(root.path(), 1000, "alice");
        let mut pending = Pending::default();
        let add = |pending: &mut Pending, name: &str| {
            add_custom_in(
                pending,
                &snap,
                name.to_string(),
                ModelTask::Detection,
                None,
                ABC_SHA256.to_string(),
            )
        };

        let first = add(&mut pending, "My Model").unwrap();
        assert_eq!(
            (first.id.as_str(), first.name.as_str()),
            ("my-model", "My Model")
        );
        let second = add(&mut pending, "My Model").unwrap();
        assert_ne!(second.id, first.id);

        let renamed = rename_custom_in(&mut pending, &snap, &first.id, "New".to_string()).unwrap();
        assert_eq!(
            (renamed.id.as_str(), renamed.name.as_str()),
            ("my-model", "New")
        );
        assert_eq!(
            rename_custom_in(&mut pending, &snap, "nope", "X".to_string()).err(),
            Some("Model 'nope' not found".to_string())
        );
        assert_eq!(
            delete_custom_in(&mut pending, &snap, "nope").err(),
            Some("Model 'nope' not found".to_string())
        );
        // A failed edit leaves the list as it was.
        assert_eq!(pending.models.as_ref().unwrap().len(), 2);
        assert_eq!(pending.models.as_ref().unwrap()[&first.id].name, "New");

        delete_custom_in(&mut pending, &snap, &second.id).unwrap();
        delete_custom_in(&mut pending, &snap, &first.id).unwrap();
        assert!(pending.models.is_none());
    }

    #[test]
    fn custom_list_is_capped() {
        let root = tempfile::tempdir().unwrap();
        let snap = store::read_store(root.path(), 1000, "alice");
        let mut pending = Pending::default();
        let add = |pending: &mut Pending| {
            add_custom_in(
                pending,
                &snap,
                "M".to_string(),
                ModelTask::Detection,
                None,
                ABC_SHA256.to_string(),
            )
        };
        for _ in 0..MAX_CUSTOM_MODELS {
            add(&mut pending).unwrap();
        }
        assert_eq!(
            add(&mut pending).err(),
            Some(format!(
                "You can have at most {MAX_CUSTOM_MODELS} custom models. Delete one first."
            ))
        );
    }

    fn temp_model(bytes: &[u8]) -> File {
        let mut file = tempfile::tempfile().unwrap();
        file.write_all(bytes).unwrap();
        file
    }

    #[test]
    fn model_file_is_hashed_and_checked() {
        let model = hash_model_file(temp_model(b"\x08abc"), 16).unwrap();
        assert_eq!(model.len, 4);
        assert_eq!(model.sha256, hex_encode(Sha256::digest(b"\x08abc")));

        assert!(hash_model_file(temp_model(b""), 16).is_err(), "empty");
        assert!(hash_model_file(temp_model(b"<html>"), 16).is_err(), "html");
        assert!(
            hash_model_file(temp_model(b"\x08abc"), 3).is_err(),
            "too large"
        );
    }

    #[test]
    fn install_request_frames_each_file() {
        let mut models = vec![
            hash_model_file(temp_model(b"\x08\n\0end\n"), 64).unwrap(),
            hash_model_file(temp_model(b"\x08"), 64).unwrap(),
        ];
        let mut out = Vec::new();
        write_install_request(&mut out, &mut models).unwrap();
        let expected = [
            b"BIOPASS-MODELS 1\n".to_vec(),
            format!("model {} 7\n", models[0].sha256).into_bytes(),
            b"\x08\n\0end\n".to_vec(),
            format!("model {} 1\n", models[1].sha256).into_bytes(),
            b"\x08".to_vec(),
            b"end\n".to_vec(),
        ]
        .concat();
        assert_eq!(out, expected);

        models[0].file.set_len(2).unwrap();
        assert!(write_install_request(&mut Vec::new(), &mut models).is_err());
    }

    #[test]
    fn delete_protection_counts_disabled_methods() {
        let mut config = crate::config::BiopassConfig::default();
        config.methods.face.enable = false;
        config.methods.face.anti_spoofing.enable = false;
        config.methods.face.detection.model_id = "det".into();
        config.methods.face.recognition.model_id = "rec".into();
        config.methods.face.anti_spoofing.model.model_id = "spoof".into();
        for id in ["det", "rec", "spoof"] {
            assert!(is_model_referenced(&config, id), "{id}");
        }
        assert!(!is_model_referenced(&config, "other"));
        config.methods.face.anti_spoofing.model.model_id = String::new();
        assert!(!is_model_referenced(&config, ""));
    }

    #[test]
    fn model_urls_must_be_https() {
        assert!(require_https("https://example.com/m.onnx").is_ok());
        assert!(require_https("HTTPS://example.com/m.onnx").is_ok());
        assert!(require_https("http://example.com/m.onnx").is_err());
        assert!(require_https("ftp://example.com/m.onnx").is_err());
        assert!(require_https("file:///tmp/m.onnx").is_err());
        assert!(require_https("example.com/m.onnx").is_err());
        assert!(require_https("https://").is_err());
    }

    #[test]
    fn sha256_must_match_pin() {
        assert!(verify_sha256(ABC_SHA256, ABC_SHA256).is_ok());
        assert!(verify_sha256(&ABC_SHA256.to_uppercase(), ABC_SHA256).is_ok());
        assert!(verify_sha256(&"0".repeat(64), ABC_SHA256).is_err());
        assert!(verify_sha256("", ABC_SHA256).is_err());
    }

    #[test]
    fn size_cap_allows_up_to_the_limit() {
        assert!(check_size(0, 3).is_ok());
        assert!(check_size(3, 3).is_ok());
        assert!(check_size(4, 3).is_err());
        assert!(check_size(MAX_MODEL_BYTES, MAX_MODEL_BYTES).is_ok());
        assert!(check_size(MAX_MODEL_BYTES + 1, MAX_MODEL_BYTES).is_err());
    }

    #[test]
    fn builtin_model_url_is_named_by_hash() {
        let known = known_model("minifas-v2").unwrap();
        let url = builtin_model_url(known.sha256);
        assert_eq!(
            url,
            "https://packages.phucvinh57.dev/biopass/models/af2381b88f38769222ed93379e12444e2a50814575de1c46170de570c55a42b6.onnx"
        );
        assert!(require_https(&url).is_ok(), "{url}");
    }

    #[test]
    fn fetch_script_lists_every_builtin() {
        let script = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../auth/face/fetch-models.sh");
        let script = std::fs::read_to_string(script).unwrap();
        let listed: Vec<&str> = script
            .lines()
            .filter(|line| line.starts_with("fetch "))
            .collect();
        let expected: Vec<String> = KNOWN_MODELS
            .iter()
            .map(|m| format!("fetch {} {}", m.filename, m.sha256))
            .collect();
        assert_eq!(listed, expected);
    }

    /// auth/face/fetch-models.sh downloads auth/face/models/*.onnx. When the
    /// files are there, the pins must match them.
    #[test]
    fn builtin_pins_match_repo_models() {
        let repo_models = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../auth/face/models");
        for known in KNOWN_MODELS {
            let Ok(file) = File::open(repo_models.join(known.filename)) else {
                continue;
            };
            let Ok(model) = hash_model_file(file, MAX_MODEL_BYTES) else {
                continue;
            };
            assert_eq!(model.sha256, known.sha256, "{}", known.filename);
            assert_eq!(model.len, known.size, "{}", known.filename);
        }
    }

    #[test]
    fn name_is_trimmed_and_bounded() {
        assert_eq!(validate_name("  My model \n").unwrap(), "My model");
        assert_eq!(
            validate_name(" \t ").unwrap_err(),
            "Model name cannot be empty"
        );
        assert_eq!(validate_name("").unwrap_err(), "Model name cannot be empty");

        let max = "a".repeat(MAX_NAME_LEN);
        assert_eq!(validate_name(&format!(" {max} ")).unwrap(), max);
        assert_eq!(
            validate_name(&"a".repeat(MAX_NAME_LEN + 1)).unwrap_err(),
            "Model name is too long"
        );
        // The limit is in bytes: 43 three-byte characters are 129 bytes.
        assert_eq!(
            validate_name(&"\u{20ac}".repeat(43)).unwrap_err(),
            "Model name is too long"
        );
        assert!(validate_name("a\nb").is_err());
        assert!(validate_name("a\u{7f}b").is_err());
    }

    #[test]
    fn slug_is_lowercase_ascii_with_single_dashes() {
        for (name, slug) in [
            ("YOLOv8n Face", "yolov8n-face"),
            ("  edge face  ", "edge-face"),
            ("a__b..c", "a-b-c"),
            ("--x--", "x"),
            ("caf\u{e9} 2", "caf-2"),
            ("v1.2/onnx", "v1-2-onnx"),
            ("", "model"),
            ("!!!", "model"),
            ("\u{4e2d}\u{6587}", "model"),
        ] {
            assert_eq!(slugify(name), slug, "{name:?}");
        }
    }

    #[test]
    fn hex_is_lowercase_two_digits_per_byte() {
        assert_eq!(hex_encode([]), "");
        assert_eq!(hex_encode([0x00, 0x0f, 0xa0, 0xff]), "000fa0ff");
    }

    fn exit_message(code: Option<i32>) -> Option<String> {
        TOOL.exit_message(code)
    }

    /// Every message is shown to the user as it is, so each one is pinned.
    #[test]
    fn exit_messages_are_pinned() {
        let pinned = [
            (2, "Internal error: biopass-models was called with bad arguments."),
            (3, "biopass-models must be started through pkexec."),
            (4, "The model could not be sent to biopass-models (too large, or it took too long)."),
            (5, "The model file changed while it was being installed."),
            (6, "Not a usable ONNX model. Models that keep their weights in a separate file are not supported."),
            (7, "/var/lib/biopass/models has unsafe ownership or permissions."),
            (8, "Could not write to /var/lib/biopass/models."),
            (126, "Authentication was cancelled."),
            (127, "Not authorized. Installing models needs an administrator's password."),
        ];
        for (code, message) in pinned {
            assert_eq!(exit_message(Some(code)).as_deref(), Some(message));
        }
        assert_eq!(exit_message(Some(0)), None);
        assert_eq!(
            exit_message(Some(42)).as_deref(),
            Some("biopass-models failed (exit code 42).")
        );
        assert_eq!(
            exit_message(None).as_deref(),
            Some("biopass-models was killed.")
        );
    }

    /// download() relies on this text for a 404, with no special case.
    #[test]
    fn not_found_status_reads_as_before() {
        assert_eq!(
            format!(
                "Download failed with status {}",
                reqwest::StatusCode::NOT_FOUND
            ),
            "Download failed with status 404 Not Found"
        );
    }
}
