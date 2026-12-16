#include "passwd_entry.h"

#include <pwd.h>

#include <vector>

namespace biopass {

namespace {

constexpr size_t kBufferSize = 16384;

std::optional<PasswdEntry> entryFrom(int rc, const struct passwd* found) {
  if (rc != 0 || found == nullptr) {
    return std::nullopt;
  }
  PasswdEntry entry;
  entry.name = found->pw_name != nullptr ? found->pw_name : "";
  entry.uid = found->pw_uid;
  entry.gid = found->pw_gid;
  entry.home = found->pw_dir != nullptr ? found->pw_dir : "";
  return entry;
}

}  // namespace

std::optional<PasswdEntry> passwdByUid(uid_t uid) {
  std::vector<char> buf(kBufferSize);
  struct passwd pw{};
  struct passwd* found = nullptr;
  const int rc = getpwuid_r(uid, &pw, buf.data(), buf.size(), &found);
  return entryFrom(rc, found);
}

std::optional<PasswdEntry> passwdByName(const char* name) {
  std::vector<char> buf(kBufferSize);
  struct passwd pw{};
  struct passwd* found = nullptr;
  const int rc = getpwnam_r(name, &pw, buf.data(), buf.size(), &found);
  return entryFrom(rc, found);
}

}  // namespace biopass
