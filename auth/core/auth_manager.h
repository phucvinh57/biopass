#pragma once

#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "auth_method.h"
#include "helper_exit.h"

namespace biopass {

enum class ExecutionMode { Sequential, Parallel };

class AuthManager {
 public:
  AuthManager() = default;
  ~AuthManager() = default;

  AuthManager(const AuthManager&) = delete;
  AuthManager& operator=(const AuthManager&) = delete;
  AuthManager(AuthManager&&) = default;
  AuthManager& operator=(AuthManager&&) = default;

  void addMethod(std::unique_ptr<IAuthMethod> method);
  void setMode(ExecutionMode mode);
  void setConfig(const AuthConfig& config);
  void setDeadline(std::chrono::steady_clock::time_point deadline);
  AuthOutcome authenticate(const std::string& username);

  // Reason code of the first method that did not succeed in the last
  // authenticate() (IAuthMethod::failReason()), or empty. Meaningful for
  // Failure and Ignore outcomes.
  const std::string& failReason() const { return fail_reason_; }

 private:
  AuthOutcome runSequential(const std::string& username, std::atomic<bool>& cancel,
                            std::atomic<bool>& won);
  AuthOutcome runParallel(const std::string& username, std::atomic<bool>& cancel,
                          std::atomic<bool>& won);

  std::vector<std::unique_ptr<IAuthMethod>> methods_;
  ExecutionMode mode_ = ExecutionMode::Parallel;
  AuthConfig config_;
  std::string fail_reason_;
  std::chrono::steady_clock::time_point deadline_ = std::chrono::steady_clock::time_point::max();
};

}  // namespace biopass
