#include "face_auth.h"

#include <spdlog/spdlog.h>
#include <sys/stat.h>

#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "antispoof_check.h"
#include "auth_deadline.h"
#include "camera_capture.h"
#include "debug_image_io.h"
#include "frame_darkness.h"
#include "image_io.h"
#include "onnx_session.h"
#include "status_reporter.h"

namespace biopass {

// A colour capture already waiting at cancel can't be interrupted. It must still end
// before the PAM module kills the helper, or a result within the budget could be lost.
static_assert(kAuthBudget + std::chrono::milliseconds(kColorCaptureTimeoutMs) + kTeardownMargin <=
                  kHelperTimeout,
              "kAuthBudget leaves no room for an in-flight capture before kHelperTimeout");

namespace {

template <typename Engine, typename... Args>
std::unique_ptr<Engine> loadModel(const char* what, const std::string& username,
                                  const StoreRoot& root, const std::string& sha256,
                                  Args&&... args) {
  try {
    return makeEngineFromStore<Engine>(username, root, sha256, std::forward<Args>(args)...);
  } catch (const std::exception& e) {
    spdlog::error("FaceAuth: Failed to load {} model: {}, skipping", what, firstLine(e.what()));
    return nullptr;
  }
}

// Same string, or both name the same character device (by-id symlink and /dev/videoN).
bool sameCameraDevice(const std::string& a, const std::string& b) {
  if (a == b) {
    return true;
  }
  struct stat sa{};
  struct stat sb{};
  return stat(a.c_str(), &sa) == 0 && stat(b.c_str(), &sb) == 0 && S_ISCHR(sa.st_mode) &&
         S_ISCHR(sb.st_mode) && sa.st_rdev == sb.st_rdev;
}

// Higher wins. Timeout is added at the end of a session, only when nothing else is known.
int reasonRank(FaceFailReason reason) {
  switch (reason) {
    case FaceFailReason::SpoofRejected:
      return 5;
    case FaceFailReason::NotRecognized:
      return 4;
    case FaceFailReason::NoFace:
    case FaceFailReason::TooDark:
      return 3;
    case FaceFailReason::CameraUnavailable:
      return 2;
    case FaceFailReason::Timeout:
      return 1;
    case FaceFailReason::None:
      break;
  }
  return 0;
}

const char* reasonMessage(FaceFailReason reason) {
  switch (reason) {
    case FaceFailReason::TooDark:
      return "Too dark to see you. Turn on a light or check the camera isn't covered.";
    case FaceFailReason::NoFace:
      return "No face found. Look at the camera.";
    case FaceFailReason::CameraUnavailable:
      return "Camera is busy or unplugged.";
    case FaceFailReason::SpoofRejected:
      return "Face rejected by anti-spoofing.";
    case FaceFailReason::NotRecognized:
      return "Face not recognized.";
    case FaceFailReason::Timeout:
      return "Face login ran out of time.";
    case FaceFailReason::None:
      break;
  }
  return nullptr;
}

}  // namespace

const char* faceFailReasonCode(FaceFailReason reason) {
  switch (reason) {
    case FaceFailReason::CameraUnavailable:
      return "camera_unavailable";
    case FaceFailReason::TooDark:
      return "too_dark";
    case FaceFailReason::NoFace:
      return "no_face";
    case FaceFailReason::SpoofRejected:
      return "spoof_rejected";
    case FaceFailReason::NotRecognized:
      return "not_recognized";
    case FaceFailReason::Timeout:
      return "timeout";
    case FaceFailReason::None:
      break;
  }
  return "";
}

void FaceAuth::noteFailReason(FaceFailReason reason) {
  if (reasonRank(reason) > reasonRank(session_fail_reason_)) {
    session_fail_reason_ = reason;
  }
}

FaceAuth::FaceAuth(const FaceMethodConfig& config, const std::string& username, UserData data,
                   CameraOpener open_camera, CameraShareProbe share_camera)
    : face_config_(withCameraProfile(config, isCharDevice, &camera_profile_)),
      username_(username),
      data_(std::move(data)),
      open_camera_(open_camera ? std::move(open_camera) : CameraOpener(openCameraSession)) {
  const auto& ir_camera = face_config_.anti_spoofing.ir_camera;
  sequential_ir_ = ir_camera && !ir_camera->empty() && !irIsMainCamera() &&
                   share_camera(face_config_.camera, *ir_camera);
}

bool FaceAuth::irIsMainCamera() const {
  const auto& camera = face_config_.camera;
  const auto& ir_camera = face_config_.anti_spoofing.ir_camera;
  return camera && ir_camera && !camera->empty() && !ir_camera->empty() &&
         sameCameraDevice(*camera, *ir_camera);
}

// An IR main camera may offer only NV12/YUYV, which a colour request would not treat
// as grey. Ask for grey so every capture warms up and keeps the brightest of several frames.
std::unique_ptr<ICameraCaptureSession> FaceAuth::openMainCamera() const {
  if (irIsMainCamera()) {
    return open_camera_(face_config_.camera, CameraCaptureFormat::V4L2Grey, kIrCaptureWarmupFrames,
                        kColorCaptureTimeoutMs);
  }
  return open_camera_(face_config_.camera, CameraCaptureFormat::Default, kColorCaptureWarmupFrames,
                      kColorCaptureTimeoutMs);
}

bool FaceAuth::isAvailable() const {
  if (!camera_session_ || !camera_session_->isOpen()) {
    camera_session_.reset();
    camera_session_ = openMainCamera();
  }
  if (!camera_session_ || !camera_session_->isOpen()) {
    camera_session_.reset();
    return false;
  }
  return true;
}

// Separate cameras can keep both sessions open. For two nodes of a
// single camera, release RGB after capturing its frame, before opening IR.
ICameraCaptureSession* FaceAuth::irPresenceSession() {
  const auto& ir_camera = face_config_.anti_spoofing.ir_camera;
  if (!ir_camera || ir_camera->empty()) {
    return nullptr;
  }
  if (irIsMainCamera()) {
    spdlog::debug("FaceAuth: IR camera is the main camera; reusing its session");
    return camera_session_.get();
  }
  if (!ir_camera_session_ || !ir_camera_session_->isOpen()) {
    ir_camera_session_.reset();
    if (sequential_ir_) {
      camera_session_.reset();
    }
    // The libcamera object opens the default (RGB) node for both paths.
    const auto format =
        sequential_ir_ ? CameraCaptureFormat::DirectV4L2Grey : CameraCaptureFormat::V4L2Grey;
    ir_camera_session_ =
        open_camera_(*ir_camera, format, kIrCaptureWarmupFrames, kIrCaptureTimeoutMs);
    if (!ir_camera_session_) {
      spdlog::warn("FaceAuth: Could not open IR camera session on '{}'", *ir_camera);
    }
  }
  return ir_camera_session_.get();
}

bool FaceAuth::ensureModelsLoaded() {
  if (detector_ && recognizer_) {
    return true;
  }

  const auto detectModel = data_.resolveModel(face_config_.detection.model_id);
  const auto recogModel = data_.resolveModel(face_config_.recognition.model_id);
  if (!detectModel || !recogModel) {
    spdlog::error("FaceAuth: Detection or recognition model id is not known");
    return false;
  }

  detector_ = loadModel<FaceDetection>("detection", username_, data_.root, detectModel->sha256, 640,
                                       face_config_.detection.threshold);
  if (!detector_) {
    return false;
  }
  spdlog::debug("FaceAuth: Detection model loaded | threshold={:.3f}",
                face_config_.detection.threshold);

  recognizer_ = loadModel<FaceRecognition>("recognition", username_, data_.root, recogModel->sha256,
                                           112, face_config_.recognition.threshold);
  if (!recognizer_) {
    detector_.reset();
    return false;
  }
  spdlog::debug("FaceAuth: Recognition model loaded | threshold={:.3f}",
                face_config_.recognition.threshold);

  return true;
}

void FaceAuth::beginAuthenticationSession() {
  face_detected_ = false;
  attempt_threw_ = false;
  matched_ = false;
  timed_out_ = false;
  session_fail_reason_ = FaceFailReason::None;
  last_fail_reason_ = FaceFailReason::None;
  if (!camera_session_) {
    camera_session_ = openMainCamera();
  }
  // Opened lazily in authenticate(), right before the anti-spoofing check.
  // Opening it here would stream IR alongside every colour capture and share
  // USB bandwidth.
  ensureModelsLoaded();
}

void FaceAuth::finishSessionFeedback() {
  // Cancelled without the deadline means another method already succeeded
  // (parallel mode): say nothing then.
  const bool cancelled = cancel_signal_ && cancel_signal_->load();
  const bool sibling_won = cancelled && !timed_out_;

  FaceFailReason reason = session_fail_reason_;
  // Every captured frame was dark and faceless: probably a closed privacy
  // shutter or a covered lens, not a stranger.
  if ((reason == FaceFailReason::NoFace || reason == FaceFailReason::CameraUnavailable) &&
      frames_captured_ > 0 && covered_frames_ == frames_captured_) {
    spdlog::warn("FaceAuth: All {} frames were dark, camera appears covered", frames_captured_);
    reason = FaceFailReason::TooDark;
  }
  if (reason == FaceFailReason::None && timed_out_) {
    reason = FaceFailReason::Timeout;
  }
  if (matched_ || sibling_won) {
    reason = FaceFailReason::None;
  }

  if (const char* message = reasonMessage(reason)) {
    reportError(message);
  }
  last_fail_reason_ = reason;

  scan_announced_ = false;
  frames_captured_ = 0;
  covered_frames_ = 0;
  cancel_signal_ = nullptr;
}

void FaceAuth::endAuthenticationSession() {
  finishSessionFeedback();
  ir_camera_session_.reset();
  camera_session_.reset();
}

// Anything thrown is a failed attempt, never a match. Camera sessions are dropped
// since they may be mid-capture.
AuthResult FaceAuth::authenticate(const std::string& username, const AuthConfig& config,
                                  std::atomic<bool>* cancel_signal) {
  try {
    return attempt(username, config, cancel_signal);
  } catch (const std::exception& e) {
    spdlog::error("FaceAuth: attempt threw, failing it: {}", e.what());
  } catch (...) {
    spdlog::error("FaceAuth: attempt threw, failing it");
  }
  attempt_threw_ = true;
  ir_camera_session_.reset();
  camera_session_.reset();
  return AuthResult::Failure;
}

AuthResult FaceAuth::attempt(const std::string& username, const AuthConfig& config,
                             std::atomic<bool>* cancel_signal) {
  if (!camera_session_) {
    camera_session_ = openMainCamera();
  }
  if (!camera_session_ || !camera_session_->isOpen()) {
    spdlog::error("FaceAuth: Could not open camera");
    // One more open tells a missing camera (Unavailable) from a passing failure (Retry).
    camera_session_.reset();
    camera_session_ = openMainCamera();
    if (!camera_session_ || !camera_session_->isOpen()) {
      camera_session_.reset();
      noteFailReason(FaceFailReason::CameraUnavailable);
      return AuthResult::Unavailable;
    }
    return AuthResult::Retry;
  }

  const std::vector<std::string> enrolledFaces =
      data_.store ? data_.store->faceNames() : std::vector<std::string>{};
  if (enrolledFaces.empty()) {
    spdlog::error("FaceAuth: No face enrolled for user {}, skipping", username);
    return AuthResult::Unavailable;
  }

  if (!ensureModelsLoaded()) {
    spdlog::error("FaceAuth: Models not available for user {}, skipping", username);
    return AuthResult::Unavailable;
  }

  cancel_signal_ = cancel_signal;
  if (cancel_signal && cancel_signal->load()) {
    return AuthResult::Failure;
  }

  if (!scan_announced_) {
    scan_announced_ = true;
    reportScanStart("Looking for you...");
  }

  ImageRGB loginFace = camera_session_->capture();
  if (loginFace.empty()) {
    spdlog::error("FaceAuth: Could not read frame");
    noteFailReason(FaceFailReason::CameraUnavailable);
    camera_session_.reset();
    return AuthResult::Retry;
  }
  frames_captured_++;

  std::vector<Detection> detectedImages = detector_->inference(loginFace);
  if (detectedImages.empty()) {
    // Detection always runs first, so the darkness check can only change the
    // failure message, never reject a frame that has a usable face.
    const LumaStats luma = measureLuma(loginFace);
    if (looksCovered(luma)) {
      covered_frames_++;
    }
    noteFailReason(FaceFailReason::NoFace);
    spdlog::error("FaceAuth: No face detected | luma mean={:.1f} stddev={:.1f}", luma.mean,
                  luma.stddev);
    return AuthResult::Retry;
  }

  face_detected_ = true;
  ImageRGB face = detectedImages[0].image;

  // Don't open the IR camera or match faces for a run that is over.
  if (cancel_signal && cancel_signal->load()) {
    return AuthResult::Failure;
  }

  auto* ir_session = irPresenceSession();
  if (sequential_ir_ && !ir_session) {
    noteFailReason(FaceFailReason::CameraUnavailable);
    return AuthResult::Failure;
  }
  const bool require_monochrome = irIsMainCamera() || sequential_ir_;
  const bool anti_spoof_passed = checkAntiSpoof(
      face_config_, username, loginFace, detectedImages[0].box, config, data_, antispoof_model_,
      detector_.get(), ir_session, cancel_signal, require_monochrome, camera_profile_);
  if (sequential_ir_) {
    // The next recognition attempt may need to reopen RGB on the same device.
    ir_camera_session_.reset();
  }
  if (!anti_spoof_passed) {
    spdlog::warn("FaceAuth: Anti-spoofing failed — returning Failure (no retry allowed)");
    // A check cut short by the deadline is a timeout, not a verdict on the face.
    if (!(cancel_signal && cancel_signal->load())) {
      noteFailReason(FaceFailReason::SpoofRejected);
    }
    // Always tear down the IR session so a later call can't reuse a partially warmed
    // camera to bypass the check.
    ir_camera_session_.reset();
    if (irIsMainCamera()) {
      camera_session_.reset();
    }
    return AuthResult::Failure;
  }

  if (matchAgainstEnrolled(username, face, enrolledFaces)) {
    matched_ = true;
    return AuthResult::Success;
  }
  noteFailReason(FaceFailReason::NotRecognized);

  if (config.debug) {
    saveFailedFace(username, face, "not_similar");
  }

  return AuthResult::Retry;
}

// Unreadable enrolled images are skipped, never matched.
bool FaceAuth::matchAgainstEnrolled(const std::string& username, const ImageRGB& face,
                                    const std::vector<std::string>& enrolled_names) {
  spdlog::debug("FaceAuth: Recognition | threshold={:.3f} enrolled_count={}",
                face_config_.recognition.threshold, enrolled_names.size());
  for (const auto& facePath : enrolled_names) {
    const auto faceBytes = data_.store->readFace(facePath);
    ImageRGB preparedFace = faceBytes ? decodeImage(*faceBytes) : ImageRGB{};
    if (preparedFace.empty()) {
      spdlog::warn("FaceAuth: Recognition | could not load enrolled image: {}", facePath);
      continue;
    }

    MatchResult match = recognizer_->match(preparedFace, face);
    spdlog::debug("FaceAuth: Recognition | face='{}' score={:.4f} threshold={:.3f} similar={}",
                  facePath, match.similarity, face_config_.recognition.threshold, match.similar);
    if (match.similar) {
      spdlog::debug("FaceAuth: Recognition PASSED | matched face='{}' score={:.4f}", facePath,
                    match.similarity);
      return true;
    }
  }
  return false;
}

}  // namespace biopass
