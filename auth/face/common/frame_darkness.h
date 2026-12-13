#pragma once

#include "image.h"

namespace biopass {

struct LumaStats {
  double mean = 0.0;
  double stddev = 0.0;
};

LumaStats measureLuma(const ImageRGB& image, int step = 4);

// Covered lens: at max gain mean luma is in the single digits and stddev a few levels.
// A dim real scene has stddev well above 10. Both limits must hold. YUYV is expanded
// from limited range, so they hold for YUYV and MJPEG.
//
// FaceAuth only counts faceless frames and only reports when every frame was
// dark, so a misclassified frame can only change the failure message.
constexpr double kCoveredMaxMeanLuma = 20.0;
constexpr double kCoveredMaxLumaStdDev = 8.0;

// Empty frames return false (capture failure, not darkness).
bool looksCovered(const LumaStats& stats);
bool looksCovered(const ImageRGB& image);

}  // namespace biopass
