#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <vector>

#include "auth_config.h"
#include "face_detection.h"

namespace biopass {

class ICameraCaptureSession;

// An IR face must sit where the matched RGB face sits. Both boxes are compared in
// normalised frame coordinates (x / width, y / height). An optional calibration
// accounts for different fields of view when comparing their areas.
inline constexpr float kIrMaxCentreOffset = 0.20f;

struct IrBoxComparison {
  bool valid = false;  // false for degenerate boxes or frame sizes
  float centre_offset = 0.0f;
  float area_ratio = 0.0f;
};

IrBoxComparison compareIrBox(const Box& rgb, int rgb_w, int rgb_h, const Box& ir, int ir_w,
                             int ir_h);

// True when the IR box has the expected position and relative size. Degenerate
// boxes or zero frame sizes never match.
bool irBoxMatchesRgb(const Box& rgb, int rgb_w, int rgb_h, const Box& ir, int ir_w, int ir_h,
                     const CameraProfile& profile = {});

std::optional<IrCalibration> calibrateIrBox(const Box& rgb, int rgb_w, int rgb_h, const Box& ir,
                                            int ir_w, int ir_h);

enum class IrCalibrationStatus {
  Ok,
  UnusableImage,
  NeedSingleFace,
  GeometryMismatch,
  DetectionFailed,
};

struct IrCalibrationAttempt {
  IrCalibrationStatus status = IrCalibrationStatus::UnusableImage;
  std::optional<IrCalibration> calibration;
};

using IrDetectFn = std::function<std::vector<Detection>(const ImageRGB&)>;

// Captures from an open IR session without a fixed warmup sleep, retrying up
// to `presence_timeout_ms` for strobing or auto-exposure-ramping IR emitters,
// and computes the RGB/IR face-area calibration. When `require_monochrome` is
// true, initial colour transition frames are retried only during the leading
// `settle_timeout_ms` window (clamped to `presence_timeout_ms`); colour frames
// after that window or after any monochrome frame fail closed immediately.
IrCalibrationAttempt calibrateIrFromSession(ICameraCaptureSession& session,
                                            const IrDetectFn& detect, const Box& rgb_box, int rgb_w,
                                            int rgb_h, bool require_monochrome,
                                            int settle_timeout_ms = 300,
                                            int presence_timeout_ms = 1500);

// NOT a liveness detector: a printed photo held at the right spot can pass. It checks
// that a face is present in the IR frame at the expected position and size relative to the RGB
// face, which rejects a blank frame or a face that only exists in the RGB stream.
// rgb_box / rgb_w / rgb_h: the matched RGB face and the RGB frame size. Required: with a
// degenerate box the check always fails.
// presence_timeout_ms: retry budget, since a blinking emitter can yield all-white or
// all-dark frames, and a frame can show no face or one in another place. 0 = single attempt.
// require_monochrome: reject colour frames at once (prevents an RGB stream from
// passing when the IR node is shared with or identical to the main camera).
bool checkAntispoofByIRCamera(const std::string& ir_camera_path, FaceDetection* detector,
                              const std::string& username, bool debug, const Box& rgb_box,
                              int rgb_w, int rgb_h, ICameraCaptureSession* session = nullptr,
                              int warmup_delay_ms = 300, int presence_timeout_ms = 1500,
                              const std::atomic<bool>* cancel = nullptr,
                              bool require_monochrome = false, const CameraProfile& profile = {});

// Same check with the face detector injected, so tests can fake it.
bool checkIrPresenceAndPosition(const std::string& ir_camera_path, const IrDetectFn& detect,
                                const std::string& username, bool debug, const Box& rgb_box,
                                int rgb_w, int rgb_h, ICameraCaptureSession* session,
                                int warmup_delay_ms, int presence_timeout_ms,
                                const std::atomic<bool>* cancel, bool require_monochrome,
                                const CameraProfile& profile = {});

}  // namespace biopass
