#pragma once

namespace biopass {

// Read by the app (app/src-tauri/src/keyring.rs keeps the same numbers).
// Avoid 126 and 127, which pkexec uses.
enum class KeyringExit : int {
  Ok = 0,
  Usage = 2,
  NotAuthorized = 3,  // not run as root through pkexec, or bad PKEXEC_UID
  WrongPassword = 4,
  NoLocalAccount = 5,  // no usable /etc/shadow entry (LDAP, SSSD, locked)
  BadInput = 6,        // empty, longer than 128 bytes, NUL inside, or timed out
  NoTpm = 7,
  OwnerAuthSet = 8,
  PcrUnsupported = 9,
  TpmError = 10,
  StorageError = 11,
};

constexpr int keyringExitCode(KeyringExit e) { return static_cast<int>(e); }

}  // namespace biopass
