//! Runs the root tools through pkexec. Requests go to stdin, never into a file.

use std::io::{self, ErrorKind};
use std::os::unix::fs::MetadataExt;
use std::process::{ChildStdin, Command, Stdio};

const PKEXEC: &str = "/usr/bin/pkexec";

/// pkexec's own exit codes.
pub const EXIT_CANCELLED: i32 = 126;
pub const EXIT_NOT_AUTHORIZED: i32 = 127;

pub const CANCELLED: &str = "Authentication was cancelled.";
pub const NOT_AUTHORIZED: &str =
    "Not authorized. Biopass needs a polkit authentication agent to ask for the password.";

/// The current process's uid: /proc/self belongs to it.
pub fn current_uid() -> Result<u32, String> {
    std::fs::metadata("/proc/self")
        .map(|m| m.uid())
        .map_err(|e| format!("Could not determine the current user: {e}"))
}

pub fn run(
    tool: &str,
    args: &[&str],
    feed: impl FnOnce(&mut ChildStdin) -> io::Result<()>,
) -> Result<Option<i32>, String> {
    let mut child = Command::new(PKEXEC)
        .arg(tool)
        .args(args)
        .stdin(Stdio::piped())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .spawn()
        .map_err(|e| match e.kind() {
            ErrorKind::NotFound => "pkexec is not installed.".to_string(),
            _ => format!("Failed to start pkexec: {e}"),
        })?;
    if let Some(mut stdin) = child.stdin.take() {
        // A write error means the tool exited early. Its exit code says why.
        let _ = feed(&mut stdin);
    }
    let status = child
        .wait()
        .map_err(|e| format!("Failed to wait for pkexec: {e}"))?;
    Ok(status.code())
}
