#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace biopass {

// SHA-256 (FIPS 180-4). Used to name and check model files; small enough to
// keep in the repo instead of pulling a crypto library into the root tools.
class Sha256 {
 public:
  Sha256();
  void update(const void* data, size_t len);
  // 64 lowercase hex characters. Call once; the object is spent afterwards.
  std::string hex();

 private:
  void block(const uint8_t* p);

  uint32_t state_[8];
  uint8_t buf_[64];
  size_t buf_len_ = 0;
  uint64_t total_ = 0;
};

std::string sha256Hex(std::string_view data);

// True for exactly 64 characters of [0-9a-f]: the only form a model hash may
// take before it becomes part of a file name.
bool isSha256Hex(std::string_view text);

}  // namespace biopass
