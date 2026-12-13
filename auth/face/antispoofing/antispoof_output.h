#pragma once

#include <cstddef>

namespace biopass {

struct AntiSpoofDecision {
  bool valid;
  bool spoof;
  // Spoof probability. 1 when the output is invalid.
  float score;
};

// MobileNetV3: two probabilities from a final Softmax, index 0 = spoof. Spoof iff the
// spoof class wins (ties count as spoof) and its probability >= threshold.
// Fails closed: wrong size, NaN/inf, values outside [0, 1] or not summing to 1 (raw
// logits) give valid = false and spoof = true.
AntiSpoofDecision decodeMobileNetV3Output(const float* data, size_t size, float threshold);

// MiniFASv2: two raw logits, index 0 = real, index 1 = spoof. Spoof iff softmax spoof
// probability >= threshold. Fails closed: wrong size or NaN/inf logits give valid = false
// and spoof = true.
AntiSpoofDecision decodeMiniFasV2Output(const float* data, size_t size, float threshold);

}  // namespace biopass
