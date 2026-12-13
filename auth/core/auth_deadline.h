#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>

namespace biopass {

// The PAM module SIGKILLs biopass-helper after this.
inline constexpr std::chrono::seconds kHelperTimeout{60};

// The gap to kHelperTimeout covers what can't be cancelled, so a result
// reached within the budget is never lost to the kill:
//  - face: a capture already waiting (static_assert in face_auth.cc).
//  - fingerprint: the fprintd call in flight, then VerifyStop and Release
//    (static_assert in fingerprint_auth.cc).
inline constexpr std::chrono::seconds kAuthBudget{40};

inline constexpr std::chrono::seconds kTeardownMargin{5};

// The keyring password is unsealed only with this much time left. A slow TPM
// must never turn a match into a kill.
inline constexpr std::chrono::seconds kKeyringMinBudget{2};
static_assert(kAuthBudget + kKeyringMinBudget + kTeardownMargin < kHelperTimeout);

// GDBus defaults to 25 s, which would let a wedged fprintd outlast the budget.
inline constexpr int kFprintdCallTimeoutMs = 5000;
inline constexpr int kFprintdStopTimeoutMs = 2000;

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
