#include <algorithm>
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

  // Zero-sleep warmup: well-exposed monochrome IR passes immediately without sleeping.
  class LitIrFrameSession : public biopass::ICameraCaptureSession {
   public:
    int captures = 0;
    uint8_t r = 120;
    uint8_t g = 120;
    uint8_t b = 120;
    bool isOpen() const override { return true; }
    ImageRGB capture() override {
      ++captures;
      ImageRGB frame(640, 360);
      for (size_t i = 0; i < frame.data.size(); i += 3) {
        frame.data[i] = r;
        frame.data[i + 1] = g;
        frame.data[i + 2] = b;
      }
      return frame;
    }
  };
  LitIrFrameSession fast_ir;
  const auto fast_t0 = std::chrono::steady_clock::now();
  const bool fast_ok =
      biopass::checkIrPresenceAndPosition("/dev/fake-ir", detect, "nobody", false, kRgbBox, kRgbW,
                                          kRgbH, &fast_ir, 500, 500, nullptr, true);
  const auto fast_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - fast_t0)
                           .count();
  expect(fast_ok && fast_ir.captures == 1 && fast_ms < 200,
         "warmup_delay_ms=500: well-exposed IR passes on frame 1 without sleeping (" +
             std::to_string(fast_ms) + " ms)");

  // Initial colour transition within warmup_delay_ms retries and succeeds once monochrome arrives.
  class TransitionSession : public biopass::ICameraCaptureSession {
   public:
    int captures = 0;
    bool isOpen() const override { return true; }
    ImageRGB capture() override {
      ++captures;
      ImageRGB frame(640, 360);
      const bool colour = captures <= 2;
      for (size_t i = 0; i < frame.data.size(); i += 3) {
        frame.data[i] = colour ? 200 : 120;
        frame.data[i + 1] = colour ? 150 : 120;
        frame.data[i + 2] = colour ? 120 : 120;
      }
      return frame;
    }
  };
  TransitionSession transition;
  const bool trans_ok =
      biopass::checkIrPresenceAndPosition("/dev/fake-ir", detect, "nobody", false, kRgbBox, kRgbW,
                                          kRgbH, &transition, 300, 500, nullptr, true);
  expect(trans_ok && transition.captures == 3,
         "colour->monochrome transition within warmup window succeeds");

  // Colour arriving after a monochrome frame fails closed immediately even within warmup_delay_ms.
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
  const bool mtc_ok =
      biopass::checkIrPresenceAndPosition("/dev/fake-ir", no_faces, "nobody", false, kRgbBox, kRgbW,
                                          kRgbH, &mono_then_colour, 300, 500, nullptr, true);
  expect(!mtc_ok && mono_then_colour.captures == 2,
         "colour after monochrome fails closed immediately");

  // Steady colour stream fails closed once warmup_delay_ms elapses (without waiting presence_ms).
  ColourSession steady_colour;
  const auto col_t0 = std::chrono::steady_clock::now();
  const bool col_ok =
      biopass::checkIrPresenceAndPosition("/dev/fake-rgb", detect, "nobody", false, kRgbBox, kRgbW,
                                          kRgbH, &steady_colour, 40, 5000, nullptr, true);
  const auto col_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now() - col_t0)
                          .count();
  expect(!col_ok && col_ms >= 40 && col_ms < 500,
         "steady colour fails closed after settle window (" + std::to_string(col_ms) + " ms)");

  // presence_timeout_ms == 0 with warmup_delay_ms > 0 still fails closed on steady colour.
  ColourSession zero_pres_colour;
  const bool zp_ok =
      biopass::checkIrPresenceAndPosition("/dev/fake-rgb", detect, "nobody", false, kRgbBox, kRgbW,
                                          kRgbH, &zero_pres_colour, 30, 0, nullptr, true);
  expect(!zp_ok && zero_pres_colour.captures >= 1,
         "steady colour with presence_timeout_ms=0 fails closed");

  // Cancel flipping true mid-settle-window while colour frames arrive aborts promptly.
  std::atomic<bool> mid_cancel{false};
  class CancelOnSecondColourSession : public biopass::ICameraCaptureSession {
   public:
    std::atomic<bool>* cancel;
    int captures = 0;
    explicit CancelOnSecondColourSession(std::atomic<bool>* c) : cancel(c) {}
    bool isOpen() const override { return true; }
    ImageRGB capture() override {
      if (++captures >= 2) {
        cancel->store(true);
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
  CancelOnSecondColourSession cancel_mid(&mid_cancel);
  const bool mid_ok =
      biopass::checkIrPresenceAndPosition("/dev/fake-rgb", detect, "nobody", false, kRgbBox, kRgbW,
                                          kRgbH, &cancel_mid, 5000, 5000, &mid_cancel, true);
  expect(!mid_ok && cancel_mid.captures == 2,
         "cancel flipping mid-settle-window aborts immediately");

  // Small coloured face against a neutral grey wall (diluting whole-frame chroma
  // below 6.0): fails closed immediately when warmup=0, and retries during warmup
  // if transitioning to monochrome IR.
  class GreyWallColouredFaceSession : public biopass::ICameraCaptureSession {
   public:
    int captures = 0;
    int colour_frames = 999;
    bool isOpen() const override { return true; }
    ImageRGB capture() override {
      ++captures;
      ImageRGB frame(640, 360);
      std::fill(frame.data.begin(), frame.data.end(), 128);
      if (captures <= colour_frames) {
        for (int y = 100; y < 220; ++y) {
          for (int x = 250; x < 350; ++x) {
            frame.at(y, x, 0) = 200;
            frame.at(y, x, 1) = 150;
            frame.at(y, x, 2) = 120;
          }
        }
      }
      return frame;
    }
  };
  GreyWallColouredFaceSession grey_wall;
  const bool grey_wall_ok =
      biopass::checkIrPresenceAndPosition("/dev/fake-rgb", detect, "nobody", false, kRgbBox, kRgbW,
                                          kRgbH, &grey_wall, 0, 500, nullptr, true);
  expect(!grey_wall_ok && grey_wall.captures == 1,
         "small coloured face on grey background: face-crop monochrome check fails immediately");

  GreyWallColouredFaceSession grey_wall_transition;
  grey_wall_transition.colour_frames = 1;
  const bool grey_trans_ok =
      biopass::checkIrPresenceAndPosition("/dev/fake-ir", detect, "nobody", false, kRgbBox, kRgbW,
                                          kRgbH, &grey_wall_transition, 300, 500, nullptr, true);
  expect(grey_trans_ok && grey_wall_transition.captures == 2,
         "grey-wall coloured transition frame retries during settle window and passes once IR");

  // Extreme-exposure RGB AE-ramp frames (dark or clipped-white, chroma <= 6) must NOT
  // fast-pass before settle_deadline, letting exposure settle and reveal colour.
  class AeRampToColourSession : public biopass::ICameraCaptureSession {
   public:
    int captures = 0;
    uint8_t r0, g0, b0;
    AeRampToColourSession(uint8_t r, uint8_t g, uint8_t b) : r0(r), g0(g), b0(b) {}
    bool isOpen() const override { return true; }
    ImageRGB capture() override {
      ++captures;
      ImageRGB frame(640, 360);
      const bool settled = captures >= 2;
      for (size_t i = 0; i < frame.data.size(); i += 3) {
        frame.data[i] = settled ? 200 : r0;
        frame.data[i + 1] = settled ? 150 : g0;
        frame.data[i + 2] = settled ? 120 : b0;
      }
      return frame;
    }
  };
  AeRampToColourSession dark_ae(15, 13, 11);
  const bool dark_ae_ok =
      biopass::checkIrPresenceAndPosition("/dev/fake-rgb", detect, "nobody", false, kRgbBox, kRgbW,
                                          kRgbH, &dark_ae, 40, 500, nullptr, true);
  expect(!dark_ae_ok && dark_ae.captures >= 2,
         "dark RGB AE-ramp does not fast-pass during settle window and fails closed");

  AeRampToColourSession white_ae(255, 255, 250);
  const bool white_ae_ok =
      biopass::checkIrPresenceAndPosition("/dev/fake-rgb", detect, "nobody", false, kRgbBox, kRgbW,
                                          kRgbH, &white_ae, 40, 500, nullptr, true);
  expect(!white_ae_ok && white_ae.captures >= 2,
         "clipped-white RGB AE-ramp does not fast-pass during settle window and fails closed");

  // Legitimate dim NV12/YUYV IR frame with +-1 LSB V-channel chroma noise (chroma = 4)
  // still passes once the settle window elapses (no false rejection).
  LitIrFrameSession dim_yuv_ir;
  dim_yuv_ir.r = 16;
  dim_yuv_ir.g = 13;
  dim_yuv_ir.b = 14;
  const bool dim_ir_ok =
      biopass::checkIrPresenceAndPosition("/dev/fake-ir", detect, "nobody", false, kRgbBox, kRgbW,
                                          kRgbH, &dim_yuv_ir, 30, 500, nullptr, true);
  expect(dim_ir_ok, "dim YUV-decoded IR frame with +-1 LSB chroma noise still passes");

  // Out-of-bounds face box yields empty face_crop and fails closed when monochrome is required.
  LitIrFrameSession oob_session;
  const biopass::IrDetectFn oob_detect = [](const ImageRGB& frame) {
    return std::vector<biopass::Detection>{
        biopass::Detection(0.9f, biopass::Box(700, 400, 800, 500), frame)};
  };
  const biopass::Box oob_rgb(1400, 800, 1600, 1000);
  const bool oob_ok =
      biopass::checkIrPresenceAndPosition("/dev/fake-ir", oob_detect, "nobody", false, oob_rgb,
                                          kRgbW, kRgbH, &oob_session, 0, 0, nullptr, true);
  expect(!oob_ok, "out-of-bounds face box produces empty crop and fails closed");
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
  testCaptureLoop();

  if (g_failures != 0) {
    std::printf("%d FAILED\n", g_failures);
    return 1;
  }
  std::printf("ALL PASS\n");
  return 0;
}
