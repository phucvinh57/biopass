#include <atomic>
#include <chrono>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "camera_capture.h"
#include "ir_camera_as.h"

namespace {

int g_failures = 0;

void expect(bool cond, const std::string& what) {
  std::printf("[%s] %s\n", cond ? "PASS" : "FAIL", what.c_str());
  if (!cond) {
    g_failures++;
  }
}

// Open, but every capture comes back empty (a blinking emitter at its worst).
class DarkSession : public biopass::ICameraCaptureSession {
 public:
  bool isOpen() const override { return true; }
  ImageRGB capture() override { return {}; }
};

// Open, and every capture is a colour frame (an RGB webcam).
class ColourSession : public biopass::ICameraCaptureSession {
 public:
  int captures = 0;
  bool isOpen() const override { return true; }
  ImageRGB capture() override {
    ++captures;
    ImageRGB frame(8, 8);
    for (size_t i = 0; i < frame.data.size(); i += 3) {
      frame.data[i] = 200;
      frame.data[i + 1] = 150;
      frame.data[i + 2] = 120;
    }
    return frame;
  }
};

// Open, and every capture is a 640x360 monochrome frame (the detector is faked).
class IrFrameSession : public biopass::ICameraCaptureSession {
 public:
  int captures = 0;
  bool isOpen() const override { return true; }
  ImageRGB capture() override {
    ++captures;
    return ImageRGB(640, 360);
  }
};

const biopass::Box kRgbBox(500, 200, 700, 440);  // in a 1280x720 RGB frame
constexpr int kRgbW = 1280;
constexpr int kRgbH = 720;

// Runs the IR check against a faked detector that always returns `ir_box` (in the 640x360 IR
// frame) and returns whether it passed.
bool runWithIrFace(const biopass::Box& ir_box, int presence_ms, IrFrameSession* session) {
  const biopass::IrDetectFn detect = [ir_box](const ImageRGB& frame) {
    return std::vector<biopass::Detection>{biopass::Detection(0.9f, ir_box, frame)};
  };
  return biopass::checkIrPresenceAndPosition("/dev/fake-ir", detect, "nobody", false, kRgbBox,
                                             kRgbW, kRgbH, session, 0, presence_ms, nullptr, false);
}

void testBoxMatching() {
  using biopass::Box;
  using biopass::irBoxMatchesRgb;

  const Box a(400, 150, 600, 350);
  expect(irBoxMatchesRgb(a, 1280, 720, a, 1280, 720), "same box, same resolution: matches");
  // Same face at half the resolution: x/y and size halve.
  expect(irBoxMatchesRgb(Box(500, 200, 700, 440), 1280, 720, Box(250, 100, 350, 220), 640, 360),
         "same box, 1280x720 RGB vs 640x360 IR: matches");
  expect(irBoxMatchesRgb(Box(100, 100, 300, 300), 640, 480, Box(100, 100, 300, 300), 1280, 960) ==
             false,
         "same pixels, different resolution: does not match (normalised)");

  // Centre offset: 0.25 of the frame width to the right is beyond 0.20, 0.15 is within.
  expect(!irBoxMatchesRgb(a, 1000, 1000, Box(650, 150, 850, 350), 1000, 1000),
         "centre offset 0.25: fails");
  expect(irBoxMatchesRgb(a, 1000, 1000, Box(550, 150, 750, 350), 1000, 1000),
         "centre offset 0.15: matches");
  // Diagonal: 0.15 in x and y is 0.212 Euclidean, beyond 0.20.
  expect(!irBoxMatchesRgb(a, 1000, 1000, Box(550, 300, 750, 500), 1000, 1000),
         "diagonal offset 0.212 (Euclidean): fails");

  // Size: 3x the side is 9x the area; 1.5x the side is 2.25x the area.
  expect(!irBoxMatchesRgb(Box(400, 400, 500, 500), 1000, 1000, Box(350, 350, 650, 650), 1000, 1000),
         "3x size: fails");
  expect(!irBoxMatchesRgb(Box(400, 400, 600, 600), 1000, 1000, Box(450, 450, 550, 550), 1000, 1000),
         "area ratio 0.25: fails");
  expect(irBoxMatchesRgb(Box(400, 400, 500, 500), 1000, 1000, Box(390, 390, 510, 510), 1000, 1000),
         "area ratio 1.44: matches");

  // Degenerate input never matches.
  expect(!irBoxMatchesRgb(Box(), 1280, 720, a, 1280, 720), "empty RGB box: fails");
  expect(!irBoxMatchesRgb(a, 1280, 720, Box(), 640, 360), "empty IR box: fails");
  expect(!irBoxMatchesRgb(Box(300, 300, 100, 100), 1280, 720, a, 1280, 720),
         "inverted RGB box: fails");
  expect(!irBoxMatchesRgb(a, 0, 720, a, 1280, 720), "zero RGB width: fails");
  expect(!irBoxMatchesRgb(a, 1280, 720, a, 640, 0), "zero IR height: fails");
}

void testCalibration() {
  using biopass::Box;
  const Box rgb(480, 240, 800, 480);
  const Box ir(90, 85, 250, 255);
  const auto calibration = biopass::calibrateIrBox(rgb, 1280, 720, ir, 340, 340);
  expect(calibration && calibration->area_ratio > 2.7f && calibration->area_ratio < 2.9f,
         "one BRIO-sized RGB/IR pair provides a calibration");
  expect(!biopass::irBoxMatchesRgb(rgb, 1280, 720, ir, 340, 340),
         "BRIO-sized pair fails without calibration");
  biopass::CameraProfile profile;
  profile.ir_calibration = calibration;
  expect(biopass::irBoxMatchesRgb(rgb, 1280, 720, ir, 340, 340, profile),
         "BRIO-sized pair passes with calibration");
  expect(!biopass::irBoxMatchesRgb(rgb, 1280, 720, ir, 640, 480, profile),
         "a changed IR mode invalidates calibration");
  expect(!biopass::irBoxMatchesRgb(rgb, 1920, 1080, ir, 340, 340, profile),
         "a changed RGB mode invalidates calibration");
  expect(!biopass::irBoxMatchesRgb(rgb, 1280, 720, Box(130, 125, 210, 215), 340, 340, profile),
         "calibration does not accept a four-times-smaller face");
  expect(!biopass::irBoxMatchesRgb(rgb, 1280, 720, Box(0, 0, 160, 170), 340, 340, profile),
         "calibration does not waive the position check");
  expect(!biopass::calibrateIrBox(rgb, 1280, 720, Box(), 340, 340),
         "an empty IR box cannot calibrate");
  expect(!biopass::calibrateIrBox(rgb, 1280, 720, Box(0, 0, 160, 170), 340, 340),
         "a displaced face cannot calibrate");
  for (const float invalid : {0.0f, 4.0f, std::numeric_limits<float>::quiet_NaN(),
                              std::numeric_limits<float>::infinity()}) {
    profile.ir_area_ratio_tolerance = invalid;
    expect(!biopass::irBoxMatchesRgb(rgb, 1280, 720, ir, 340, 340, profile),
           "invalid tolerance fails closed");
  }
  profile.ir_area_ratio_tolerance = 1.1f;
  expect(biopass::irBoxMatchesRgb(rgb, 1280, 720, ir, 340, 340, profile),
         "a configured tolerance applies around the calibrated ratio");
  profile.ir_calibration->area_ratio = std::numeric_limits<float>::quiet_NaN();
  expect(!biopass::irBoxMatchesRgb(rgb, 1280, 720, ir, 340, 340, profile),
         "invalid calibration fails closed");
}

void testCaptureLoop() {
  IrFrameSession aligned;
  expect(runWithIrFace(biopass::Box(250, 100, 350, 220), 200, &aligned),
         "IR face aligned with the RGB face: presence check passes");
  expect(aligned.captures == 1, "aligned: passes on the first frame");

  IrFrameSession elsewhere;
  const auto start = std::chrono::steady_clock::now();
  const bool passed = runWithIrFace(biopass::Box(20, 20, 120, 140), 200, &elsewhere);
  const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - start)
                        .count();
  expect(!passed, "IR face elsewhere in the frame: presence check fails");
  expect(elsewhere.captures > 1 && took >= 200 && took < 1000,
         "mismatch: retries until the timeout (" + std::to_string(took) + " ms)");

