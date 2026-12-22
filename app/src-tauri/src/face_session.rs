use std::io::{self, BufRead, BufReader, Read, Write};
use std::path::Path;
use std::process::{Child, ChildStdin, Command, Stdio};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::{self, Receiver, RecvTimeoutError};
use std::sync::{Arc, Mutex, MutexGuard};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

use base64::{engine::general_purpose, Engine as _};
use serde::Serialize;
use tauri::{AppHandle, Emitter, State};

use crate::blocking::run_blocking;
use crate::config::IrCalibration;
use crate::face::add_pending_face;
use crate::models;
use crate::store::{self, IrCalibrationCapture, PendingState, MAX_FACE_BYTES};

const PREVIEW_EVENT: &str = "face-preview-frame";
const FRAME_INTERVAL_MS: u64 = 33; // ~30fps ceiling

// Upper bound on one JPEG frame. A larger header means the stream is corrupt.
const MAX_FRAME_BYTES: usize = 32 * 1024 * 1024;
// Opening the camera and loading the model can take a while.
const READY_TIMEOUT: Duration = Duration::from_secs(20);
const FRAME_TIMEOUT: Duration = Duration::from_secs(5);
const CAPTURE_TIMEOUT: Duration = Duration::from_secs(15);
const QUIT_GRACE: Duration = Duration::from_millis(500);
const KILL_WAIT: Duration = Duration::from_secs(2);

/// Reads the helper's stdout through a pump thread so a read can time out.
struct ChanReader {
    rx: Receiver<Vec<u8>>,
    buf: Vec<u8>,
    pos: usize,
    deadline: Option<Instant>,
}

impl ChanReader {
    fn new(rx: Receiver<Vec<u8>>) -> Self {
        Self {
            rx,
            buf: Vec::new(),
            pos: 0,
            deadline: None,
        }
    }

    fn spawn<R: Read + Send + 'static>(mut src: R) -> Self {
        let (tx, rx) = mpsc::channel();
        thread::spawn(move || {
            let mut chunk = vec![0u8; 64 * 1024];
            loop {
                match src.read(&mut chunk) {
                    Ok(0) => break,
                    Ok(n) => {
                        if tx.send(chunk[..n].to_vec()).is_err() {
                            break;
                        }
                    }
                    Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
                    Err(_) => break,
                }
            }
        });
        Self::new(rx)
    }

    fn set_timeout(&mut self, timeout: Duration) {
        self.deadline = Some(Instant::now() + timeout);
    }
}

impl Read for ChanReader {
    fn read(&mut self, out: &mut [u8]) -> io::Result<usize> {
        if self.pos == self.buf.len() {
            let chunk = match self.deadline {
                Some(d) => self
                    .rx
                    .recv_timeout(d.saturating_duration_since(Instant::now())),
                None => self.rx.recv().map_err(|_| RecvTimeoutError::Disconnected),
            };
            match chunk {
                Ok(c) => {
                    self.buf = c;
                    self.pos = 0;
                }
                Err(RecvTimeoutError::Timeout) => {
                    return Err(io::Error::new(
                        io::ErrorKind::TimedOut,
                        "helper did not reply in time",
                    ))
                }
                Err(RecvTimeoutError::Disconnected) => return Ok(0),
            }
        }
        let n = out.len().min(self.buf.len() - self.pos);
        out[..n].copy_from_slice(&self.buf[self.pos..self.pos + n]);
        self.pos += n;
        Ok(n)
    }
}

struct ChildIO<W = ChildStdin> {
    stdin: W,
    stdout: BufReader<ChanReader>,
}

impl<W: Write> ChildIO<W> {
    fn send(&mut self, cmd: &[u8], timeout: Duration) -> io::Result<()> {
        self.stdin.write_all(cmd)?;
        self.stdin.flush()?;
        self.stdout.get_mut().set_timeout(timeout);
        Ok(())
    }
}

/// Kills and reaps the helper on drop, so no early return leaks it.
pub(crate) struct ChildGuard(Mutex<Option<Child>>);

// An error from `try_wait` counts as gone.
fn exited_within(mut try_wait: impl FnMut() -> io::Result<bool>, limit: Duration) -> bool {
    let deadline = Instant::now() + limit;
    loop {
        match try_wait() {
            Ok(true) | Err(_) => return true,
            Ok(false) if Instant::now() >= deadline => return false,
            Ok(false) => thread::sleep(Duration::from_millis(20)),
        }
    }
}

