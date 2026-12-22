#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "auth_config.h"
#include "auth_method.h"
#include "camera_capture.h"
#include "camera_profile.h"
#include "face_as.h"
#include "face_detection.h"
#include "face_recognition.h"
#include "session_engine.h"
#include "user_data.h"

namespace biopass {

// Why a face session did not end in a match. The values with more to tell the
// user win: SpoofRejected > NotRecognized > NoFace/TooDark > CameraUnavailable.
// Timeout is only used when the time budget cut the run and nothing better is known.
enum class FaceFailReason {
  None,
  CameraUnavailable,
  TooDark,
  NoFace,
  SpoofRejected,
  NotRecognized,
  Timeout
};

// Stable machine-readable code ("no_face", ...), or "" for None.
const char* faceFailReasonCode(FaceFailReason reason);

class FaceAuth : public IAuthMethod {
 public:
  using CameraOpener = std::function<std::unique_ptr<ICameraCaptureSession>(
      const std::optional<std::string>& device_path, CameraCaptureFormat format, int warmup_frames,
      int capture_timeout_ms)>;

  using CameraShareProbe = bool (*)(const std::optional<std::string>& main_path,
                                    const std::string& ir_path);

  FaceAuth(const FaceMethodConfig& config, const std::string& username, UserData data,
           CameraOpener open_camera = nullptr,
           CameraShareProbe share_camera = shareLibcameraCamera);
  ~FaceAuth() override = default;

  std::string name() const override { return "Face"; }
  bool isAvailable() const override;
  uint32_t getRetries() const override { return face_config_.retries; }
  uint32_t getRetryDelayMs() const override { return face_config_.retry_delay; }
  void beginAuthenticationSession() override;
  void endAuthenticationSession() override;
  void onDeadline() override { timed_out_ = true; }
  // A face was seen in this session. Kept until the next session begins, so
  // AuthManager can read it before or after the session ends.
  bool attemptedMatch() const override { return face_detected_ || attempt_threw_; }
  std::string failReason() const override { return faceFailReasonCode(last_fail_reason_); }
  // Reason of the last finished session; None after a success.
  FaceFailReason lastFailReason() const { return last_fail_reason_; }
  AuthResult authenticate(const std::string& username, const AuthConfig& config,
                          std::atomic<bool>* cancel_signal = nullptr) override;

  // Main session when the IR camera is the main camera (libcamera can't acquire one
  // camera twice). Otherwise the IR session, opened on first use. Public for tests.
  ICameraCaptureSession* irPresenceSession();

 private:
  AuthResult attempt(const std::string& username, const AuthConfig& config,
                     std::atomic<bool>* cancel_signal);
  bool irIsMainCamera() const;
  // Opened as grey when it is the IR camera.
  std::unique_ptr<ICameraCaptureSession> openMainCamera() const;
  bool ensureModelsLoaded();
  bool matchAgainstEnrolled(const std::string& username, const ImageRGB& face,
                            const std::vector<std::string>& enrolled_names);

  CameraProfile camera_profile_;
  FaceMethodConfig face_config_;
  // Models are loaded with this user's filesystem permissions.
  std::string username_;
  UserData data_;
  CameraOpener open_camera_;
  bool sequential_ir_ = false;
  // Opened by isAvailable() (hence mutable).
  mutable std::unique_ptr<ICameraCaptureSession> camera_session_;
  std::unique_ptr<ICameraCaptureSession> ir_camera_session_;
  std::unique_ptr<FaceDetection> detector_;
  std::unique_ptr<FaceRecognition> recognizer_;
  SessionEngine<FaceAntiSpoofing> antispoof_model_;

  void finishSessionFeedback();
  void noteFailReason(FaceFailReason reason);

  bool scan_announced_ = false;
  uint32_t frames_captured_ = 0;
  uint32_t covered_frames_ = 0;
  bool face_detected_ = false;
  // authenticate() caught an exception: a failed attempt, never "couldn't try".
  bool attempt_threw_ = false;
  bool matched_ = false;
  bool timed_out_ = false;
  // Best reason seen in the running session, and the one finishSessionFeedback() settled on.
  FaceFailReason session_fail_reason_ = FaceFailReason::None;
  FaceFailReason last_fail_reason_ = FaceFailReason::None;
  std::atomic<bool>* cancel_signal_ = nullptr;
};

}  // namespace biopass
