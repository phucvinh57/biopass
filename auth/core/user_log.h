#pragma once

#include <sys/types.h>

#include <string>

#include "model_store.h"

namespace biopass {

// Debug Mode output of the root helper, outside $HOME so that root never
// writes through a path the user controls:
//
//   /var/log/biopass/               0755 root
//   /var/log/biopass/<uid>/         0750 root, ACL: the user may read
//     <yyyy-mm-dd>.log              0640
//     debugs/<reason>.<ms>.jpg      0750 dir, 0640 files
//
// The ACL lets the user, and no one else, read their own logs. Every directory on the way is
// checked like the stores (core/secure_dir.h).
struct LogRoot {
  // The system log directory. Some distributions make it group-writable
  // (Ubuntu: root:syslog 0775), so it only has to be a root-owned directory
  // that others cannot write. `name` and everything below it must be
  // root-owned and not group/other-writable. (That group could still put
  // another such directory under this name; it holds only logs.)
  std::string base = "/var/log";
  std::string name = "biopass";
  uid_t owner = 0;
};

// Opens (creating as needed) the user's log directory, or its `sub`
// directory when given. -1 when the process is not the owner of the log
// root, or anything on the way is unsafe.
int openUserLogDir(const LogRoot& root, uid_t uid, const std::string& sub = "");

// Creates `name` in `dir` (readable by `reader`) if it is missing and returns its
// path through /proc/self/fd, so a path-based logger opens exactly that
// file. Empty on failure.
std::string touchLogFile(int dir, const std::string& name, uid_t owner, uid_t reader);

// Writes `bytes` as a new file `name` in `dir`, readable by `reader`.
bool writeLogFile(int dir, const std::string& name, const void* bytes, size_t len, uid_t owner,
                  uid_t reader);

}  // namespace biopass