impl ChildGuard {
    pub(crate) fn new(child: Child) -> Self {
        Self(Mutex::new(Some(child)))
    }

    pub(crate) fn child(&self) -> MutexGuard<'_, Option<Child>> {
        self.0.lock().unwrap_or_else(|e| e.into_inner())
    }

    // SIGKILL, then wait at most KILL_WAIT. A helper stuck in the kernel (D
    // state) only dies when its syscall returns. It is then reaped on a
    // detached thread so the caller (and any lock it holds) is not blocked.
    pub(crate) fn kill(&self) {
        let mut slot = self.child();
        let Some(c) = slot.as_mut() else { return };
        let _ = c.kill();
        if exited_within(|| c.try_wait().map(|s| s.is_some()), KILL_WAIT) {
            return;
        }
        eprintln!("face preview: helper did not exit after SIGKILL; reaping in background");
        if let Some(mut c) = slot.take() {
            thread::spawn(move || {
                let _ = c.wait();
            });
        }
    }

    fn reap(&self, grace: Duration) {
        let exited = {
            let mut slot = self.child();
            match slot.as_mut() {
                Some(c) => exited_within(|| c.try_wait().map(|s| s.is_some()), grace),
                None => true,
            }
        };
        if !exited {
            self.kill();
        }
    }
}

impl Drop for ChildGuard {
    fn drop(&mut self) {
        self.kill();
    }
}

struct PreviewSession {
    camera: Option<String>,
    ir_camera: Option<String>,
    child: Arc<ChildGuard>,
    io: Arc<Mutex<ChildIO>>,
    stop: Arc<AtomicBool>,
    thread: Option<JoinHandle<()>>,
}

impl PreviewSession {
    fn is_alive(&self) -> bool {
        self.thread.as_ref().is_some_and(|t| !t.is_finished())
    }
}

impl Drop for PreviewSession {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::Relaxed);
        if let Some(t) = self.thread.take() {
            let _ = t.join();
        }
        if let Ok(mut io) = self.io.lock() {
            let _ = io.stdin.write_all(b"QUIT\n");
            let _ = io.stdin.flush();
        }
        self.child.reap(QUIT_GRACE);
    }
}

type Slot = Arc<Mutex<Option<PreviewSession>>>;

#[derive(Default, Clone)]
pub struct PreviewState(Slot);

impl PreviewState {
    /// Ends the running preview, if any, which frees the camera.
    pub(crate) fn stop(&self) -> Result<(), String> {
        let sess = lock_slot(&self.0)?.take();
        drop(sess);
        Ok(())
    }
}

pub(crate) fn helper_path() -> String {
    pick_helper(|p| Path::new(p).exists())
}

fn pick_helper(exists: impl Fn(&str) -> bool) -> String {
    [
        "/usr/bin/biopass-helper",
        "../../auth/build/pam/biopass-helper",
    ]
    .into_iter()
    .find(|p| exists(p))
    .unwrap_or("biopass-helper")
    .into()
}

fn face_file_name(ts_millis: u128) -> String {
    format!("face_{ts_millis}.jpg")
}

fn read_line_trim<R: BufRead>(reader: &mut R) -> io::Result<String> {
    let mut line = String::new();
    let n = reader.read_line(&mut line)?;
    if n == 0 {
        return Err(io::Error::new(
            io::ErrorKind::UnexpectedEof,
            "child closed stdout",
        ));
    }
    if line.ends_with('\n') {
        line.pop();
    }
    if line.ends_with('\r') {
        line.pop();
    }
    Ok(line)
}

// Skips stray lines on the helper's stdout, or one would be taken as the reply
// and leave the real one queued for the next command.
fn read_reply<R: BufRead>(reader: &mut R, is_reply: impl Fn(&str) -> bool) -> io::Result<String> {
    loop {
        let line = read_line_trim(reader)?;
        if is_reply(&line) {
            return Ok(line);
        }
    }
}

fn is_ready_reply(line: &str) -> bool {
    line == "READY" || line.starts_with("ERR")
}

fn frame_len(line: &str) -> Option<usize> {
    line.strip_prefix("OK ")?.split(' ').next()?.parse().ok()
}

