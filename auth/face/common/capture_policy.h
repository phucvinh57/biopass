#pragma once

#include <libcamera/geometry.h>
#include <libcamera/pixel_format.h>

#include <optional>
#include <vector>

#include "camera_capture.h"

namespace biopass {

std::vector<libcamera::PixelFormat> pixelFormatPreference(CameraCaptureFormat format);

// Largest size within the format's cap, unless that is narrower than kMinCaptureWidth
// and a larger one exists. Then the smallest above the cap.
std::optional<libcamera::Size> pickCaptureSize(const std::vector<libcamera::Size>& sizes,
                                               const libcamera::PixelFormat& pixel_format);

// Brightest well-exposed frame first, then over-exposed ones from the least washed-out.
double irFrameScore(double mean);

// Stepwise/continuous (V4L2): the cap clamped into the range on its step grid,
// keeping width >= kMinCaptureWidth when the range allows.
std::optional<libcamera::Size> pickCaptureSizeInRange(const libcamera::SizeRange& range,
                                                      const libcamera::PixelFormat& pixel_format);

double meanLuma(const ImageRGB& image);
double meanChroma(const ImageRGB& image);

// A misconfiguration guard, not a liveness check: an RGB camera filming a greyscale
// scene can pass it.
bool isMonochrome(const ImageRGB& image);

}  // namespace biopass
