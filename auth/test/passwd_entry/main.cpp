// passwdByUid and passwdByName against the accounts every system has: root
// and whoever runs the test. Each result is compared with getpwuid/getpwnam.
#include <pwd.h>
#include <unistd.h>

#include <cstdio>
#include <optional>
#include <string>

#include "passwd_entry.h"

namespace {

int g_failures = 0;

void check(bool ok, const char* what) {
  std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", what);
  if (!ok) {
    ++g_failures;
  }
}

bool same(const std::optional<biopass::PasswdEntry>& entry, const struct passwd* pw) {
  if (pw == nullptr) {
    return !entry.has_value();
  }
  return entry && entry->name == pw->pw_name && entry->uid == pw->pw_uid &&
         entry->gid == pw->pw_gid && entry->home == pw->pw_dir;
}

// A uid with no account, found by asking the system.
std::optional<uid_t> unusedUid() {
  for (uid_t uid = 61000; uid < 61100; ++uid) {
    if (getpwuid(uid) == nullptr) {
      return uid;
    }
  }
  return std::nullopt;
}

}  // namespace

int main() {
  check(same(biopass::passwdByUid(0), getpwuid(0)), "root by uid");
  const std::optional<biopass::PasswdEntry> root = biopass::passwdByName("root");
  check(root && root->uid == 0, "root by name");

  const struct passwd* me = getpwuid(getuid());
  if (me != nullptr) {
    const std::string name = me->pw_name;
    check(same(biopass::passwdByUid(getuid()), getpwuid(getuid())), "this user by uid");
    check(same(biopass::passwdByName(name.c_str()), getpwnam(name.c_str())), "this user by name");
  }

  check(!biopass::passwdByName("biopass-no-such-user"), "unknown name gives nothing");
  check(!biopass::passwdByName(""), "empty name gives nothing");
  if (const std::optional<uid_t> uid = unusedUid()) {
    check(!biopass::passwdByUid(*uid), "unknown uid gives nothing");
  }
  return g_failures == 0 ? 0 : 1;
}