/// In frame pixels, largest first (the face a capture would take).
#[derive(Debug, Default, Clone, PartialEq, Serialize)]
struct FrameFaces {
    width: u32,
    height: u32,
    faces: Vec<[u32; 4]>,
}

/// Parses `OK <n> <w> <h> <count> [<x1> <y1> <x2> <y2>]*count`. Malformed boxes
/// are dropped, never failing the frame.
fn frame_faces(line: &str) -> FrameFaces {
    fn parse(line: &str) -> Option<FrameFaces> {
        let mut tokens = line.strip_prefix("OK ")?.split(' ').skip(1);
        let mut next = || -> Option<u32> { tokens.next()?.parse().ok() };
        let (width, height, count) = (next()?, next()?, next()?);
        let mut faces = Vec::new();
        for _ in 0..count {
            let b = [next()?, next()?, next()?, next()?];
            if b[0] >= b[2] || b[1] >= b[3] || b[2] > width || b[3] > height {
                return None;
            }
            faces.push(b);
        }
        tokens.next().is_none().then_some(FrameFaces {
            width,
            height,
            faces,
        })
    }
    parse(line).unwrap_or_default()
}

#[derive(Clone, Serialize)]
struct PreviewFrame {
    jpeg: String,
    #[serde(flatten)]
    faces: FrameFaces,
}

fn is_frame_reply(line: &str) -> bool {
    frame_len(line).is_some() || line.starts_with("ERR")
}

fn is_capture_reply(line: &str) -> bool {
    frame_len(line).is_some() || line == "NO_FACE" || line.starts_with("ERR")
}

/// `Ok(Err(msg))` is a failure the helper reported.
fn wait_ready<W: Write>(io: &mut ChildIO<W>, timeout: Duration) -> io::Result<Result<(), String>> {
    io.stdout.get_mut().set_timeout(timeout);
    let line = read_reply(&mut io.stdout, is_ready_reply)?;
    Ok(if line == "READY" { Ok(()) } else { Err(line) })
}

fn read_payload<R: Read>(reader: &mut R, len: usize, max: usize) -> io::Result<Vec<u8>> {
    if len > max {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            format!("reply of {len} bytes exceeds {max}"),
        ));
    }
    let mut buf = vec![0u8; len];
    reader.read_exact(&mut buf)?;
    Ok(buf)
}

/// `FRAME` -> `OK <n> <faces>\n<n bytes>` (Some) | `ERR <msg>` (None).
/// An `Err` leaves the stream out of sync, so the caller must drop the helper.
fn request_frame<W: Write>(
    io: &mut ChildIO<W>,
    timeout: Duration,
) -> io::Result<Option<(Vec<u8>, FrameFaces)>> {
    io.send(b"FRAME\n", timeout)?;
    let header = read_reply(&mut io.stdout, is_frame_reply)?;
    let Some(len) = frame_len(&header) else {
        return Ok(None);
    };
    let jpeg = read_payload(&mut io.stdout, len, MAX_FRAME_BYTES)?;
    Ok(Some((jpeg, frame_faces(&header))))
}

#[derive(Debug, PartialEq)]
enum CaptureReply {
    Face(Vec<u8>, Option<IrCalibration>),
    NoFace,
    Failed(String),
}

fn capture_calibration(line: &str) -> io::Result<Option<IrCalibration>> {
    let fields: Vec<_> = line.split(' ').collect();
    if fields.len() == 2 {
        return Ok(None);
    }
    let invalid = || io::Error::new(io::ErrorKind::InvalidData, "invalid IR calibration reply");
    if fields.len() != 7 {
        return Err(invalid());
    }
    let size = |i: usize| fields[i].parse::<u32>().map_err(|_| invalid());
    let calibration = IrCalibration {
        rgb_size: [size(2)?, size(3)?],
        ir_size: [size(4)?, size(5)?],
        area_ratio: fields[6].parse().map_err(|_| invalid())?,
    };
    if !calibration.is_valid() {
        return Err(invalid());
    }
    Ok(Some(calibration))
}

/// `CAPTURE` -> `OK <n> [rgb_w rgb_h ir_w ir_h area_ratio]\n<n bytes>` or an error.
fn request_capture<W: Write>(io: &mut ChildIO<W>, timeout: Duration) -> io::Result<CaptureReply> {
    io.send(b"CAPTURE\n", timeout)?;
    let line = read_reply(&mut io.stdout, is_capture_reply)?;
    if let Some(len) = frame_len(&line) {
        let calibration = capture_calibration(&line)?;
        return read_payload(&mut io.stdout, len, MAX_FACE_BYTES)
            .map(|jpeg| CaptureReply::Face(jpeg, calibration));
    }
    Ok(match line.as_str() {
        "NO_FACE" => CaptureReply::NoFace,
        _ => CaptureReply::Failed(line),
    })
}

