#include "ir_camera_as.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>

#include "camera_capture.h"
#include "capture_policy.h"
#include "debug_image_io.h"
#include "face_detection.h"

namespace biopass {

namespace {

bool validBox(const Box& b, int w, int h) { return w > 0 && h > 0 && b.x2 > b.x1 && b.y2 > b.y1; }

// Minimum distance from pure black (0) or clipped white (255) for a matched
// face crop to fast-pass before the settle window expires. Prevents an RGB
// camera's dark or overexposed auto-exposure ramp (where chroma is crushed
// below the monochrome threshold) from passing before exposure settles.
constexpr double kMinSettledFaceHeadroom = 25.0;

}  // namespace

IrBoxComparison compareIrBox(const Box& rgb, int rgb_w, int rgb_h, const Box& ir, int ir_w,
                             int ir_h) {
  IrBoxComparison out;
  if (!validBox(rgb, rgb_w, rgb_h) || !validBox(ir, ir_w, ir_h)) {
    return out;
  }
  const float rw = static_cast<float>(rgb_w);
  const float rh = static_cast<float>(rgb_h);
  const float iw = static_cast<float>(ir_w);
  const float ih = static_cast<float>(ir_h);

  const float rcx = (static_cast<float>(rgb.x1) + static_cast<float>(rgb.x2)) / 2.0f / rw;
  const float rcy = (static_cast<float>(rgb.y1) + static_cast<float>(rgb.y2)) / 2.0f / rh;
  const float icx = (static_cast<float>(ir.x1) + static_cast<float>(ir.x2)) / 2.0f / iw;
  const float icy = (static_cast<float>(ir.y1) + static_cast<float>(ir.y2)) / 2.0f / ih;

  const float rgb_area =
      static_cast<float>(rgb.x2 - rgb.x1) / rw * (static_cast<float>(rgb.y2 - rgb.y1) / rh);
  const float ir_area =
      static_cast<float>(ir.x2 - ir.x1) / iw * (static_cast<float>(ir.y2 - ir.y1) / ih);
  if (!(rgb_area > 0.0f) || !(ir_area > 0.0f)) {
    return out;
  }

  out.valid = true;
  out.centre_offset = std::hypot(icx - rcx, icy - rcy);
  out.area_ratio = ir_area / rgb_area;
  return out;
}

bool irBoxMatchesRgb(const Box& rgb, int rgb_w, int rgb_h, const Box& ir, int ir_w, int ir_h,
                     const CameraProfile& profile) {
  const IrBoxComparison c = compareIrBox(rgb, rgb_w, rgb_h, ir, ir_w, ir_h);
  const float tolerance = profile.ir_area_ratio_tolerance.value_or(kDefaultIrAreaRatioTolerance);
  if (!(tolerance >= kMinIrAreaRatioTolerance && tolerance <= kMaxIrAreaRatioTolerance)) {
    return false;
  }
  float expected_area = 1.0f;
  if (profile.ir_calibration) {
    const auto& calibration = *profile.ir_calibration;
    if (!validIrCalibration(calibration) ||
        calibration.rgb_size !=
            std::array<uint32_t, 2>{static_cast<uint32_t>(rgb_w), static_cast<uint32_t>(rgb_h)} ||
        calibration.ir_size !=
            std::array<uint32_t, 2>{static_cast<uint32_t>(ir_w), static_cast<uint32_t>(ir_h)}) {
      return false;
    }
    expected_area = calibration.area_ratio;
  }
  const float ratio = c.area_ratio / expected_area;
  return c.valid && c.centre_offset <= kIrMaxCentreOffset && ratio >= 1.0f / tolerance &&
         ratio <= tolerance;
}

std::optional<IrCalibration> calibrateIrBox(const Box& rgb, int rgb_w, int rgb_h, const Box& ir,
                                            int ir_w, int ir_h) {
  const auto comparison = compareIrBox(rgb, rgb_w, rgb_h, ir, ir_w, ir_h);
  if (!comparison.valid || comparison.centre_offset > kIrMaxCentreOffset) {
    return std::nullopt;
  }
  IrCalibration calibration{{static_cast<uint32_t>(rgb_w), static_cast<uint32_t>(rgb_h)},
                            {static_cast<uint32_t>(ir_w), static_cast<uint32_t>(ir_h)},
                            comparison.area_ratio};
  return validIrCalibration(calibration) ? std::optional(calibration) : std::nullopt;
}

bool checkAntispoofByIRCamera(const std::string& device_path, FaceDetection* detector,
                              const std::string& username, bool debug, const Box& rgb_box,
                              int rgb_w, int rgb_h, ICameraCaptureSession* session,
                              int warmup_delay_ms, int presence_timeout_ms,
                              const std::atomic<bool>* cancel, bool require_monochrome,
                              const CameraProfile& profile) {
  const IrDetectFn detect = [detector](const ImageRGB& frame) {
    if (detector == nullptr) {
      throw std::runtime_error("no face detector");
    }
    return detector->inference(frame);
  };
  return checkIrPresenceAndPosition(device_path, detect, username, debug, rgb_box, rgb_w, rgb_h,
                                    session, warmup_delay_ms, presence_timeout_ms, cancel,
                                    require_monochrome, profile);
}

bool checkIrPresenceAndPosition(const std::string& device_path, const IrDetectFn& detect,
                                const std::string& username, bool debug, const Box& rgb_box,
                                int rgb_w, int rgb_h, ICameraCaptureSession* session,
                                int warmup_delay_ms, int presence_timeout_ms,
                                const std::atomic<bool>* cancel, bool require_monochrome,
                                const CameraProfile& profile) {
  spdlog::debug(
      "FaceAuth: IR presence check | device='{}' warmup_delay_ms={} presence_timeout_ms={}",
      device_path, warmup_delay_ms, presence_timeout_ms);

  if (device_path.empty()) {
    spdlog::error("FaceAuth: IR presence check skipped — device path is empty");
    return false;
  }

  if (!validBox(rgb_box, rgb_w, rgb_h)) {
    spdlog::error("FaceAuth: IR presence check FAILED — no valid RGB face box to compare against");
    return false;
  }

  if (cancel != nullptr && cancel->load()) {
    spdlog::debug("FaceAuth: IR presence check cancelled before capture");
    return false;
  }

  const auto start = std::chrono::steady_clock::now();
  const int settle_ms = std::max(0, warmup_delay_ms);
  const int presence_ms = std::max(0, presence_timeout_ms);
  const auto settle_deadline = start + std::chrono::milliseconds(settle_ms);
  const auto deadline = settle_deadline + std::chrono::milliseconds(presence_ms);

  ImageRGB last_frame;
  bool last_attempt_mismatch = false;
  bool last_attempt_colour = false;
  bool saw_monochrome = false;
  int attempt = 0;
  do {
    if (cancel != nullptr && cancel->load()) {
      spdlog::debug("FaceAuth: IR presence check cancelled after {} attempt(s)", attempt);
      return false;
    }
    ++attempt;
    last_attempt_mismatch = false;
    last_attempt_colour = false;

    ImageRGB frame;
    if (session && session->isOpen()) {
      spdlog::debug("FaceAuth: IR presence check — attempt {} capturing from existing open session",
                    attempt);
      frame = session->capture();
    } else if (session) {
      // A prior capture timed out and tore the session down. Nothing is left to retry against.
      spdlog::error("FaceAuth: IR presence check — session closed, aborting retries (device='{}')",
                    device_path);
      break;
    } else {
      spdlog::debug("FaceAuth: IR presence check — attempt {} opening new session on '{}'", attempt,
                    device_path);
      frame = captureImageByIRCamera(device_path);
    }

    if (frame.empty()) {
      spdlog::debug("FaceAuth: IR presence check — attempt {} frame capture failed from '{}'",
                    attempt, device_path);
      continue;
    }

    spdlog::debug("FaceAuth: IR presence check — attempt {} frame captured ({}x{})", attempt,
                  frame.width, frame.height);
    last_frame = frame;

    // Reject colour frames when monochrome is required. During the leading
    // settle window before any monochrome frame arrives, allow retries so
    // dual-stream ISPs switching from RGB to IR can settle without a fixed sleep;
    // fail closed immediately once settled or if colour ever follows monochrome.
    if (require_monochrome && !isMonochrome(frame)) {
      if (!saw_monochrome && std::chrono::steady_clock::now() < settle_deadline) {
        spdlog::debug(
            "FaceAuth: IR presence check — attempt {} colour transition frame during settle "
            "window (chroma={:.1f}), retrying",
            attempt, meanChroma(frame));
        last_attempt_colour = true;
        continue;
      }
      spdlog::warn(
          "FaceAuth: IR presence check FAILED — '{}' delivers colour frames (chroma={:.1f}); "
          "select the camera's IR node as the IR camera",
          device_path, meanChroma(frame));
      return false;
    }

    try {
      std::vector<Detection> detections = detect(frame);

      if (detections.empty()) {
        saw_monochrome = true;
        spdlog::debug(
            "FaceAuth: IR presence check — attempt {} no face bounding box detected (device='{}')",
            attempt, device_path);
        continue;
      }

      const Detection* matched = nullptr;
      for (size_t i = 0; i < detections.size(); ++i) {
        const IrBoxComparison c =
            compareIrBox(rgb_box, rgb_w, rgb_h, detections[i].box, frame.width, frame.height);
        spdlog::debug(
            "FaceAuth: IR presence check — detection[{}] conf={:.4f} centre_offset={:.3f} "
            "(max {:.2f}) area_ratio={:.3f} expected_area_ratio={:.3f} tolerance={:.2f}",
            i, detections[i].conf, c.centre_offset, kIrMaxCentreOffset, c.area_ratio,
            profile.ir_calibration ? profile.ir_calibration->area_ratio : 1.0f,
            profile.ir_area_ratio_tolerance.value_or(kDefaultIrAreaRatioTolerance));
        if (matched == nullptr && irBoxMatchesRgb(rgb_box, rgb_w, rgb_h, detections[i].box,
                                                  frame.width, frame.height, profile)) {
          matched = &detections[i];
        }
      }

      if (matched == nullptr) {
        saw_monochrome = true;
        spdlog::debug(
            "FaceAuth: IR presence check — attempt {} {} face(s) detected but none at the RGB "
            "face position/size",
            attempt, detections.size());
        last_attempt_mismatch = true;
        continue;
      }

      // Also verify monochrome on the matched face region so a small coloured face
      // against a neutral/dark background cannot dilute whole-frame chroma below
      // the threshold. Gate retries on the same settle window before latching
      // saw_monochrome so RGB->IR transition frames against grey walls can settle.
      if (require_monochrome) {
        const ImageRGB face_crop =
            frame.crop(matched->box.x1, matched->box.y1, matched->box.x2, matched->box.y2);
        if (!isMonochrome(face_crop)) {
          if (!saw_monochrome && std::chrono::steady_clock::now() < settle_deadline) {
            spdlog::debug(
                "FaceAuth: IR presence check — attempt {} coloured face crop during settle "
                "window (chroma={:.1f}), retrying",
                attempt, meanChroma(face_crop));
            last_attempt_colour = true;
            continue;
          }
          spdlog::warn(
              "FaceAuth: IR presence check FAILED — '{}' matched face region has colour "
              "(chroma={:.1f}, luma={:.1f}); select the camera's IR node as the IR camera",
              device_path, meanChroma(face_crop), meanLuma(face_crop));
          return false;
        }
        // Do not fast-pass before settle_deadline on severely underexposed or
        // clipped-white face crops: an RGB camera's AE ramp can crush chroma
        // near 0 or 255 until exposure settles.
        const double face_luma = meanLuma(face_crop);
        const double headroom = std::min(face_luma, 255.0 - face_luma);
        if (headroom < kMinSettledFaceHeadroom &&
            std::chrono::steady_clock::now() < settle_deadline) {
          spdlog::debug(
              "FaceAuth: IR presence check — attempt {} extreme face exposure during settle "
              "window (luma={:.1f}), retrying",
              attempt, face_luma);
          continue;
        }
      }
      saw_monochrome = true;

      spdlog::debug(
          "FaceAuth: IR presence check PASSED — attempt {}, {} face(s) detected, matched "
          "conf={:.4f} "
          "(NOTE: presence and position only, not liveness)",
          attempt, detections.size(), matched->conf);
      return true;
    } catch (const std::exception& e) {
      spdlog::error("FaceAuth: IR presence check — exception during detection: {}", e.what());
      return false;
    }
  } while (std::chrono::steady_clock::now() < deadline);

  if (last_attempt_colour) {
    spdlog::warn(
        "FaceAuth: IR presence check FAILED — '{}' delivers colour frames after {} attempt(s); "
        "select the camera's IR node as the IR camera",
        device_path, attempt);
  } else if (last_attempt_mismatch) {
    spdlog::error(
        "FaceAuth: IR presence check FAILED — IR face does not match the RGB face position/size "
        "after {} attempt(s) (device='{}')",
        attempt, device_path);
  } else {
    spdlog::error(
        "FaceAuth: IR presence check FAILED — no face bounding box detected after {} attempt(s) "
        "(device='{}')",
        attempt, device_path);
  }
  if (debug && !last_frame.empty() && !last_attempt_colour) {
    saveFailedFace(username, last_frame, last_attempt_mismatch ? "ir_mismatch" : "ir_no_face");
  }
  return false;
}

}  // namespace biopass
