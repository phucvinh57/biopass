#pragma once

namespace biopass {

// Exit codes of biopass-store, read by the app (app/src-tauri/src/store.rs
// keeps the same numbers). 126 and 127 are pkexec's own (not authorized,
// dismissed); stay clear of them.
enum class StoreExit : int {
  Ok = 0,
  Usage = 2,
  NotAuthorized = 3,    // not root through pkexec/sudo, or bad PKEXEC_UID
  BadInput = 4,         // malformed request, or config/models/face refused
  Conflict = 5,         // the store changed since the request was built
  StaleOwner = 6,       // the store belongs to another account name
  AlreadyImported = 7,  // import: the user already has a store
  NothingToImport = 8,  // import: no usable legacy config
  StorageError = 9,
  UnknownUser = 10,
  StoreUnsafe = 11,  // /var/lib/biopass/users fails the ownership checks
};

constexpr int storeExitCode(StoreExit e) { return static_cast<int>(e); }

}  // namespace biopass
