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

// A colour capture already waiting when the run is cancelled can't be
// interrupted. It must still end, with teardown, before the PAM module kills
// the helper, or a result reached within the budget could be lost.
static_assert(kAuthBudget + std::chrono::milliseconds(kColorCaptureTimeoutMs) + kTeardownMargin <=
                  kHelperTimeout,
              "kAuthBudget leaves no room for an in-flight capture before kHelperTimeout");

namespace {

// Builds a face engine from a model in the store. nullptr, logged, if that
// throws.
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

// Same string, or both name the same character device (a /dev/v4l/by-id
// symlink and its /dev/videoN).
bool sameCameraDevice(const std::string& a, const std::string& b) {
  if (a == b) {
    return true;
  }
  struct stat sa{};
  struct stat sb{};
  return stat(a.c_str(), &sa) == 0 && stat(b.c_str(), &sb) == 0 && S_ISCHR(sa.st_mode) &&
         S_ISCHR(sb.st_mode) && sa.st_rdev == sb.st_rdev;
}

}  // namespace

FaceAuth::FaceAuth(const FaceMethodConfig& config, const std::string& username, UserData data,
                   CameraOpener open_camera, CameraShareProbe share_camera)
    : face_config_(withCameraProfile(config)),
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

// An IR main camera may offer only NV12/YUYV, which a colour request would not
// treat as grey; ask for grey so every capture warms up and keeps the
// brightest of several frames. The colour timeout still bounds the capture.
std::unique_ptr<ICameraCaptureSession> FaceAuth::openMainCamera() const {
  if (irIsMainCamera()) {
    return open_camera_(face_config_.camera, CameraCaptureFormat::V4L2Grey, kIrCaptureWarmupFrames,
                        kColorCaptureTimeoutMs);
  }
  return open_camera_(face_config_.camera, CameraCaptureFormat::Default, kColorCaptureWarmupFrames,
                      kColorCaptureTimeoutMs);
}

// The session opened to check is kept: beginAuthenticationSession() and the
// attempts capture from it rather than closing the camera and opening it again.
bool FaceAuth::isAvailable() const {
  if (!camera_session_ || !camera_session_->isOpen()) {
    // Free a dead session before opening the camera again.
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
  if (!camera_session_) {
    camera_session_ = openMainCamera();
  }
  // The IR session is opened lazily in authenticate(), right before the
  // anti-spoofing check: opening it here would stream IR alongside every
  // colour capture, sharing USB bandwidth even when no face is found yet.
  ensureModelsLoaded();
}

void FaceAuth::finishSessionFeedback() {
  // Every captured frame was dark and faceless: almost certainly a closed
  // privacy shutter or a covered lens, not a stranger. Skip it if another
  // method already succeeded (parallel mode) -- the login went through.
  const bool cancelled = cancel_signal_ && cancel_signal_->load();
  if (!cancelled && frames_captured_ > 0 && covered_frames_ == frames_captured_) {
    spdlog::warn("FaceAuth: All {} frames were dark, camera appears covered", frames_captured_);
    reportError("Couldn't see you. Make sure the camera isn't covered.");
  } else if (!cancelled && frames_captured_ > 0 && !face_detected_) {
    reportInfo("Make sure your face is centered, lit, and facing the camera");
  }
  scan_announced_ = false;
  face_detected_ = false;
  frames_captured_ = 0;
  covered_frames_ = 0;
  cancel_signal_ = nullptr;
}

void FaceAuth::endAuthenticationSession() {
  finishSessionFeedback();
  ir_camera_session_.reset();
  camera_session_.reset();
}

// ONNX Runtime, the image code (std::out_of_range, bad_alloc) and the
// recognizer (zero-magnitude embedding) can throw. An attempt that threw is a
// failed attempt, never a match. The camera sessions are dropped since the
// throw may have left them mid-capture.
AuthResult FaceAuth::authenticate(const std::string& username, const AuthConfig& config,
                                  std::atomic<bool>* cancel_signal) {
  try {
    return attempt(username, config, cancel_signal);
  } catch (const std::exception& e) {
    spdlog::error("FaceAuth: attempt threw, failing it: {}", e.what());
  } catch (...) {
    spdlog::error("FaceAuth: attempt threw, failing it");
  }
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
    // One more open tells a missing camera (Unavailable) from a passing
    // failure (Retry). A session it gets is kept for the next attempt. The
    // dead session is freed first.
    camera_session_.reset();
    camera_session_ = openMainCamera();
    if (!camera_session_ || !camera_session_->isOpen()) {
      camera_session_.reset();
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

  // Announce once per session, only now that scanning will really happen
  // (camera open, faces enrolled, models loaded).
  if (!scan_announced_) {
    scan_announced_ = true;
    reportScanStart("Looking for you...");
  }

  ImageRGB loginFace = camera_session_->capture();
  if (loginFace.empty()) {
    spdlog::error("FaceAuth: Could not read frame");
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
    spdlog::error("FaceAuth: No face detected | luma mean={:.1f} stddev={:.1f}", luma.mean,
                  luma.stddev);
    return AuthResult::Retry;
  }

  face_detected_ = true;
  ImageRGB face = detectedImages[0].image;

  // The capture may have run past a sibling's success or the time budget;
  // don't open the IR camera or match faces for a run that is over.
  if (cancel_signal && cancel_signal->load()) {
    return AuthResult::Failure;
  }

  auto* ir_session = irPresenceSession();
  if (sequential_ir_ && !ir_session) {
    return AuthResult::Failure;
  }
  const bool anti_spoof_passed = checkAntiSpoof(
      face_config_, username, loginFace, detectedImages[0].box, config, data_, antispoof_model_,
      detector_.get(), ir_session, cancel_signal, irIsMainCamera());
  if (sequential_ir_) {
    // The next recognition attempt may need to reopen RGB on the same device.
    ir_camera_session_.reset();
  }
  if (!anti_spoof_passed) {
    spdlog::warn("FaceAuth: Anti-spoofing failed — returning Failure (no retry allowed)");
    // Always tear down the IR session so a subsequent call cannot reuse a
    // partially-warmed camera to bypass the check; when the IR camera is the
    // main camera, that is the main session.
    ir_camera_session_.reset();
    if (irIsMainCamera()) {
      camera_session_.reset();
    }
    return AuthResult::Failure;
  }

  if (matchAgainstEnrolled(username, face, enrolledFaces)) {
    return AuthResult::Success;
  }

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
