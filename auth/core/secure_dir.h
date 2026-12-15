#pragma once

#include <sys/types.h>

#include <cstddef>
#include <functional>
#include <optional>
#include <string>

namespace biopass {

class UniqueFd {
 public:
  explicit UniqueFd(int fd = -1) : fd_(fd) {}
  ~UniqueFd() { reset(); }
  UniqueFd(const UniqueFd&) = delete;
  UniqueFd& operator=(const UniqueFd&) = delete;
  UniqueFd(UniqueFd&& other) noexcept : fd_(other.release()) {}
  UniqueFd& operator=(UniqueFd&& other) noexcept {
    if (this != &other) {
      reset(other.release());
    }
    return *this;
  }
  int get() const { return fd_; }
  bool ok() const { return fd_ >= 0; }
  int release() {
    const int fd = fd_;
    fd_ = -1;
    return fd;
  }
  void reset(int fd = -1);

 private:
  int fd_;
};

bool isSafeDir(int fd, uid_t owner);

// Mode 0600/0700 plus a POSIX ACL entry for `reader`. No group is used since
// a primary group may be shared with other accounts. stat() shows 0640/0750
// (group bits are the ACL mask). False when the filesystem has no ACLs.
bool makeReadableBy(int fd, uid_t owner, uid_t reader, bool is_dir);

// Does not follow symlinks. -1 with errno = ENOENT when missing, EPERM when it
// fails isSafeDir().
int openDirAt(int parent, const std::string& name, bool create, mode_t mode, uid_t owner);

// Opens with O_PATH, which needs only search (x) permission, so a non-root
// caller can pass through a 0711 directory. The fd is only good as an *at()
// dirfd and for fstat().
int openDirPathAt(int parent, const std::string& name, uid_t owner);

// Checks every directory from `base` down. `base`'s ancestors are not
// checked, so production code passes "/". EINVAL for a malformed `rel`.
int openOwnedPath(const std::string& base, const std::string& rel, uid_t owner,
                  size_t create_last = 0, mode_t mode = 0755);

// Does not follow symlinks or block on a FIFO. -1 with errno = ENOENT when
// missing, EPERM when a check fails (a symlink's ELOOP too), EFBIG when the
// size is out of range.
int openOwnedFile(int dir, const std::string& name, uid_t owner, mode_t forbidden_mode,
                  size_t max_size);

bool readAllFd(int fd, size_t max_size, std::string& out);

// The regular file `name` in `dir` (AT_FDCWD for a path) of 1 to `max_size`
// bytes, read with the caller's own permissions and no ownership check. Does
// not follow a symlink or block on a FIFO.
std::optional<std::string> readRegularFileAt(int dir, const std::string& name, size_t max_size);

// Calls `each` with the name of every entry of `dir` except "." and "..",
// until it returns false. False when `dir` cannot be listed.
bool forEachDirEntry(int dir, const std::function<bool(const std::string& name)>& each);

bool writeAllFd(int fd, const void* data, size_t len);

}  // namespace biopass
