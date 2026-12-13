#pragma once

#include <sys/types.h>

#include <string>

#include "model_store.h"

namespace biopass {

// Debug Mode output of the root helper. Outside $HOME so root never writes
// through a path the user controls:
//
//   /var/log/biopass/               0755 root
//   /var/log/biopass/<uid>/         0750 root, ACL: the user may read
//     <yyyy-mm-dd>.log              0640
//     debugs/<reason>.<ms>.jpg      0750 dir, 0640 files
//
// Every directory on the way is checked like the stores (core/secure_dir.h).
struct LogRoot {
  // The system log directory may be group-writable (Ubuntu: root:syslog 0775),
  // so it only has to be root-owned and not writable by others. `name` and
  // everything below it must be root-owned and not group/other-writable.
  std::string base = "/var/log";
  std::string name = "biopass";
  uid_t owner = 0;
};

int openUserLogDir(const LogRoot& root, uid_t uid, const std::string& sub = "");

// Returns a /proc/self/fd path so a path-based logger opens exactly that file.
std::string touchLogFile(int dir, const std::string& name, uid_t owner, uid_t reader);

bool writeLogFile(int dir, const std::string& name, const void* bytes, size_t len, uid_t owner,
                  uid_t reader);

}  // namespace biopass
