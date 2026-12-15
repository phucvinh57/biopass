#pragma once

#include <sys/types.h>

#include <optional>
#include <string>

namespace biopass {

// One account from the passwd database (through NSS).
struct PasswdEntry {
  std::string name;
  uid_t uid = 0;
  gid_t gid = 0;
  std::string home;
};

// Nothing when there is no such account or the lookup failed. The caller
// decides which accounts it accepts (root, an empty name).
std::optional<PasswdEntry> passwdByUid(uid_t uid);
std::optional<PasswdEntry> passwdByName(const char* name);

}  // namespace biopass
