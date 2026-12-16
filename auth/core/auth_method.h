#pragma once

#include <atomic>
#include <cstdint>
#include <string>

namespace biopass {

enum class AuthResult { Success, Failure, Retry, Unavailable };

struct AuthConfig {
  bool debug = false;
};

struct IAuthMethod {
  virtual ~IAuthMethod() = default;
  virtual std::string name() const = 0;
  virtual bool isAvailable() const = 0;
  virtual uint32_t getRetries() const = 0;
  virtual uint32_t getRetryDelayMs() const = 0;
  virtual void beginAuthenticationSession() {}
  virtual void endAuthenticationSession() {}
  // Called by AuthManager before the session ends when the time budget (not a
  // sibling's success) cancelled the run.
  virtual void onDeadline() {}
  // False when the method never got as far as comparing a credential (no face
  // seen, camera busy): "couldn't try", not a failed login. Read before
  // endAuthenticationSession(). A run that is not cancelled and never matched
  // counts as Unavailable (PAM_IGNORE). Default true: fail closed.
  virtual bool attemptedMatch() const { return true; }
  // Short machine-readable reason of the last failed session (empty if none or
  // unknown). Valid after endAuthenticationSession().
  virtual std::string failReason() const { return {}; }
  virtual AuthResult authenticate(const std::string& username, const AuthConfig& config,
                                  std::atomic<bool>* cancelSignal = nullptr) = 0;
};

}  // namespace biopass
