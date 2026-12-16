#pragma once

#include <cctype>
#include <cstddef>
#include <string>
#include <string_view>

namespace biopass {

namespace detail {

inline bool equalsIgnoreCase(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) {
    return false;
  }
  for (size_t i = 0; i < a.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(a[i])) !=
        std::tolower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return true;
}

}  // namespace detail

// Whether PAM_RHOST names another machine, so the camera in front of this one
// proves nothing about who is typing. Unset and empty mean a local login.
// sudo sets PAM_RHOST to the local hostname (its pam_rhost option), which is
// local too.
inline bool isRemoteHost(const char* rhost, const std::string& local_hostname) {
  if (rhost == nullptr || rhost[0] == '\0') {
    return false;
  }
  const std::string_view host(rhost);
  for (const std::string_view local :
       {std::string_view("localhost"), std::string_view("localhost.localdomain"),
        std::string_view("127.0.0.1"), std::string_view("::1")}) {
    if (detail::equalsIgnoreCase(host, local)) {
      return false;
    }
  }
  return local_hostname.empty() || !detail::equalsIgnoreCase(host, local_hostname);
}

}  // namespace biopass
