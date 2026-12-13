#pragma once

#include <chrono>
#include <optional>
#include <string>
#include <string_view>

#include "auth_method.h"

namespace biopass {

std::optional<AuthResult> mapVerifyStatus(const std::string& status, bool done);

// Takes a string_view so the signal handler doesn't allocate.
std::optional<bool> mapEnrollStatus(std::string_view status, bool done);

inline constexpr std::chrono::seconds kEnrollIdleTimeout{60};
inline constexpr std::chrono::seconds kEnrollMaxDuration{300};

bool enrollWaitExpired(std::chrono::steady_clock::duration since_start,
                       std::chrono::steady_clock::duration since_status);

// fprintd answers an empty list with this D-Bus error. Any other error,
// including a local one with no remote name, is a real failure.
bool isNoEnrolledPrints(std::string_view remote_error);

// Anything not from fprintd's resolved unique bus name with an "(sb)" payload
// is ignored.
bool acceptVerifyStatus(const char* sender, const std::string& expected_owner, bool params_type_ok);

bool fprintdOwnerLost(const std::string& new_owner, const std::string& expected_owner);

}  // namespace biopass
