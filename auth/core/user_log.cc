#include "user_log.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "secure_dir.h"

namespace biopass {

namespace {

// Opens `name` under `parent`, creating it (readable by `reader`) when
// missing.
int openOrMakeDir(int parent, const std::string& name, uid_t owner, uid_t reader) {
  UniqueFd dir(openDirAt(parent, name, /*create=*/false, 0750, owner));
  if (dir.ok()) {
    return dir.release();
  }
  if (errno != ENOENT || mkdirat(parent, name.c_str(), 0700) != 0) {
    return -1;
  }
  dir.reset(openat(parent, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
  if (!dir.ok() || !makeReadableBy(dir.get(), owner, reader, /*is_dir=*/true) ||
      !isSafeDir(dir.get(), owner)) {
    return -1;
  }
  return dir.release();
}

}  // namespace

int openUserLogDir(const LogRoot& root, uid_t uid, const std::string& sub) {
  if (geteuid() != root.owner) {
    return -1;
  }
  UniqueFd logs(open(root.base.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
  struct stat st{};
  if (!logs.ok() || fstat(logs.get(), &st) != 0 || st.st_uid != root.owner ||
      (st.st_mode & S_IWOTH) != 0) {
    return -1;
  }
  // Root-owned and not group/other-writable, or it is not used.
  UniqueFd base(openDirAt(logs.get(), root.name, /*create=*/true, 0755, root.owner));
  if (!base.ok()) {
    return -1;
  }
  UniqueFd user(openOrMakeDir(base.get(), std::to_string(uid), root.owner, uid));
  if (!user.ok() || sub.empty()) {
    return user.release();
  }
  return openOrMakeDir(user.get(), sub, root.owner, uid);
}

std::string touchLogFile(int dir, const std::string& name, uid_t owner, uid_t reader) {
  UniqueFd file(openat(dir, name.c_str(),
                       O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600));
  struct stat st{};
  if (!file.ok() || fstat(file.get(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != owner ||
      !makeReadableBy(file.get(), owner, reader, /*is_dir=*/false)) {
    return {};
  }
  return "/proc/self/fd/" + std::to_string(dir) + "/" + name;
}

bool writeLogFile(int dir, const std::string& name, const void* bytes, size_t len, uid_t owner,
                  uid_t reader) {
  UniqueFd file(
      openat(dir, name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
  return file.ok() && writeAllFd(file.get(), bytes, len) &&
         makeReadableBy(file.get(), owner, reader, /*is_dir=*/false);
}

}  // namespace biopass