  IrFrameSession single;
  expect(!runWithIrFace(biopass::Box(20, 20, 120, 140), 0, &single) && single.captures == 1,
         "mismatch, timeout 0: single attempt, fails");

  // A degenerate RGB box fails before any capture.
  IrFrameSession degenerate;
  const biopass::IrDetectFn detect = [](const ImageRGB& frame) {
    return std::vector<biopass::Detection>{
        biopass::Detection(0.9f, biopass::Box(250, 100, 350, 220), frame)};
  };
  expect(
      !biopass::checkIrPresenceAndPosition("/dev/fake-ir", detect, "nobody", false, biopass::Box(),
                                           kRgbW, kRgbH, &degenerate, 0, 200, nullptr, false) &&
          degenerate.captures == 0,
      "degenerate RGB box: fails without capturing");
}

void testCalibrationSession() {
  using biopass::Box;
  using biopass::calibrateIrFromSession;
  using biopass::IrCalibrationStatus;

  // Starts immediately without a fixed warmup sleep and retries until a face appears.
  IrFrameSession ramp;
  int detect_calls = 0;
  const biopass::IrDetectFn delayed_face = [&](const ImageRGB& frame) {
    ++detect_calls;
    if (detect_calls < 3) {
      return std::vector<biopass::Detection>{};
    }
    return std::vector<biopass::Detection>{
        biopass::Detection(0.9f, Box(250, 100, 350, 220), frame)};
  };
  const auto t0 = std::chrono::steady_clock::now();
  const auto ok = calibrateIrFromSession(ramp, delayed_face, kRgbBox, kRgbW, kRgbH, true, 300, 500);
  const auto elapsed =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
          .count();
  expect(ok.status == IrCalibrationStatus::Ok && ok.calibration.has_value(),
         "calibration session: retries dark/no-face frames until a face appears");
  expect(ramp.captures == 3 && elapsed < 200,
         "calibration session: no fixed warmup sleep, stops once calibrated (" +
             std::to_string(elapsed) + " ms)");

  // Initial ISP transition colour frames within the settle window retry until monochrome arrives.
  class TransitionSession : public biopass::ICameraCaptureSession {
   public:
    int captures = 0;
    bool isOpen() const override { return true; }
    ImageRGB capture() override {
      ++captures;
      if (captures <= 2) {
        ImageRGB col(640, 360);
        for (size_t i = 0; i < col.data.size(); i += 3) {
          col.data[i] = 200;
          col.data[i + 1] = 150;
          col.data[i + 2] = 120;
        }
        return col;
      }
      return ImageRGB(640, 360);
    }
  };
  TransitionSession transition;
  const biopass::IrDetectFn one_face = [](const ImageRGB& frame) {
    return std::vector<biopass::Detection>{
        biopass::Detection(0.9f, Box(250, 100, 350, 220), frame)};
  };
  const auto trans_t0 = std::chrono::steady_clock::now();
  const auto trans =
      calibrateIrFromSession(transition, one_face, kRgbBox, kRgbW, kRgbH, true, 300, 500);
  const auto trans_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - trans_t0)
                            .count();
  expect(trans.status == IrCalibrationStatus::Ok && transition.captures == 3 && trans_ms < 200,
         "calibration session: retries initial colour transition within settle window without "
         "fixed sleep");

  // Colour arriving after a monochrome frame fails closed immediately even within settle window.
  class MonoThenColourSession : public biopass::ICameraCaptureSession {
   public:
    int captures = 0;
    bool isOpen() const override { return true; }
    ImageRGB capture() override {
      ++captures;
      if (captures == 1) {
        return ImageRGB(640, 360);
      }
      ImageRGB col(640, 360);
      for (size_t i = 0; i < col.data.size(); i += 3) {
        col.data[i] = 200;
        col.data[i + 1] = 150;
        col.data[i + 2] = 120;
      }
      return col;
    }
  };
  MonoThenColourSession mono_then_colour;
  const biopass::IrDetectFn no_faces = [](const ImageRGB&) {
    return std::vector<biopass::Detection>{};
  };
  const auto mtc =
      calibrateIrFromSession(mono_then_colour, no_faces, kRgbBox, kRgbW, kRgbH, true, 300, 500);
  expect(mtc.status == IrCalibrationStatus::UnusableImage && mono_then_colour.captures == 2,
         "calibration session: colour after monochrome fails closed immediately");

  // Steady colour stream fails closed immediately when settle_timeout_ms == 0,
  // and fails closed once settle_timeout_ms elapses when non-zero.
  ColourSession colour_zero;
  const auto col0 =
      calibrateIrFromSession(colour_zero, one_face, kRgbBox, kRgbW, kRgbH, true, 0, 500);
  expect(col0.status == IrCalibrationStatus::UnusableImage && !col0.calibration &&
             colour_zero.captures == 1,
         "calibration session: colour frame fails immediately when settle_timeout_ms == 0");

  ColourSession colour_settle;
  const auto col_t0 = std::chrono::steady_clock::now();
  const auto col_s =
      calibrateIrFromSession(colour_settle, one_face, kRgbBox, kRgbW, kRgbH, true, 40, 500);
  const auto col_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now() - col_t0)
                          .count();
  expect(col_s.status == IrCalibrationStatus::UnusableImage && col_ms >= 40 && col_ms < 300,
         "calibration session: steady colour fails closed after settle window (" +
             std::to_string(col_ms) + " ms)");

  // Multiple faces fail immediately with NeedSingleFace.
  IrFrameSession multi;
  const biopass::IrDetectFn two_faces = [](const ImageRGB& frame) {
    return std::vector<biopass::Detection>{biopass::Detection(0.9f, Box(250, 100, 350, 220), frame),
                                           biopass::Detection(0.8f, Box(10, 10, 110, 130), frame)};
  };
  const auto mult = calibrateIrFromSession(multi, two_faces, kRgbBox, kRgbW, kRgbH, true, 300, 500);
  expect(mult.status == IrCalibrationStatus::NeedSingleFace && multi.captures == 1,
         "calibration session: multiple faces fail immediately");

  // Detector exception reports DetectionFailed immediately.
  IrFrameSession throwing;
  const biopass::IrDetectFn throw_detect = [](const ImageRGB&) -> std::vector<biopass::Detection> {
    throw std::runtime_error("onnx error");
  };
  const auto err =
      calibrateIrFromSession(throwing, throw_detect, kRgbBox, kRgbW, kRgbH, true, 300, 500);
  expect(err.status == IrCalibrationStatus::DetectionFailed && throwing.captures == 1,
         "calibration session: detector exception returns DetectionFailed");

  // Closed session and degenerate RGB box fail without capturing.
  class ClosedSession : public biopass::ICameraCaptureSession {
   public:
    int captures = 0;
    bool isOpen() const override { return false; }
    ImageRGB capture() override {
      ++captures;
      return {};
    }
  };
  ClosedSession closed;
  const auto cls = calibrateIrFromSession(closed, one_face, kRgbBox, kRgbW, kRgbH, true, 300, 500);
  expect(cls.status == IrCalibrationStatus::UnusableImage && closed.captures == 0,
         "calibration session: closed session fails immediately without capturing");

  IrFrameSession deg;
  const auto deg_res = calibrateIrFromSession(deg, one_face, Box(), kRgbW, kRgbH, true, 300, 500);
  expect(deg_res.status == IrCalibrationStatus::GeometryMismatch && deg.captures == 0,
         "calibration session: degenerate RGB box fails without capturing");

  // presence_timeout_ms == 0 performs a single attempt.
  IrFrameSession single_try;
  const auto single_res =
      calibrateIrFromSession(single_try, no_faces, kRgbBox, kRgbW, kRgbH, true, 300, 0);
  expect(single_res.status == IrCalibrationStatus::NeedSingleFace && single_try.captures == 1,
         "calibration session: presence_timeout_ms == 0 performs a single attempt");

  // Empty frames time out with UnusableImage.
  DarkSession dark;
  const auto empty = calibrateIrFromSession(dark, one_face, kRgbBox, kRgbW, kRgbH, true, 20, 50);
  expect(empty.status == IrCalibrationStatus::UnusableImage,
         "calibration session: empty captures time out as UnusableImage");

  // Displaced face times out with GeometryMismatch.
  IrFrameSession offcentre;
  const biopass::IrDetectFn displaced = [](const ImageRGB& frame) {
    return std::vector<biopass::Detection>{biopass::Detection(0.9f, Box(20, 20, 120, 140), frame)};
  };
  const auto mis =
      calibrateIrFromSession(offcentre, displaced, kRgbBox, kRgbW, kRgbH, true, 20, 50);
  expect(mis.status == IrCalibrationStatus::GeometryMismatch && offcentre.captures >= 1,
         "calibration session: displaced face reports GeometryMismatch");
}

