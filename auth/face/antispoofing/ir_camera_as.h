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

// NOT a liveness detector: a printed photo held at the right spot can pass. It checks
// that a face is present in the IR frame at the expected position and size relative to the RGB
// face, which rejects a blank frame or a face that only exists in the RGB stream.
// rgb_box / rgb_w / rgb_h: the matched RGB face and the RGB frame size. Required: with a
// degenerate box the check always fails.
// warmup_delay_ms: non-blocking settle budget added to the retry deadline (no fixed
// sleep): well-exposed monochrome IR frames pass immediately on attempt 1, while
// slower emitters, RGB->IR ISP transitions, or extreme-exposure AE-ramp frames
// (luma < 25 or > 230) retry during the leading settle window.
// presence_timeout_ms: retry budget, since a blinking emitter can yield all-white or
// all-dark frames, and a frame can show no face or one in another place. 0 = single
// attempt when warmup_delay_ms is also 0.
// require_monochrome: reject colour frames (and matched face crops with colour) once
// settled or after any monochrome frame has been seen.
bool checkAntispoofByIRCamera(const std::string& ir_camera_path, FaceDetection* detector,
                              const std::string& username, bool debug, const Box& rgb_box,
                              int rgb_w, int rgb_h, ICameraCaptureSession* session = nullptr,
                              int warmup_delay_ms = 300, int presence_timeout_ms = 1500,
                              const std::atomic<bool>* cancel = nullptr,
                              bool require_monochrome = false, const CameraProfile& profile = {});

// Same check with the face detector injected, so tests can fake it.
using IrDetectFn = std::function<std::vector<Detection>(const ImageRGB&)>;
bool checkIrPresenceAndPosition(const std::string& ir_camera_path, const IrDetectFn& detect,
                                const std::string& username, bool debug, const Box& rgb_box,
                                int rgb_w, int rgb_h, ICameraCaptureSession* session,
                                int warmup_delay_ms, int presence_timeout_ms,
                                const std::atomic<bool>* cancel, bool require_monochrome,
                                const CameraProfile& profile = {});

}  // namespace biopass