fn frame_loop(
    app: AppHandle,
    io: Arc<Mutex<ChildIO>>,
    child: Arc<ChildGuard>,
    stop: Arc<AtomicBool>,
) {
    while !stop.load(Ordering::Relaxed) {
        let frame = match io.lock() {
            Ok(mut io) => request_frame(&mut io, FRAME_TIMEOUT),
            Err(_) => break,
        };
        match frame {
            Ok(Some((jpeg, faces))) => {
                let frame = PreviewFrame {
                    jpeg: general_purpose::STANDARD.encode(&jpeg),
                    faces,
                };
                let _ = app.emit(PREVIEW_EVENT, frame);
            }
            Ok(None) => {} // ERR from the helper: skip this frame.
            Err(e) => {
                if !stop.load(Ordering::Relaxed) {
                    eprintln!("face preview: helper failed: {e}");
                }
                // Stuck or out of sync: kill it so later commands fail fast.
                child.kill();
                break;
            }
        }
        thread::sleep(Duration::from_millis(FRAME_INTERVAL_MS));
    }
}

fn lock_slot(slot: &Slot) -> Result<MutexGuard<'_, Option<PreviewSession>>, String> {
    slot.lock().map_err(|e| e.to_string())
}

fn detection_model_sha256(pending: &PendingState) -> Result<String, String> {
    let snap = store::snapshot()?;
    let model_id = snap.config()?.methods.face.detection.model_id;
    let sha256 = models::resolve_sha256(&pending.lock(), &snap, &model_id)?
        .ok_or_else(|| format!("Detection model '{model_id}' is not in your model list"))?;
    if !models::is_installed(&sha256) {
        return Err(format!(
            "Detection model '{model_id}' is not installed. Install the models first."
        ));
    }
    Ok(sha256)
}

fn start(
    app: &AppHandle,
    slot: &Slot,
    detect_model: &str,
    camera: Option<String>,
    ir_camera: Option<String>,
) -> Result<(), String> {
    let camera = camera.filter(|path| !path.is_empty());
    let ir_camera = ir_camera.filter(|path| !path.is_empty());
    let mut guard = lock_slot(slot)?;
    // Checked under the slot lock: a test sets its flag before it takes this lock to stop the
    // preview, so a preview can't start between the two and fight it for the camera.
    if crate::test_login::is_running() {
        return Err("The camera is busy with a login test".to_string());
    }
    if guard.as_ref().is_some_and(PreviewSession::is_alive) {
        return Ok(());
    }
    *guard = None;

    let mut cmd = Command::new(helper_path());
    cmd.arg("preview-session")
        .arg("--model-sha256")
        .arg(detect_model)
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .stderr(Stdio::null());
    if let Some(cam) = &camera {
        cmd.arg("--camera").arg(cam);
    }

    if let Some(ir) = &ir_camera {
        cmd.arg("--ir-camera").arg(ir);
    }
    let mut child = cmd
        .spawn()
        .map_err(|e| format!("Failed to spawn helper: {e}"))?;
    let stdin = child.stdin.take();
    let stdout = child.stdout.take();
    // From here on, every early return kills and reaps the helper.
    let child = Arc::new(ChildGuard::new(child));
    let mut io = ChildIO {
        stdin: stdin.ok_or("missing stdin")?,
        stdout: BufReader::new(ChanReader::spawn(stdout.ok_or("missing stdout")?)),
    };

    wait_ready(&mut io, READY_TIMEOUT)
        .map_err(|e| format!("Helper did not respond: {e}"))?
        .map_err(|msg| format!("Helper failed to initialize: {msg}"))?;

    let io = Arc::new(Mutex::new(io));
    let stop = Arc::new(AtomicBool::new(false));
    let thread = {
        let (app, io, child, stop) = (app.clone(), io.clone(), child.clone(), stop.clone());
        thread::spawn(move || frame_loop(app, io, child, stop))
    };

    *guard = Some(PreviewSession {
        camera,
        ir_camera,
        child,
        io,
        stop,
        thread: Some(thread),
    });
    Ok(())
}