long long runMs(int warmup_ms, int presence_ms, const std::atomic<bool>* cancel, bool* passed) {
  DarkSession session;
  const auto start = std::chrono::steady_clock::now();
  *passed =
      biopass::checkAntispoofByIRCamera("/dev/fake-ir", nullptr, "nobody", false, kRgbBox, kRgbW,
                                        kRgbH, &session, warmup_ms, presence_ms, cancel);
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
                                                               start)
      .count();
}

}  // namespace

int main() {
  bool passed = true;

  std::atomic<bool> cancelled{true};
  long long took = runMs(5000, 10000, &cancelled, &passed);
  expect(!passed, "cancelled: presence check fails");
  expect(took < 500,
         "cancelled: skips the warmup sleep and retries (" + std::to_string(took) + " ms)");

  std::atomic<bool> live{false};
  took = runMs(50, 200, &live, &passed);
  expect(!passed, "no frames: presence check fails");
  expect(took >= 200 && took < 1000,
         "not cancelled: keeps retrying until its timeout (" + std::to_string(took) + " ms)");

  // The IR camera is the main camera but sends colour: fail at once, before
  // the (null) detector runs and without retrying.
  ColourSession colour;
  const auto start = std::chrono::steady_clock::now();
  passed = biopass::checkAntispoofByIRCamera("/dev/fake-rgb", nullptr, "nobody", false, kRgbBox,
                                             kRgbW, kRgbH, &colour, 0, 10000, &live, true);
  took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
                                                               start)
             .count();
  expect(!passed, "IR camera is the main camera, colour frames: presence check fails");
  expect(colour.captures == 1 && took < 500,
         "colour frames: fails on the first frame, no retries (" + std::to_string(took) + " ms)");

  testBoxMatching();
  testCalibration();
  testCalibrationSession();
  testCaptureLoop();

  if (g_failures != 0) {
    std::printf("%d FAILED\n", g_failures);
    return 1;
  }
  std::printf("ALL PASS\n");
  return 0;
}
