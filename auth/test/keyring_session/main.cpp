// Checks which logind sessions count as a running desktop session
// (keyring/user_session.h), where biopass-helper skips the keyring unlock.

#include <cstdio>
#include <string>

#include "user_session.h"

namespace {

int g_failures = 0;

void expect(bool cond, const std::string& what) {
  std::printf("[%s] %s\n", cond ? "PASS" : "FAIL", what.c_str());
  if (!cond) {
    g_failures++;
  }
}

}  // namespace

int main() {
  for (const char* type : {"x11", "wayland", "mir"}) {
    for (const char* state : {"online", "active"}) {
      expect(biopass::isRunningGraphicalSession(type, state),
             std::string(type) + "/" + state + " is running");
    }
    expect(!biopass::isRunningGraphicalSession(type, "closing"),
           std::string(type) + "/closing is not");
  }
  for (const char* type : {"tty", "unspecified", "web", "", "Wayland"}) {
    expect(!biopass::isRunningGraphicalSession(type, "active"),
           std::string("'") + type + "' is not graphical");
  }
  expect(!biopass::isRunningGraphicalSession("wayland", ""), "empty state is not running");
  if (g_failures != 0) {
    std::printf("%d FAILED\n", g_failures);
    return 1;
  }
  std::printf("ALL PASS\n");
  return 0;
}