struct CapturedFace {
    jpeg: Vec<u8>,
    camera: Option<String>,
    ir_camera: Option<String>,
    ir_calibration: Option<IrCalibration>,
}

fn capture(slot: &Slot) -> Result<Option<CapturedFace>, String> {
    let guard = lock_slot(slot)?;
    let sess = guard.as_ref().ok_or("No active preview session")?;
    let reply = {
        let mut io = sess.io.lock().map_err(|e| e.to_string())?;
        request_capture(&mut io, CAPTURE_TIMEOUT)
    };
    match reply {
        Ok(CaptureReply::Face(jpeg, ir_calibration)) => {
            if sess.ir_camera.is_some() != ir_calibration.is_some() {
                return Err("The helper returned an unexpected IR calibration result".into());
            }
            Ok(Some(CapturedFace {
                jpeg,
                camera: sess.camera.clone(),
                ir_camera: sess.ir_camera.clone(),
                ir_calibration,
            }))
        }
        Ok(CaptureReply::NoFace) => Ok(None),
        Ok(CaptureReply::Failed(msg)) => Err(msg),
        Err(e) => {
            // Stuck or out of sync: kill it, which also ends the frame loop.
            sess.child.kill();
            Err(format!("Helper failed: {e}"))
        }
    }
}

const TASK: &str = "Preview";

#[tauri::command]
pub async fn start_face_preview(
    app: AppHandle,
    state: State<'_, PreviewState>,
    pending: State<'_, PendingState>,
    camera: Option<String>,
    ir_camera: Option<String>,
) -> Result<(), String> {
    let slot = state.0.clone();
    let detect_model = detection_model_sha256(&pending)?;
    run_blocking(TASK, move || {
        start(&app, &slot, &detect_model, camera, ir_camera)
    })
    .await
}

#[tauri::command]
pub async fn stop_face_preview(state: State<'_, PreviewState>) -> Result<(), String> {
    let state = state.inner().clone();
    run_blocking(TASK, move || state.stop()).await
}

#[derive(Debug, Serialize, specta::Type)]
pub struct FaceCaptureResult {
    pub name: String,
    pub camera: Option<String>,
    pub ir_camera: Option<String>,
    pub ir_calibration: Option<IrCalibration>,
}

