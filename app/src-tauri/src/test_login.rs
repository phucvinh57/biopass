//! "Test login": runs `biopass-helper test-login` as the app's user and turns
//! its status lines into a result for the settings page.

use std::io::{BufRead, BufReader, Read};
use std::process::{Command, Stdio};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::{self, RecvTimeoutError};
use std::thread;
use std::time::{Duration, Instant};

use serde::Serialize;
use tauri::State;

use crate::blocking::run_blocking;
use crate::face_session::{helper_path, ChildGuard, PreviewState};

// The helper's own budget is 40 s of scanning plus teardown, 60 s at most.
const TIMEOUT: Duration = Duration::from_secs(65);
// After the last status line the helper is only exiting.
const EXIT_GRACE: Duration = Duration::from_secs(5);
// The helper writes a few short lines. Anything past this is not its output.
const MAX_STATUS_BYTES: u64 = 64 * 1024;
// The helper's "scanning started" notice. The page already says so.
const SCAN_PROMPT: &str = "Looking for you...";

#[derive(Debug, Clone, Copy, Serialize, PartialEq, Eq, specta::Type)]
#[serde(rename_all = "lowercase")]
pub enum TestOutcome {
    Success,
    Failure,
    /// Face login did not run (not set up, turned off, remote session).
    Ignored,
    /// The helper gave no usable result.
    Unknown,
}

#[derive(Debug, Clone, Serialize, PartialEq, Eq, specta::Type)]
pub struct TestLoginResult {
    pub outcome: TestOutcome,
    /// The helper's reason code (`too_dark`, `no_face`, `not_set_up`, ...). None on success
    /// and when there is no result.
    pub reason: Option<String>,
    /// Extra notes from the helper, e.g. that remote sessions skip face login.
    pub messages: Vec<String>,
}

fn outcome_of(code: &str) -> TestOutcome {
    match code {
        "success" => TestOutcome::Success,
        "ignored" | "not_set_up" | "no_methods" => TestOutcome::Ignored,
        _ => TestOutcome::Failure,
    }
}

/// Reads the helper's status lines. The last `RESULT` decides. A success also needs a clean exit,
/// so a helper that died after printing it is not believed. No `RESULT` is `Unknown`.
fn parse_status<'a>(lines: impl IntoIterator<Item = &'a str>, exited_ok: bool) -> TestLoginResult {
    let mut messages = Vec::new();
    let mut code: Option<&str> = None;
    for line in lines {
        let (kind, text) = line.split_once(' ').unwrap_or((line, ""));
        let text = text.trim();
        match kind {
            "INFO" if !text.is_empty() && text != SCAN_PROMPT => messages.push(text.to_string()),
            "RESULT" if !text.is_empty() => code = Some(text),
            _ => {}
        }
    }
    let Some(code) = code else {
        return TestLoginResult {
            outcome: TestOutcome::Unknown,
            reason: None,
            messages,
        };
    };
    let outcome = outcome_of(code);
    if outcome == TestOutcome::Success && !exited_ok {
        return TestLoginResult {
            outcome: TestOutcome::Unknown,
            reason: None,
            messages,
        };
    }
    TestLoginResult {
        outcome,
        reason: (outcome != TestOutcome::Success).then(|| code.to_string()),
        messages,
    }
}

/// Reads status lines on a thread so the wait for them can time out.
fn pump_lines<R: Read + Send + 'static>(src: R) -> mpsc::Receiver<String> {
    let (tx, rx) = mpsc::channel();
    thread::spawn(move || {
        let mut reader = BufReader::new(src.take(MAX_STATUS_BYTES));
        let mut buf = Vec::new();
        loop {
            buf.clear();
            match reader.read_until(b'\n', &mut buf) {
                Ok(0) | Err(_) => return,
                Ok(_) => {
                    let line = String::from_utf8_lossy(&buf).trim_end().to_string();
                    if tx.send(line).is_err() {
                        return;
                    }
                }
            }
        }
    });
    rx
}

