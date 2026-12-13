#pragma once

#include <sys/types.h>

#include <string>

namespace biopass {

// Runs this thread's filesystem calls as another user (setfsuid/setfsgid).
// Moving the fsuid away from 0 drops CAP_DAC_OVERRIDE and the other file
// capabilities, so a symlink the user planted can only reach files the user
// could already write. No-op when the process isn't root.
class ScopedFsUser {
 public:
  ScopedFsUser(uid_t uid, gid_t gid);
  explicit ScopedFsUser(const std::string& username);
  ~ScopedFsUser();

  ScopedFsUser(const ScopedFsUser&) = delete;
  ScopedFsUser& operator=(const ScopedFsUser&) = delete;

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
