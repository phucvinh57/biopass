#pragma once

#include <sys/types.h>

#include <chrono>
#include <string_view>

namespace biopass {

// True for a logind session that is graphical and not closing.
bool isRunningGraphicalSession(std::string_view type, std::string_view state);

// Asks logind whether `uid` has a running desktop session. False on any error.
bool hasGraphicalSession(uid_t uid, std::chrono::milliseconds timeout);

}  // namespace biopass
