#pragma once

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>

#include <atomic>
#include <mutex>
#include <string>

namespace biopass {

// One-way status channel from biopass-helper to pam.cc. stdout/stderr must
// stay silent (see helper.cc). Format: "<KIND> <text>\n" with INFO or ERROR.
// pam.cc relays only those two. RESULT <code> is the machine-readable end of
// the run (success, ignored, failed or a method's reason code), for callers
// that read the channel themselves.
//
// Header-only: the Tauri app links libbiopass_fingerprint.a alone, so methods
// must not depend on biopass_core to report status.

namespace status_detail {

struct State {
  // Methods may run in parallel. Serialize so lines never interleave.
  std::mutex mutex;
  int fd = -1;
  std::atomic<bool> scan_announced{false};
  std::atomic<bool> error_reported{false};
};

inline State& state() {
  static State s;
  return s;
}

inline void writeLine(const char* kind, const std::string& message) {
  State& s = state();
  std::lock_guard<std::mutex> lock(s.mutex);
  if (s.fd < 0) {
    return;
  }

  // Flatten newlines so a message can't split or smuggle a second KIND.
  std::string line = std::string(kind) + " " + message;
  for (char& c : line) {
    if (c == '\n' || c == '\r') {
      c = ' ';
    }
  }
  line.push_back('\n');

  const char* data = line.data();
  size_t remaining = line.size();
  while (remaining > 0) {
    ssize_t written = write(s.fd, data, remaining);
    if (written < 0) {
      if (errno == EINTR) {
        continue;
      }
      // Reader is gone. Stop reporting rather than affect authentication.
      close(s.fd);
      s.fd = -1;
      return;
    }
    data += written;
    remaining -= static_cast<size_t>(written);
  }
}

}  // namespace status_detail

inline void setStatusFd(int fd) {
  status_detail::State& s = status_detail::state();
  std::lock_guard<std::mutex> lock(s.mutex);
  if (s.fd >= 0) {
    close(s.fd);
  }
  s.fd = -1;
  if (fd < 0 || fcntl(fd, F_GETFD) < 0) {
    return;
  }
  // CLOEXEC: a lingering holder would delay pam.cc seeing EOF.
  // SIGPIPE ignored: a vanished reader must not kill the helper.
  fcntl(fd, F_SETFD, FD_CLOEXEC);
  signal(SIGPIPE, SIG_IGN);
  s.fd = fd;
}

inline void reportInfo(const std::string& message) { status_detail::writeLine("INFO", message); }

inline void reportError(const std::string& message) {
  status_detail::state().error_reported.store(true);
  status_detail::writeLine("ERROR", message);
}

inline void reportResult(const std::string& code) { status_detail::writeLine("RESULT", code); }

// True once any ERROR line was requested since resetErrorReported(), so the
// helper doesn't add a generic message after a specific one.
inline bool errorReported() { return status_detail::state().error_reported.load(); }

inline void resetErrorReported() { status_detail::state().error_reported.store(false); }

// Sends only the first prompt until resetScanStart(). GNOME shows each
// message for 2 s before it unlocks, so parallel methods share one.
inline void reportScanStart(const std::string& message) {
  if (!status_detail::state().scan_announced.exchange(true)) {
    reportInfo(message);
  }
}

inline void resetScanStart() { status_detail::state().scan_announced.store(false); }

}  // namespace biopass
