#pragma once

#include <sys/types.h>

#include <optional>
#include <string>

namespace biopass {

struct UserPaths {
  uid_t uid = 0;
  gid_t gid = 0;
  std::string home;
};

// `home` is only for importing Biopass 1.x data. There is no fallback
// ($HOME, /etc): a user that can't be resolved has no Biopass data.
std::optional<UserPaths> resolveUser(const std::string& username);

}  // namespace biopass
