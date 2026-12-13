#pragma once

#include <cstdint>

#include "image.h"

// Every function returns an empty image for an empty source or unusable target size.

ImageRGB resizeImage(const ImageRGB& src, int tw, int th);

ImageRGB resizeImageArea(const ImageRGB& src, int tw, int th);

ImageRGB resizeImageLanczos4(const ImageRGB& src, int tw, int th);

// Detection input. Matches the YOLO letterbox that scale_boxes() undoes.
ImageRGB imageLetterbox(const ImageRGB& src, int tw, int th, uint8_t pad_val = 114);

ImageRGB imageResizePad(const ImageRGB& src, int tw, int th);

// Mirrors an out-of-range index into [0, n) without repeating the edge pixel
// (cv::BORDER_REFLECT_101).
int reflect101Index(int i, int n);

// MiniFASv2 input. Not imageLetterbox() on purpose: it mirrors the model's own
// preprocessing, which differs in rounding, resampling and padding.
ImageRGB imageLetterboxReflect101(const ImageRGB& src, int imgsz);

// Mirrors crop() in suriAI/face-antispoof-onnx src/inference/preprocess.py.
ImageRGB imageSquareCropReflect101(const ImageRGB& src, int x1, int y1, int x2, int y2,
                                   float scale);
