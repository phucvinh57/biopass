#pragma once

#include <atomic>
#include <string>

namespace biopass {

class ICameraCaptureSession;
class FaceDetection;

// NOT a liveness detector: a printed photo can pass. Treat it as a blank-frame guard.
// presence_timeout_ms: retry budget, since a blinking emitter can yield all-white or
// all-dark frames. 0 = single attempt.
// require_monochrome: the IR camera is also the main camera, so a colour frame fails the
// check at once.
bool checkAntispoofByIRCamera(const std::string& ir_camera_path, FaceDetection* detector,
                              const std::string& username, bool debug,
                              ICameraCaptureSession* session = nullptr, int warmup_delay_ms = 300,
                              int presence_timeout_ms = 1500,
                              const std::atomic<bool>* cancel = nullptr,
                              bool require_monochrome = false);

}  // namespace biopass
