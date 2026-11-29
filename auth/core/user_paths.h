#pragma once

#include <sys/types.h>

#include <optional>
#include <string>

namespace biopass {

// A user's passwd entry. Biopass keeps nothing in the home directory: config,
// models and faces are in the root-owned store (core/user_store.h), logs in
// /var/log/biopass (core/user_log.h). `home` is only for importing Biopass
// 1.x data (store/legacy_import.h).
struct UserPaths {
  uid_t uid = 0;
  gid_t gid = 0;
  std::string home;
};

// Looks the user up with getpwnam_r (thread-safe). nullopt when the user has
// no passwd entry or the home dir isn't an absolute path. There is no
// fallback ($HOME, /etc): a user that can't be resolved has no Biopass data.
std::optional<UserPaths> resolveUser(const std::string& username);

}  // namespace biopass
