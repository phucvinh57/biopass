#pragma once

#include <sys/types.h>

#include <cstddef>
#include <string>

namespace biopass {

// Closes the fd on scope exit.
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

// True when `fd` is a directory owned by `owner` that group and other cannot
// write.
bool isSafeDir(int fd, uid_t owner);

// Makes `fd` (a file, or a directory when `is_dir`) owned by `owner` and
// readable by `reader` alone besides it: mode 0600/0700 plus a POSIX ACL
// entry for that one user (r-- / r-x). No group is used: a user's primary
// group may be shared with other accounts. stat() then shows 0640/0750, the
// group bits being the ACL mask. False when the filesystem has no ACLs.
bool makeReadableBy(int fd, uid_t owner, uid_t reader, bool is_dir);

// Opens `name` under `parent` (AT_FDCWD for an absolute path) as a directory
// without following a symlink, creating it with `mode` if asked. -1 with
// errno = ENOENT when it is missing, EPERM when it fails isSafeDir().
int openDirAt(int parent, const std::string& name, bool create, mode_t mode, uid_t owner);

// Like openDirAt() without `create`, but opens with O_PATH: it needs only
// search (x) permission, so a non-root caller can pass through a 0711
// directory. The fd serves only as an *at() dirfd and for fstat(): it cannot
// be read, listed, fsync'd or chmod'ed.
int openDirPathAt(int parent, const std::string& name, uid_t owner);

// Opens `rel` (components separated by '/', no "." or "..") under `base`, one
// component at a time with openDirAt(), so every directory from `base` down
// is owned by `owner`, not group/other writable and not a symlink. `base`
// itself is opened and checked the same way; its ancestors are not, so
// production code passes "/". The last `create_last` components are created
// with `mode` when missing. Returns the fd of the final directory, or -1 with
// errno as openDirAt() sets it (EINVAL for a malformed path).
int openOwnedPath(const std::string& base, const std::string& rel, uid_t owner,
                  size_t create_last = 0, mode_t mode = 0755);

// Opens the regular file `name` under `dir` for reading without following a
// symlink and without blocking on a FIFO. The file must be owned by `owner`,
// have no permission bit in `forbidden_mode` (e.g. 022: not group/other
// writable) and be 1..max_size bytes. -1 with errno = ENOENT when missing,
// EPERM when a check fails (ELOOP from a symlink is reported as EPERM),
// EFBIG when the size is out of range.
int openOwnedFile(int dir, const std::string& name, uid_t owner, mode_t forbidden_mode,
                  size_t max_size);

// Reads the whole of `fd` (at most `max_size` bytes) into `out`. False on a
// read error, an empty file or one longer than `max_size`.
bool readAllFd(int fd, size_t max_size, std::string& out);

// Writes all of `data`, retrying on EINTR.
bool writeAllFd(int fd, const void* data, size_t len);

}  // namespace biopass
