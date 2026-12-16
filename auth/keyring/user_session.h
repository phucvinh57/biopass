#pragma once

#include <sys/types.h>

#include <chrono>
#include <string_view>

namespace biopass {

bool isRunningGraphicalSession(std::string_view type, std::string_view state);

// Asks logind whether `uid` has a running desktop session. False on any error.
bool hasGraphicalSession(uid_t uid, std::chrono::milliseconds timeout);

// Asks logind whether the session that process `pid` belongs to is remote (ssh).
// False on any error or when the process has no session, so it only ever turns
// a login off.
bool callerSessionIsRemote(pid_t pid, std::chrono::milliseconds timeout);

}  // namespace biopass
