#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "image.h"

// Only this and stb_impl.cc include stb.

// Enrolled faces are small crops. This only stops absurd files.
inline constexpr size_t kMaxImageFileBytes = 32u << 20;

ImageRGB decodeImage(const std::string& bytes);

// In the root helper, use readUserFile() + decodeImage() for user-controlled paths.
ImageRGB readImage(const std::string& path);

// Format by extension: .jpg/.jpeg (quality 95), .bmp, .tga, otherwise PNG.
bool saveImage(const std::string& path, const ImageRGB& img);

bool encodeJpeg(const ImageRGB& img, int quality, std::vector<uint8_t>& out);
