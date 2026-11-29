#pragma once

#include <sys/types.h>

#include <cstddef>
#include <string>
#include <string_view>

namespace biopass {

// Root of everything Biopass keeps outside $HOME: <base>/<rel>, owned by
// `owner`. Every directory from `base` down must be owned by `owner`, not
// group/other writable and not a symlink (core/secure_dir.h). Tests point
// `base` at a temp dir owned by the test user.
struct StoreRoot {
  std::string base = "/";
  std::string rel = "var/lib/biopass";
  uid_t owner = 0;
};

// Larger than any face model; only stops absurd files.
inline constexpr size_t kMaxModelBytes = 512u << 20;

// The shared model store: <root>/models/<sha256>.onnx, dir 0755, files 0644,
// all owned by the store owner. A file's name is the SHA-256 of its content,
// so one model is kept once for all users and a name can never lead to other
// content. Only biopass-models writes here.

// "<sha256>.onnx", or empty unless `sha256` is exactly 64 lowercase hex
// characters. The only way a hash becomes part of a path.
std::string modelFileName(std::string_view sha256);

enum class StoreRead {
  Ok,
  NotFound,
  Unsafe,   // wrong owner, group/other writable, symlink, not a regular file
  Invalid,  // too large, not ONNX, or uses external data
  Error,
};

// Reads the model named by `sha256` and checks it with scanOnnx(). The
// content is not hashed again: only the store owner can write the store and
// biopass-models checked the hash before the rename.
StoreRead readStoreModel(const StoreRoot& root, std::string_view sha256, std::string& out);

// True when the model is in the store and passes the ownership checks.
// Reads no content.
bool storeHasModel(const StoreRoot& root, std::string_view sha256);

enum class StoreWrite { Ok, Unsafe, Error };

// Writes `bytes` as <sha256>.onnx (temp file, fsync, rename, fsync dir),
// creating the store directories as needed. A valid file already there is
// kept. The caller has already checked the hash and scanned the model.
StoreWrite installStoreModel(const StoreRoot& root, std::string_view sha256,
                             std::string_view bytes);

// Deletes the model. Ok when it was not there.
StoreWrite removeStoreModel(const StoreRoot& root, std::string_view sha256);

}  // namespace biopass
