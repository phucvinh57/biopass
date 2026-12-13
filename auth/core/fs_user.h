#pragma once

#include <sys/types.h>

#include <string>

namespace biopass {

// Runs this thread's filesystem calls as another user (setfsuid/setfsgid)
// until the guard is destroyed. Moving the fsuid away from 0 drops
// CAP_DAC_OVERRIDE, CAP_CHOWN and the other file capabilities from the
// thread, so every path component is checked with the user's permissions. A
// symlink the user planted can then only reach files the user could already
// write. New files are owned by the user.
//
// No-op (and ok()) when the process isn't root. Per-thread, so it is safe
// alongside parallel auth methods.
class ScopedFsUser {
 public:
  ScopedFsUser(uid_t uid, gid_t gid);
  // Resolves the user with resolveUser(). ok() is false if the user is
  // unknown.
  explicit ScopedFsUser(const std::string& username);
  ~ScopedFsUser();

  ScopedFsUser(const ScopedFsUser&) = delete;
  ScopedFsUser& operator=(const ScopedFsUser&) = delete;

  // True when filesystem calls run as the user (or we aren't root).
  // Callers must not write when this is false.
  bool ok() const { return ok_; }

 private:
  void enter(uid_t uid, gid_t gid);

  bool ok_ = false;
  bool switched_ = false;
  uid_t prev_uid_ = 0;
  gid_t prev_gid_ = 0;
};

}  // namespace biopass
