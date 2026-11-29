#pragma once

namespace biopass {

// Exit codes of biopass-models, read by the app (app/src-tauri/src/models.rs
// keeps the same numbers). 126 and 127 are pkexec's own (not authorized,
// dismissed); stay clear of them.
enum class ModelsExit : int {
  Ok = 0,
  Usage = 2,
  NotAuthorized = 3,  // not root, or a command pkexec may not run
  BadInput = 4,       // malformed request, too large, or timed out
  HashMismatch = 5,   // content does not hash to the name it was sent under
  InvalidModel = 6,   // not ONNX, or keeps tensor data in another file
  StoreUnsafe = 7,    // /var/lib/biopass/models fails the ownership checks
  StorageError = 8,
};

constexpr int modelsExitCode(ModelsExit e) { return static_cast<int>(e); }

}  // namespace biopass
