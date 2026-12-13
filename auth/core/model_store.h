#pragma once

#include <sys/types.h>

#include <cstddef>
#include <string>
#include <string_view>

namespace biopass {

// Every directory from `base` down must be owned by `owner`, not group/other
// writable and not a symlink (core/secure_dir.h).
struct StoreRoot {
  std::string base = "/";
  std::string rel = "var/lib/biopass";
  uid_t owner = 0;
};

inline constexpr size_t kMaxModelBytes = 512u << 20;

// <root>/models/<sha256>.onnx, shared by all users. A file's name is the
// SHA-256 of its content. Only biopass-models writes here.

// Empty unless `sha256` is exactly 64 lowercase hex characters. The only way
// a hash becomes part of a path.
std::string modelFileName(std::string_view sha256);

enum class StoreRead {
  Ok,
  NotFound,
  Unsafe,   // wrong owner, group/other writable, symlink, not a regular file
  Invalid,  // too large, not ONNX, or uses external data
  Error,
};

// Checks the model with scanOnnx(). The content is not hashed again because
// only the store owner can write and biopass-models checked the hash.
StoreRead readStoreModel(const StoreRoot& root, std::string_view sha256, std::string& out);

bool storeHasModel(const StoreRoot& root, std::string_view sha256);

enum class StoreWrite { Ok, Unsafe, Error };

// The caller has already checked the hash and scanned the model.
StoreWrite installStoreModel(const StoreRoot& root, std::string_view sha256,
                             std::string_view bytes);

StoreWrite removeStoreModel(const StoreRoot& root, std::string_view sha256);

}  // namespace biopass
