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
    const double mean = samples > 1 ? meanLuma(image) : 0.0;
    if (best.empty() || irFrameScore(mean) > irFrameScore(best_mean)) {
      best_mean = mean;
      best = std::move(image);
    }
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
