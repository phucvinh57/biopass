#pragma once

// Time limits shared by the PAM module (pam/helper_wait.h) and the helper
// (AuthManager), plus a cancel-aware sleep.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>

namespace biopass {

// The PAM module SIGKILLs biopass-helper after this, so a stuck camera or
// fprintd can't keep the user from the password prompt.
inline constexpr std::chrono::seconds kHelperTimeout{60};

// The helper's own budget. Once spent, AuthManager starts nothing new and
// cancels attempts in flight. The gap to kHelperTimeout covers what can't be
// cancelled, plus kTeardownMargin:
//  - face: a camera capture already waiting (kColorCaptureTimeoutMs in
//    face/common/camera_capture.h, static_assert in face_auth.cc).
//  - fingerprint: the fprintd call in flight, then VerifyStop and Release
//    (static_assert in fingerprint_auth.cc).
// So a result reached within the budget is never lost to the kill.
inline constexpr std::chrono::seconds kAuthBudget{40};

// Slack for teardown after the last uncancellable wait.
inline constexpr std::chrono::seconds kTeardownMargin{5};

// After a match, biopass-helper unseals the keyring password only when at
// least this much time is left before kHelperTimeout - kTeardownMargin. A slow
// TPM must never turn a match into a kill.
inline constexpr std::chrono::seconds kKeyringMinBudget{2};
static_assert(kAuthBudget + kKeyringMinBudget + kTeardownMargin < kHelperTimeout);

// D-Bus timeouts for fprintd calls. GDBus defaults to 25 s, which would let a
// wedged fprintd outlast the budget. Setup calls allow D-Bus activation.
// Cleanup calls (VerifyStop, Release) run after a cancel and must be quick.
inline constexpr int kFprintdCallTimeoutMs = 5000;
inline constexpr int kFprintdStopTimeoutMs = 2000;

// Sleeps for `duration`, polling `cancel` (may be null). Returns false if
// `cancel` ended it early.
inline bool sleepUnlessCancelled(std::chrono::milliseconds duration,
                                 const std::atomic<bool>* cancel) {
  using Clock = std::chrono::steady_clock;
  const auto end = Clock::now() + duration;
  for (;;) {
    if (cancel != nullptr && cancel->load()) {
      return false;
    }
    const auto now = Clock::now();
    if (now >= end) {
      return true;
    }
    std::this_thread::sleep_for(
        std::min<Clock::duration>(end - now, std::chrono::milliseconds(20)));
  }
}

}  // namespace biopass
