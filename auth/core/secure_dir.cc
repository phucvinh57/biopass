#include "secure_dir.h"

#include <dirent.h>
#include <endian.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

namespace biopass {

void UniqueFd::reset(int fd) {
  if (fd_ >= 0) {
    close(fd_);
  }
  fd_ = fd;
}

bool isSafeDir(int fd, uid_t owner) {
  struct stat st{};
  return fstat(fd, &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == owner &&
         (st.st_mode & (S_IWGRP | S_IWOTH)) == 0;
}

bool makeReadableBy(int fd, uid_t owner, uid_t reader, bool is_dir) {
  // The kernel's xattr form of a POSIX ACL (linux/posix_acl_xattr.h):
  // a version, then {tag, perm, id} entries in tag order, little-endian.
  constexpr uint32_t kVersion = 2;
  constexpr uint16_t kUserObj = 0x01, kUser = 0x02, kGroupObj = 0x04, kMask = 0x10, kOther = 0x20;
  constexpr uint32_t kNoId = 0xffffffff;
  const uint16_t read = is_dir ? 5 : 4;
  struct Entry {
    uint16_t tag;
    uint16_t perm;
    uint32_t id;
  };
  const Entry entries[] = {
      {kUserObj, static_cast<uint16_t>(read | 2), kNoId},
      {kUser, read, static_cast<uint32_t>(reader)},
      {kGroupObj, 0, kNoId},
      {kMask, read, kNoId},
      {kOther, 0, kNoId},
  };
  unsigned char acl[sizeof(uint32_t) + sizeof(entries)];
  const uint32_t version = htole32(kVersion);
  std::memcpy(acl, &version, sizeof(version));
  size_t at = sizeof(version);
  for (const Entry& entry : entries) {
    const Entry le{htole16(entry.tag), htole16(entry.perm), htole32(entry.id)};
    std::memcpy(acl + at, &le, sizeof(le));
    at += sizeof(le);
  }
  // Group root when the owner is: the creating process's group may be the
  // user's (a display manager runs PAM with it).
  const gid_t group = owner == 0 ? 0 : static_cast<gid_t>(-1);
  return fchown(fd, owner, group) == 0 && fchmod(fd, is_dir ? 0700 : 0600) == 0 &&
         fsetxattr(fd, "system.posix_acl_access", acl, sizeof(acl), 0) == 0;
}

int openDirAt(int parent, const std::string& name, bool create, mode_t mode, uid_t owner) {
  constexpr int kFlags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
  int fd = openat(parent, name.c_str(), kFlags);
  if (fd < 0 && errno == ENOENT && create) {
    if (mkdirat(parent, name.c_str(), mode) != 0 && errno != EEXIST) {
      return -1;
    }
    fd = openat(parent, name.c_str(), kFlags);
    // mkdir applies the umask and the caller's group (under a display
    // manager, the user's). Set the intended mode and group.
    if (fd >= 0 && isSafeDir(fd, owner) &&
        (fchmod(fd, mode) != 0 || (owner == 0 && fchown(fd, static_cast<uid_t>(-1), 0) != 0))) {
      const int saved = errno;
      close(fd);
      errno = saved;
      return -1;
    }
  }
  if (fd < 0) {
    return -1;
  }
  if (!isSafeDir(fd, owner)) {
    close(fd);
    errno = EPERM;
    return -1;
  }
  return fd;
}

int openDirPathAt(int parent, const std::string& name, uid_t owner) {
  const int fd = openat(parent, name.c_str(), O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (fd < 0) {
    return -1;
  }
  if (!isSafeDir(fd, owner)) {
    close(fd);
    errno = EPERM;
    return -1;
  }
  return fd;
}

int openOwnedPath(const std::string& base, const std::string& rel, uid_t owner, size_t create_last,
                  mode_t mode) {
  std::vector<std::string> parts;
  size_t start = 0;
  while (start <= rel.size()) {
    const size_t slash = rel.find('/', start);
    const size_t end = slash == std::string::npos ? rel.size() : slash;
    const std::string part = rel.substr(start, end - start);
    if (part.empty() || part == "." || part == ".." || part.find('\0') != std::string::npos) {
      errno = EINVAL;
      return -1;
    }
    parts.push_back(part);
    if (slash == std::string::npos) {
      break;
    }
    start = slash + 1;
  }
  if (base.empty() || base[0] != '/') {
    errno = EINVAL;
    return -1;
  }

  UniqueFd dir(openDirAt(AT_FDCWD, base, /*create=*/false, mode, owner));
  if (!dir.ok()) {
    return -1;
  }
  for (size_t i = 0; i < parts.size(); ++i) {
    const bool create = parts.size() - i <= create_last;
    UniqueFd next(openDirAt(dir.get(), parts[i], create, mode, owner));
    if (!next.ok()) {
      return -1;
    }
    dir = std::move(next);
  }
  return dir.release();
}

int openOwnedFile(int dir, const std::string& name, uid_t owner, mode_t forbidden_mode,
                  size_t max_size) {
  UniqueFd file(
      openat(dir, name.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY | O_CLOEXEC));
  if (!file.ok()) {
    if (errno == ELOOP) {
      errno = EPERM;
    }
    return -1;
  }
  struct stat st{};
  if (fstat(file.get(), &st) != 0) {
    return -1;
  }
  if (!S_ISREG(st.st_mode) || st.st_uid != owner || (st.st_mode & forbidden_mode) != 0) {
    errno = EPERM;
    return -1;
  }
  if (st.st_size <= 0 || static_cast<size_t>(st.st_size) > max_size) {
    errno = EFBIG;
    return -1;
  }
  return file.release();
}

bool readAllFd(int fd, size_t max_size, std::string& out) {
  out.clear();
  char buf[65536];
  while (true) {
    const ssize_t n = read(fd, buf, sizeof(buf));
    if (n < 0 && errno == EINTR) {
      continue;
    }
    if (n < 0) {
      out.clear();
      return false;
    }
    if (n == 0) {
      break;
    }
    if (out.size() + static_cast<size_t>(n) > max_size) {
      out.clear();
      return false;
    }
    out.append(buf, static_cast<size_t>(n));
  }
  return !out.empty();
}

std::optional<std::string> readRegularFileAt(int dir, const std::string& name, size_t max_size) {
  UniqueFd file(
      openat(dir, name.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY | O_CLOEXEC));
  struct stat st{};
  std::string out;
  if (!file.ok() || fstat(file.get(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
      static_cast<size_t>(st.st_size) > max_size || !readAllFd(file.get(), max_size, out)) {
    return std::nullopt;
  }
  return out;
}

bool forEachDirEntry(int dir, const std::function<bool(const std::string& name)>& each) {
  // fdopendir takes over its fd, and a duplicate shares the read position.
  const int dup_fd = dup(dir);
  if (dup_fd < 0) {
    return false;
  }
  DIR* d = fdopendir(dup_fd);
  if (d == nullptr) {
    close(dup_fd);
    return false;
  }
  rewinddir(d);
  while (const struct dirent* entry = readdir(d)) {
    const std::string name = entry->d_name;
    if (name != "." && name != ".." && !each(name)) {
      break;
    }
  }
  closedir(d);
  return true;
}

bool writeAllFd(int fd, const void* data, size_t len) {
  const char* p = static_cast<const char*>(data);
  while (len > 0) {
    const ssize_t n = write(fd, p, len);
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      return false;
    }
    p += n;
    len -= static_cast<size_t>(n);
  }
  return true;
}

}  // namespace biopass
