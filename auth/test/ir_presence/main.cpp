#include <atomic>
#include <chrono>
#include <cstdio>
#include <limits>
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

  // An IR camera that sends colour fails at once by default (require_monochrome = true),
  // before the (null) detector runs and without retrying.
  ColourSession colour;
  const auto start = std::chrono::steady_clock::now();
  passed = biopass::checkAntispoofByIRCamera("/dev/fake-rgb", nullptr, "nobody", false, kRgbBox,
                                             kRgbW, kRgbH, &colour, 0, 10000, &live);
  took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
                                                               start)
             .count();
  expect(!passed, "colour frames from IR camera: presence check fails by default");
  expect(colour.captures == 1 && took < 500,
         "colour frames: fails on the first frame, no retries (" + std::to_string(took) + " ms)");

  testBoxMatching();
  testCalibration();
  testCaptureLoop();

  if (g_failures != 0) {
    std::printf("%d FAILED\n", g_failures);
    return 1;
  }
  std::printf("ALL PASS\n");
  return 0;
}
