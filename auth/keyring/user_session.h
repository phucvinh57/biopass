#pragma once

#include <sys/types.h>

#include <chrono>
#include <string_view>

namespace biopass {

// Whether a logind session of this Type and State is a running desktop
// session: x11, wayland or mir, and online or active (not closing).
bool isRunningGraphicalSession(std::string_view type, std::string_view state);

// Asks logind (D-Bus, system bus) whether `uid` already has a running desktop
// session. Then the keyring was unlocked at login, and a lock screen unlock
// doesn't need the saved password again. False on any error or timeout, so
// the caller falls back to unlocking.
bool hasGraphicalSession(uid_t uid, std::chrono::milliseconds timeout);

}  // namespace biopass
