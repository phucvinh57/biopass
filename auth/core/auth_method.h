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
  virtual AuthResult authenticate(const std::string& username, const AuthConfig& config,
                                  std::atomic<bool>* cancelSignal = nullptr) = 0;
};

}  // namespace biopass
