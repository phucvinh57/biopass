//! Getting a model file to biopass-models: download or read it as the user,
//! hash it, and stream it to `pkexec biopass-models install`. Everything
//! here handles bytes that are not trusted yet.

use std::fs::File;
use std::io::{self, Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use futures_util::StreamExt;
use sha2::{Digest, Sha256};

use super::is_installed;
use crate::paths::ensure_private_dir;
use crate::pkexec;

const MODELS_TOOL: &str = "/usr/libexec/biopass/biopass-models";
/// Each built-in model is stored once, under its hash, next to the package
/// repositories. auth/face/fetch-models.sh downloads from the same place.
const MODELS_URL: &str = "https://packages.phucvinh57.dev/biopass/models";
const CONNECT_TIMEOUT: Duration = Duration::from_secs(15);
const READ_TIMEOUT: Duration = Duration::from_secs(30);
const PROGRESS_THROTTLE_MS: u128 = 150;

/// Heuristic, not a parse: a serialized ModelProto starts with ir_version
/// (field 1, varint), i.e. byte 0x08. Rejects HTML error pages, JSON, etc.
/// biopass-models does the real check.
pub(super) fn looks_like_onnx(bytes: &[u8]) -> bool {
    matches!(bytes.first(), Some(0x08))
}

pub(super) fn hex_encode(bytes: impl AsRef<[u8]>) -> String {
    bytes
        .as_ref()
        .iter()
        .map(|b| format!("{:02x}", b))
        .collect()
}

pub(super) fn verify_sha256(actual_hex: &str, expected_hex: &str) -> Result<(), String> {
    if actual_hex.eq_ignore_ascii_case(expected_hex) {
        Ok(())
    } else {
        Err(format!(
            "checksum mismatch: expected sha256 {}, got {}",
            expected_hex, actual_hex
        ))
    }
}

pub(super) fn check_size(bytes: u64, max_bytes: u64) -> Result<(), String> {
    if bytes > max_bytes {
        return Err(format!("Model is larger than the {} byte limit", max_bytes));
    }
    Ok(())
}

/// A download's file is already unlinked, so it is gone when this is dropped.
#[derive(Debug)]
pub(super) struct ToInstall {
    pub(super) sha256: String,
    pub(super) len: u64,
    pub(super) file: File,
}

pub(super) fn hash_model_file(mut file: File, max_bytes: u64) -> Result<ToInstall, String> {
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

pub(super) fn write_install_request(
    out: &mut impl Write,
    models: &mut [ToInstall],
) -> io::Result<()> {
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

pub(super) const TOOL: pkexec::Tool = pkexec::Tool {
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

pub(super) fn install(mut models: Vec<ToInstall>) -> Result<(), String> {
    models.retain(|m| !is_installed(&m.sha256));
    if models.is_empty() {
        return Ok(());
    }
    TOOL.run(&["install"], |stdin| {
        write_install_request(stdin, &mut models)
    })
}

/// The user's runtime directory (tmpfs, 0700), never the home folder.
pub(super) fn download_dir() -> Result<PathBuf, String> {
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
pub(super) fn http_client() -> Result<reqwest::Client, String> {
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

pub(super) async fn download(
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
pub(super) fn builtin_model_url(sha256: &str) -> String {
    format!("{MODELS_URL}/{sha256}.onnx")
}

/// Plain http lets anyone on the path swap the model the PAM module will run.
pub(super) fn require_https(url: &str) -> Result<(), String> {
    let parsed = reqwest::Url::parse(url).map_err(|e| format!("Invalid URL: {}", e))?;
    if parsed.scheme() != "https" || !parsed.has_host() {
        return Err("URL must start with https://".to_string());
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::super::{known_model, MAX_MODEL_BYTES};
    use super::*;

    const ABC_SHA256: &str = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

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