#[tauri::command]
pub async fn capture_face_in_session(
    state: State<'_, PreviewState>,
    pending: State<'_, PendingState>,
) -> Result<FaceCaptureResult, String> {
    let slot = state.0.clone();
    let captured = run_blocking(TASK, move || capture(&slot))
        .await?
        .ok_or("No face detected. Please position your face in front of the camera.")?;

    let ts = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map_err(|e| format!("Failed to get timestamp: {e}"))?
        .as_millis();
    let name = face_file_name(ts);
    let saved = store::snapshot()?.faces;
    let mut pending = pending.lock();
    add_pending_face(&saved, &mut pending, name.clone(), captured.jpeg)?;
    let ir_calibration = captured.ir_calibration.map(|calibration| {
        pending.record_ir_calibration(
            name.clone(),
            IrCalibrationCapture {
                camera: captured.camera.clone(),
                ir_camera: captured.ir_camera.clone(),
                calibration,
            },
        )
    });
    Ok(FaceCaptureResult {
        name,
        camera: captured.camera,
        ir_camera: captured.ir_camera,
        ir_calibration,
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::Cursor;

    #[test]
    fn helper_path_prefers_installed_then_dev_build_then_path() {
        let installed = "/usr/bin/biopass-helper";
        let dev = "../../auth/build/pam/biopass-helper";
        assert_eq!(pick_helper(|_| true), installed);
        assert_eq!(pick_helper(|p| p == dev), dev);
        assert_eq!(pick_helper(|_| false), "biopass-helper");
    }

    #[test]
    fn captured_face_name_is_listed_as_a_face() {
        let name = face_file_name(1_700_000_000_123);
        assert_eq!(name, "face_1700000000123.jpg");
        assert!(crate::store::is_face_name(&name));
    }

    #[test]
    fn skips_log_noise_before_reply() {
        let mut r = Cursor::new(&b"[info] libcamera: noise\nREADY\n"[..]);
        assert_eq!(read_reply(&mut r, is_ready_reply).unwrap(), "READY");
    }

    #[test]
    fn frame_payload_does_not_leak_into_next_reply() {
        let mut r = Cursor::new(&b"log line\nOK 5\nab\ncdanother log\nNO_FACE\n"[..]);
        let header = read_reply(&mut r, is_frame_reply).unwrap();
        let mut buf = vec![0u8; frame_len(&header).unwrap()];
        r.read_exact(&mut buf).unwrap();
        assert_eq!(buf, b"ab\ncd");
        assert_eq!(read_reply(&mut r, is_capture_reply).unwrap(), "NO_FACE");
    }

    #[test]
    fn frame_err_is_a_reply() {
        let mut r = Cursor::new(&b"ERR capture failed\n"[..]);
        let header = read_reply(&mut r, is_frame_reply).unwrap();
        assert_eq!(frame_len(&header), None);
    }

    #[test]
    fn eof_without_reply_is_an_error() {
        let mut r = Cursor::new(&b"noise\n"[..]);
        assert!(read_reply(&mut r, is_capture_reply).is_err());
    }

    fn io_with(bytes: &[u8]) -> ChildIO<Vec<u8>> {
        let (tx, rx) = mpsc::channel();
        tx.send(bytes.to_vec()).unwrap();
        ChildIO {
            stdin: Vec::new(),
            stdout: BufReader::new(ChanReader::new(rx)),
        }
    }

    const T: Duration = Duration::from_secs(1);

    #[test]
    fn request_frame_reads_ok_and_bytes() {
        let mut io = io_with(b"noise\nOK 5\nab\ncd");
        assert_eq!(
            request_frame(&mut io, T).unwrap(),
            Some((b"ab\ncd".to_vec(), FrameFaces::default()))
        );
        assert_eq!(io.stdin, b"FRAME\n");
    }

    #[test]
    fn request_frame_reads_face_boxes() {
        let mut io = io_with(b"OK 2 640 480 2 10 20 110 140 300 40 350 90\nab");
        let (jpeg, faces) = request_frame(&mut io, T).unwrap().unwrap();
        assert_eq!(jpeg, b"ab");
        assert_eq!(
            faces,
            FrameFaces {
                width: 640,
                height: 480,
                faces: vec![[10, 20, 110, 140], [300, 40, 350, 90]],
            }
        );
    }

    #[test]
    fn frame_with_no_faces_has_size_only() {
        let faces = frame_faces("OK 2 640 480 0");
        assert_eq!((faces.width, faces.height), (640, 480));
        assert!(faces.faces.is_empty());
    }

    #[test]
    fn malformed_face_boxes_are_dropped() {
        for header in [
            "OK 2 640 480 2 10 20 110 140",   // fewer boxes than counted
            "OK 2 640 480 1 10 20 110 140 9", // trailing junk
            "OK 2 640 480 1 110 20 10 140",   // x1 >= x2
            "OK 2 640 480 1 10 20 700 140",   // outside the frame
            "OK 2 640 480 1 10 -20 110 140",  // negative
            "OK 2 640 480 x",                 // not a number
            "OK 2 640 480 0 abc",             // trailing non-numeric junk
            "OK 2 640 480 0 ",                // trailing space
        ] {
            assert_eq!(frame_faces(header), FrameFaces::default(), "{header}");
            assert_eq!(frame_len(header), Some(2), "{header}");
        }
    }

    #[test]
    fn request_frame_err_is_none() {
        let mut io = io_with(b"ERR capture failed\n");
        assert_eq!(request_frame(&mut io, T).unwrap(), None);
    }

    #[test]
    fn request_frame_short_read_is_error() {
        let mut io = io_with(b"OK 10\nabc");
        let e = request_frame(&mut io, T).unwrap_err();
        assert_eq!(e.kind(), io::ErrorKind::UnexpectedEof);
    }

    #[test]
    fn request_frame_garbage_header_is_skipped_until_eof() {
        let mut io = io_with(b"OK abc\nOK -5\n");
        let e = request_frame(&mut io, T).unwrap_err();
        assert_eq!(e.kind(), io::ErrorKind::UnexpectedEof);
    }

    #[test]
    fn request_frame_rejects_oversized_frame() {
        let header = format!("OK {}\n", MAX_FRAME_BYTES + 1);
        let mut io = io_with(header.as_bytes());
        let e = request_frame(&mut io, T).unwrap_err();
        assert_eq!(e.kind(), io::ErrorKind::InvalidData);
    }

    #[test]
    fn request_capture_replies() {
        let mut io = io_with(b"noise\nOK 5\nab\ncdNO_FACE\n");
        assert_eq!(
            request_capture(&mut io, T).unwrap(),
            CaptureReply::Face(b"ab\ncd".to_vec(), None)
        );
        // No path is sent: the helper writes no file.
        assert_eq!(io.stdin, b"CAPTURE\n");
        // The face bytes did not leak into the next reply.
        assert_eq!(request_capture(&mut io, T).unwrap(), CaptureReply::NoFace);

        let mut io = io_with(b"ERR jpeg encode failed\n");
        assert_eq!(
            request_capture(&mut io, T).unwrap(),
            CaptureReply::Failed("ERR jpeg encode failed".into())
        );
        let mut io = io_with(b"OK\n");
        assert!(request_capture(&mut io, T).is_err());
    }

    #[test]
    fn capture_reads_calibration_without_consuming_the_next_reply() {
        let mut io = io_with(b"OK 3 1280 720 340 340 2.8\nabcNO_FACE\n");
        assert_eq!(
            request_capture(&mut io, T).unwrap(),
            CaptureReply::Face(
                b"abc".to_vec(),
                Some(IrCalibration {
                    rgb_size: [1280, 720],
                    ir_size: [340, 340],
                    area_ratio: 2.8,
                })
            )
        );
        assert_eq!(request_capture(&mut io, T).unwrap(), CaptureReply::NoFace);
        for header in [
            "OK 3 1280 720",
            "OK 3 1280 720 340 340 NaN",
            "OK 3 1280 720 340 340 inf",
            "OK 3 0 720 340 340 2.8",
            "OK 3 1280 720 340 340 2.8 junk",
        ] {
            assert!(capture_calibration(header).is_err(), "{header}");
        }
    }

    #[test]
    fn request_capture_rejects_oversized_or_short_face() {
        let header = format!("OK {}\n", MAX_FACE_BYTES + 1);
        let e = request_capture(&mut io_with(header.as_bytes()), T).unwrap_err();
        assert_eq!(e.kind(), io::ErrorKind::InvalidData);
        let e = request_capture(&mut io_with(b"OK 10\nabc"), T).unwrap_err();
        assert_eq!(e.kind(), io::ErrorKind::UnexpectedEof);
    }

    #[test]
    fn wait_ready_replies() {
        assert!(wait_ready(&mut io_with(b"log\nREADY\n"), T)
            .unwrap()
            .is_ok());
        assert_eq!(
            wait_ready(&mut io_with(b"ERR failed to open camera\n"), T).unwrap(),
            Err("ERR failed to open camera".into())
        );
    }

    struct Stuck;
    impl Read for Stuck {
        fn read(&mut self, _: &mut [u8]) -> io::Result<usize> {
            loop {
                thread::park();
            }
        }
    }

    #[test]
    fn stuck_helper_times_out() {
        let mut io = ChildIO {
            stdin: Vec::new(),
            stdout: BufReader::new(ChanReader::spawn(Stuck)),
        };
        let start = Instant::now();
        let e = request_frame(&mut io, Duration::from_millis(100)).unwrap_err();
        assert_eq!(e.kind(), io::ErrorKind::TimedOut);
        assert!(start.elapsed() < Duration::from_secs(2));
    }

    #[test]
    fn wait_for_exit_is_bounded() {
        // A process that never exits (e.g. stuck in D state after SIGKILL).
        let start = Instant::now();
        assert!(!exited_within(|| Ok(false), Duration::from_millis(100)));
        assert!(start.elapsed() < Duration::from_secs(2));
        assert!(exited_within(|| Ok(true), Duration::from_secs(5)));
        assert!(exited_within(
            || Err(io::Error::other("ECHILD")),
            Duration::from_secs(5)
        ));
    }

    #[test]
    fn guard_kills_and_reaps_child_on_drop() {
        let child = Command::new("sleep").arg("30").spawn().unwrap();
        let proc_dir = format!("/proc/{}", child.id());
        let guard = ChildGuard::new(child);
        assert!(std::path::Path::new(&proc_dir).exists());
        let start = Instant::now();
        drop(guard);
        assert!(start.elapsed() < Duration::from_secs(5));
        assert!(!std::path::Path::new(&proc_dir).exists());
    }
}
