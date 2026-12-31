#pragma once

#include <spdlog/spdlog.h>

#include <string>
#include <utility>

#include "capture_policy.h"
#include "frame_sampling.h"
#include "image.h"

namespace biopass {

struct CaptureOutcome {
  ImageRGB image;
  // A buffer could not be given back to the camera: the session must close.
  bool broken = false;
};

// One capture, the same for every backend: throw away `discard_count` warm-up
// frames, then read `samples` good frames and keep the best. Many IR emitters
// strobe lit/dark, and a fixed warm-up count lands on the same phase every
// time, so with several samples the brightest one that isn't over-exposed
// wins. With one sample it is that frame.
//
// Source has a Frame type and:
//   bool next(Frame&)                  waits for a frame; false when none came
//   bool requeue(const Frame&)         gives its buffer back; false is fatal
//   bool read(const Frame&, ImageRGB&) false for a frame to drop
//   bool isOpen()
template <typename Source>
CaptureOutcome captureBestFrame(Source& source, int discard_count, int samples,
                                const std::string& camera_label) {
  for (int i = 0; i < discard_count; ++i) {
    typename Source::Frame frame{};
    if (!source.next(frame)) {
      return {};
    }
    if (!source.requeue(frame)) {
      return {ImageRGB{}, true};
    }
  }

  FrameSampling sampling(samples, kMaxDroppedFrames);
  ImageRGB best;
  double best_mean = 0.0;
  ImageRGB trailing_mono;
  double trailing_mono_mean = 0.0;
  int trailing_mono_count = 0;
  bool saw_colour = false;
  while (sampling.wantsMore()) {
    typename Source::Frame frame{};
    if (!source.next(frame)) {
      break;
    }
    ImageRGB image;
    const bool ok = source.read(frame, image);
    if (!source.requeue(frame)) {
      return {ImageRGB{}, true};
    }
    if (!ok) {
      sampling.recordDropped();
      continue;
    }
    sampling.recordGood();
    if (samples <= 1) {
      if (best.empty()) {
        best = std::move(image);
      }
      continue;
    }
    const double mean = meanLuma(image);
    // Track the best frame in the current contiguous trailing run of monochrome
    // frames. A colour frame clears the run so a genuine RGB camera's dark or
    // dim startup frames can never override subsequent colour frames; once
    // colour has been seen, require at least two consecutive well-exposed
    // trailing monochrome frames so a single flicker glitch cannot mask a
    // colour stream.
    if (isMonochrome(image)) {
      ++trailing_mono_count;
      if (trailing_mono.empty() || irFrameScore(mean) > irFrameScore(trailing_mono_mean)) {
        trailing_mono_mean = mean;
        trailing_mono = std::move(image);
      }
    } else {
      saw_colour = true;
      trailing_mono = ImageRGB{};
      trailing_mono_mean = 0.0;
      trailing_mono_count = 0;
      if (best.empty() || irFrameScore(mean) > irFrameScore(best_mean)) {
        best_mean = mean;
        best = std::move(image);
      }
    }
  }
  if (samples > 1 && !trailing_mono.empty() &&
      (!saw_colour || (trailing_mono_count >= 2 && irFrameScore(trailing_mono_mean) > 0.0))) {
    best = std::move(trailing_mono);
    best_mean = trailing_mono_mean;
  }
  if (!sampling.gotAny() && source.isOpen()) {
    spdlog::error("FaceAuth: No usable frame from '{}' after {} dropped frames", camera_label,
                  kMaxDroppedFrames);
  }
  if (samples > 1 && !best.empty()) {
    spdlog::debug("FaceAuth: Kept brightest of {} frames from '{}' (mean={:.1f})", samples,
                  camera_label, best_mean);
  }
  return {std::move(best), false};
}

}  // namespace biopass