/// Whether the child exited with status 0, within `grace`. A child still running after that is
/// killed, which is not a clean exit.
fn exited_ok(child: &ChildGuard, grace: Duration) -> bool {
    let deadline = Instant::now() + grace;
    loop {
        let status = child.child().as_mut().map(|c| c.try_wait());
        match status {
            Some(Ok(Some(st))) => return st.success(),
            Some(Ok(None)) if Instant::now() < deadline => {
                thread::sleep(Duration::from_millis(20));
            }
            Some(Ok(None)) => {
                child.kill();
                return false;
            }
            Some(Err(_)) | None => return false,
        }
    }
}

/// Runs `cmd` (the helper) and reads its status lines until it ends or `timeout` passes.
fn run_status_command(mut cmd: Command, timeout: Duration) -> Result<TestLoginResult, String> {
    cmd.stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::null());
    let mut child = cmd
        .spawn()
        .map_err(|e| format!("Failed to spawn helper: {e}"))?;
    let stdout = child.stdout.take();
    // From here on, every return kills and reaps the helper.
    let child = ChildGuard::new(child);
    let rx = pump_lines(stdout.ok_or("missing stdout")?);

    let deadline = Instant::now() + timeout;
    let mut lines = Vec::new();
    let mut timed_out = false;
    loop {
        match rx.recv_timeout(deadline.saturating_duration_since(Instant::now())) {
            Ok(line) => lines.push(line),
            Err(RecvTimeoutError::Timeout) => {
                timed_out = true;
                break;
            }
            Err(RecvTimeoutError::Disconnected) => break,
        }
    }

    if timed_out {
        child.kill();
        let mut result = parse_status(lines.iter().map(String::as_str), false);
        result.outcome = TestOutcome::Failure;
        result.reason = Some("timeout".into());
        return Ok(result);
    }
    let ok = exited_ok(&child, EXIT_GRACE);
    Ok(parse_status(lines.iter().map(String::as_str), ok))
}

// One test at a time: two helpers would fight over the camera.
static RUNNING: AtomicBool = AtomicBool::new(false);

/// True while a login test owns the camera.
pub(crate) fn is_running() -> bool {
    RUNNING.load(Ordering::Acquire)
}

struct RunningGuard;

impl RunningGuard {
    fn acquire() -> Result<Self, String> {
        RUNNING
            .compare_exchange(false, true, Ordering::AcqRel, Ordering::Acquire)
            .map(|_| Self)
            .map_err(|_| "A login test is already running".to_string())
    }
}

impl Drop for RunningGuard {
    fn drop(&mut self) {
        RUNNING.store(false, Ordering::Release);
    }
}

/// Tries the saved face login once, as the user running the app. It reads the saved settings,
/// not the unsaved form.
#[tauri::command]
pub async fn test_face_login(preview: State<'_, PreviewState>) -> Result<TestLoginResult, String> {
    let preview = preview.inner().clone();
    run_blocking("Test login", move || {
        let _running = RunningGuard::acquire()?;
        // A running preview holds the camera.
        preview.stop()?;
        let mut cmd = Command::new(helper_path());
        cmd.arg("test-login");
        run_status_command(cmd, TIMEOUT)
    })
    .await
}

#[cfg(test)]
mod tests {
    use super::*;

    fn parse(text: &str, exited_ok: bool) -> TestLoginResult {
        parse_status(text.lines(), exited_ok)
    }

    #[test]
    fn success_needs_result_and_clean_exit() {
        let r = parse("INFO Looking for you...\nRESULT success\n", true);
        assert_eq!(r.outcome, TestOutcome::Success);
        assert_eq!(r.reason, None);
        assert!(r.messages.is_empty());
        assert_eq!(
            parse("RESULT success\n", false).outcome,
            TestOutcome::Unknown
        );
    }

