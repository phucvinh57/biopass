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

// An entry without an absolute home is refused. There is no fallback
// ($HOME, /etc): a user that can't be resolved has no Biopass data.
std::optional<UserPaths> resolveUser(const std::string& username);

}  // namespace biopass
