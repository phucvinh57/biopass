#pragma once

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include <cstddef>

namespace biopass {

// One-shot channel carrying the saved password from biopass-helper to pam.cc
// (docs/Keyring.md). Dependency-free because pam.cc is loaded into gdm, sudo
// and others.

// Same limit as the sealed secret (keyring/secret_buffer.h).
inline constexpr size_t kMaxAuthtokLen = 128;

// 1..kMaxAuthtokLen bytes, no NUL (PAM_AUTHTOK is a C string).
inline bool isValidAuthtok(const char* data, size_t len) {
  return len > 0 && len <= kMaxAuthtokLen && memchr(data, 0, len) == nullptr;
}

inline bool writeAuthtok(int fd, const char* data, size_t len) {
  while (len > 0) {
    const ssize_t n = write(fd, data, len);
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      return false;
    }
    data += n;
    len -= static_cast<size_t>(n);
  }
  return true;
}

// `buf` needs kMaxAuthtokLen + 2 bytes. Call only after the helper has exited.
// The fd is made non-blocking so a write end held open elsewhere can't hang
// the read. Returns 0 and wipes `buf` when nothing valid.
inline size_t readAuthtok(int fd, char* buf, size_t buf_size) {
  if (buf_size < kMaxAuthtokLen + 2) {
    return 0;
  }
  const int flags = fcntl(fd, F_GETFL);
  if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
    return 0;
  }
  // One byte more than allowed, so an over-long value is seen and refused.
  const size_t want = kMaxAuthtokLen + 1;
  size_t got = 0;
  while (got < want) {
    const ssize_t n = read(fd, buf + got, want - got);
    if (n > 0) {
      got += static_cast<size_t>(n);
      continue;
    }
    if (n < 0 && errno == EINTR) {
      continue;
    }
    if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
      got = 0;
    }
    break;
  }
  if (!isValidAuthtok(buf, got)) {
    explicit_bzero(buf, buf_size);
    return 0;
  }
  buf[got] = '\0';
  return got;
}

}  // namespace biopass
