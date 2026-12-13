#pragma once

#include <string>

namespace biopass {

enum class PasswordCheck {
  Match,
  Mismatch,
  NoLocalAccount,  // no /etc/shadow entry (LDAP, SSSD, ...)
  Unreadable,      // /etc/shadow can't be read: not root, or denied by SELinux
  Locked,          // empty, "!..." or "*..." hash: no password login
  Error,           // crypt_r failed (unsupported hash method, ...)
};

// Constant-time compare. Locked or empty hashes never match.
PasswordCheck verifyAgainstHash(const char* password, const char* hash);

PasswordCheck verifyLocalPassword(const std::string& username, const char* password);

}  // namespace biopass