    #[test]
    fn failures_carry_their_reason() {
        for code in [
            "too_dark",
            "no_face",
            "camera_unavailable",
            "spoof_rejected",
            "not_recognized",
            "timeout",
            "failed",
        ] {
            let r = parse(&format!("ERROR nope\nRESULT {code}\n"), false);
            assert_eq!(r.outcome, TestOutcome::Failure, "{code}");
            assert_eq!(r.reason.as_deref(), Some(code));
        }
    }

    #[test]
    fn skipped_runs_are_ignored() {
        for code in ["ignored", "not_set_up", "no_methods"] {
            let r = parse(&format!("RESULT {code}\n"), true);
            assert_eq!(r.outcome, TestOutcome::Ignored, "{code}");
            assert_eq!(r.reason.as_deref(), Some(code));
        }
    }

    #[test]
    fn info_lines_become_messages() {
        let r = parse(
            "INFO Face login is off in remote sessions\nINFO Looking for you...\nRESULT ignored\n",
            true,
        );
        assert_eq!(r.messages, ["Face login is off in remote sessions"]);
    }

    #[test]
    fn missing_result_is_unknown() {
        let r = parse("INFO hello\n", true);
        assert_eq!(r.outcome, TestOutcome::Unknown);
        assert_eq!(r.reason, None);
        assert_eq!(r.messages, ["hello"]);
        assert_eq!(parse("", true).outcome, TestOutcome::Unknown);
    }

    #[test]
    fn last_result_wins_and_junk_is_skipped() {
        let r = parse(
            "garbage\nRESULT\nRESULT no_face\nRESULT too_dark\nWHAT x\n",
            false,
        );
        assert_eq!(r.outcome, TestOutcome::Failure);
        assert_eq!(r.reason.as_deref(), Some("too_dark"));
    }

    #[test]
    fn unknown_codes_are_failures_with_that_reason() {
        let r = parse("RESULT from_the_future\n", true);
        assert_eq!(r.outcome, TestOutcome::Failure);
        assert_eq!(r.reason.as_deref(), Some("from_the_future"));
    }

    fn sh(script: &str) -> Command {
        let mut cmd = Command::new("/bin/sh");
        cmd.arg("-c").arg(script);
        cmd
    }

    #[test]
    fn runs_a_command_and_reads_its_lines() {
        let r = run_status_command(
            sh("echo 'INFO hi'; echo 'RESULT not_recognized'; exit 1"),
            Duration::from_secs(10),
        )
        .unwrap();
        assert_eq!(r.outcome, TestOutcome::Failure);
        assert_eq!(r.reason.as_deref(), Some("not_recognized"));
        assert_eq!(r.messages, ["hi"]);

        let r = run_status_command(sh("echo 'RESULT success'"), Duration::from_secs(10)).unwrap();
        assert_eq!(r.outcome, TestOutcome::Success);

        let r = run_status_command(sh("echo 'RESULT success'; exit 3"), Duration::from_secs(10))
            .unwrap();
        assert_eq!(r.outcome, TestOutcome::Unknown);
    }

    #[test]
    fn a_stuck_command_is_killed_at_the_timeout() {
        let started = Instant::now();
        let r = run_status_command(
            sh("echo 'INFO waiting'; exec sleep 30"),
            Duration::from_millis(300),
        )
        .unwrap();
        assert!(started.elapsed() < Duration::from_secs(10));
        assert_eq!(r.outcome, TestOutcome::Failure);
        assert_eq!(r.reason.as_deref(), Some("timeout"));
        assert_eq!(r.messages, ["waiting"]);
    }

    #[test]
    fn a_missing_helper_is_an_error() {
        let err = run_status_command(Command::new("/nonexistent/helper"), Duration::from_secs(1))
            .unwrap_err();
        assert!(err.starts_with("Failed to spawn helper"));
    }

    #[test]
    fn only_one_test_runs_at_a_time() {
        let first = RunningGuard::acquire().unwrap();
        assert!(RunningGuard::acquire().is_err());
        drop(first);
        assert!(RunningGuard::acquire().is_ok());
    }
}
