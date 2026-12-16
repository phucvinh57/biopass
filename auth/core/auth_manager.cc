#include "auth_manager.h"

#include <spdlog/spdlog.h>

#include <atomic>
#include <condition_variable>
#include <exception>
#include <mutex>

#include "auth_deadline.h"
#include "status_reporter.h"

namespace biopass {

namespace {

// The destructor swallows exceptions because it may run during unwinding.
class MethodSessionGuard {
 public:
  explicit MethodSessionGuard(IAuthMethod& method) : method_(method) {}
  ~MethodSessionGuard() {
    if (ended_) {
      return;
    }
    try {
      method_.endAuthenticationSession();
    } catch (...) {
      spdlog::error("AuthManager: ending the {} session threw", method_.name());
    }
  }

  void end() {
    ended_ = true;
    method_.endAuthenticationSession();
  }

  MethodSessionGuard(const MethodSessionGuard&) = delete;
  MethodSessionGuard& operator=(const MethodSessionGuard&) = delete;

 private:
  IAuthMethod& method_;
  bool ended_ = false;
};

// Unavailable after the first attempt (camera unplugged mid-scan) is a
// failure, not "nothing ran", but only when a credential was compared. A
// method that never got to match (no face seen) stays "couldn't try".
AuthResult finalResult(AuthResult last, uint32_t attempts, bool attempted_match) {
  if (last == AuthResult::Unavailable && attempts > 1 && attempted_match) {
    return AuthResult::Failure;
  }
  return last;
}

struct MethodRun {
  AuthResult result = AuthResult::Failure;
  std::string reason;
};

class DeadlineWatch {
 public:
  DeadlineWatch(std::chrono::steady_clock::time_point deadline, std::atomic<bool>& cancel) {
    if (deadline == std::chrono::steady_clock::time_point::max()) {
      return;
    }
    thread_ = std::thread([this, deadline, &cancel] {
      std::unique_lock<std::mutex> lock(mutex_);
      if (!stopped_cv_.wait_until(lock, deadline, [this] { return stopped_; })) {
        spdlog::debug("AuthManager: time budget spent, cancelling");
        cancel.store(true);
      }
    });
  }
  ~DeadlineWatch() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stopped_ = true;
    }
    stopped_cv_.notify_all();
    if (thread_.joinable()) {
      thread_.join();
    }
  }

  DeadlineWatch(const DeadlineWatch&) = delete;
  DeadlineWatch& operator=(const DeadlineWatch&) = delete;

 private:
  std::mutex mutex_;
  std::condition_variable stopped_cv_;
  bool stopped_ = false;
  std::thread thread_;
};

AuthResult runAttempts(IAuthMethod& method, const std::string& username, const AuthConfig& config,
                       std::atomic<bool>& cancel) {
  const uint32_t max_attempts = method.getRetries();
  uint32_t attempts = 0;
  AuthResult result = AuthResult::Failure;

  do {
    if (attempts > 0) {
      spdlog::debug("AuthManager: Retrying {} (attempt {}/{})", method.name(), attempts + 1,
                    method.getRetries());
      if (!sleepUnlessCancelled(std::chrono::milliseconds(method.getRetryDelayMs()), &cancel)) {
        break;
      }
    } else if (cancel.load()) {
      break;
    } else {
      spdlog::debug("AuthManager: Trying {} authentication", method.name());
    }

    result = method.authenticate(username, config, &cancel);
    attempts++;
  } while (result == AuthResult::Retry && attempts < max_attempts && !cancel.load());

  return finalResult(result, attempts, method.attemptedMatch());
}

bool isAvailableNoThrow(const IAuthMethod& method) {
  try {
    return method.isAvailable();
  } catch (const std::exception& e) {
    spdlog::error("AuthManager: {} availability check threw: {}", method.name(), e.what());
  } catch (...) {
    spdlog::error("AuthManager: {} availability check threw", method.name());
  }
  return false;
}

// Any exception ends as a Failure, never Success, and must not escape to a
// std::async future or main. `won` is set when a method succeeds, so a cancel
// without it was the time budget.
MethodRun runMethod(IAuthMethod& method, const std::string& username, const AuthConfig& config,
                    std::atomic<bool>& cancel, std::atomic<bool>& won) {
  try {
    MethodSessionGuard session_guard(method);
    method.beginAuthenticationSession();
    AuthResult result = runAttempts(method, username, config, cancel);
    // Sampled once: a later cancel is not the reason the run stopped.
    const bool cancelled = cancel.load();
    if (result == AuthResult::Success) {
      // Stop parallel siblings now. fprintd teardown can take seconds.
      won.store(true);
      cancel.store(true);
    } else if (cancelled && !won.load()) {
      method.onDeadline();
    } else if (!cancelled && result != AuthResult::Unavailable && !method.attemptedMatch()) {
      // Never got as far as a match (no face, camera busy) and nobody cut the
      // run short: the user wasn't tried, so this is not a failed login.
      result = AuthResult::Unavailable;
    }
    session_guard.end();
    return {result, result == AuthResult::Success ? std::string{} : method.failReason()};
  } catch (const std::exception& e) {
    spdlog::error("AuthManager: {} threw, counting it as a failure: {}", method.name(), e.what());
  } catch (...) {
    spdlog::error("AuthManager: {} threw, counting it as a failure", method.name());
  }
  return {};
}

}  // namespace

void AuthManager::addMethod(std::unique_ptr<IAuthMethod> method) {
  this->methods_.push_back(std::move(method));
}

void AuthManager::setMode(ExecutionMode mode) { this->mode_ = mode; }
void AuthManager::setConfig(const AuthConfig& config) { this->config_ = config; }
void AuthManager::setDeadline(std::chrono::steady_clock::time_point deadline) {
  this->deadline_ = deadline;
}

AuthOutcome AuthManager::authenticate(const std::string& username) {
  if (this->methods_.empty()) {
    spdlog::error("AuthManager: No authentication methods configured");
    return AuthOutcome::Ignore;
  }

  if (this->config_.debug) {
    spdlog::set_level(spdlog::level::debug);
  } else {
    spdlog::set_level(spdlog::level::off);
  }

  this->fail_reason_.clear();
  std::atomic<bool> cancel{false};
  std::atomic<bool> won{false};
  DeadlineWatch watch(this->deadline_, cancel);

  switch (this->mode_) {
    case ExecutionMode::Sequential:
      return this->runSequential(username, cancel, won);
    case ExecutionMode::Parallel:
      return this->runParallel(username, cancel, won);
    default:
      return AuthOutcome::Failure;
  }
}

AuthOutcome AuthManager::runSequential(const std::string& username, std::atomic<bool>& cancel,
                                       std::atomic<bool>& won) {
  bool any_attempted = false;

  for (auto& method : this->methods_) {
    if (cancel.load()) {
      spdlog::debug("AuthManager: time budget spent, not starting {}", method->name());
      break;
    }
    if (!isAvailableNoThrow(*method)) {
      spdlog::debug("AuthManager: {} is not available, skipping", method->name());
      continue;
    }

    resetScanStart();
    const MethodRun run = runMethod(*method, username, this->config_, cancel, won);
    if (this->fail_reason_.empty()) {
      this->fail_reason_ = run.reason;
    }

    switch (run.result) {
      case AuthResult::Success:
        spdlog::debug("AuthManager: {} authentication succeeded", method->name());
        return AuthOutcome::Success;
      case AuthResult::Unavailable:
        spdlog::debug("AuthManager: {} is unavailable, skipping", method->name());
        break;
      case AuthResult::Failure:
        any_attempted = true;
        spdlog::debug("AuthManager: {} authentication failed, trying next", method->name());
        break;
      case AuthResult::Retry:
        any_attempted = true;
        spdlog::debug("AuthManager: {} requested retry but max retries exceeded", method->name());
        break;
    }
  }

  if (!any_attempted) {
    spdlog::debug("AuthManager: No methods were able to run for this user, skipping module");
    return AuthOutcome::Ignore;
  }

  spdlog::error("AuthManager: All authentication methods failed");
  return AuthOutcome::Failure;
}

AuthOutcome AuthManager::runParallel(const std::string& username, std::atomic<bool>& cancel,
                                     std::atomic<bool>& won) {
  std::vector<std::future<MethodRun>> futures;

  for (auto& method : this->methods_) {
    if (!isAvailableNoThrow(*method)) {
      spdlog::debug("AuthManager: {} is not available, skipping", method->name());
      continue;
    }

    futures.push_back(std::async(
        std::launch::async, [&method, &username, &config = this->config_, &cancel, &won]() {
          const MethodRun run = runMethod(*method, username, config, cancel, won);
          if (run.result == AuthResult::Success) {
            spdlog::debug("AuthManager: {} authentication succeeded (parallel)", method->name());
          }
          return run;
        }));
  }

  bool any_success = false;
  bool any_attempted = false;
  for (auto& future : futures) {
    const MethodRun run = future.get();
    const AuthResult result = run.result;
    if (this->fail_reason_.empty()) {
      this->fail_reason_ = run.reason;
    }
    if (result == AuthResult::Success) {
      any_success = true;
    } else if (result != AuthResult::Unavailable) {
      any_attempted = true;
    }
  }

  if (any_success) {
    return AuthOutcome::Success;
  }

  if (!any_attempted) {
    spdlog::debug("AuthManager: All parallel methods became unavailable, skipping module");
    return AuthOutcome::Ignore;
  }

  spdlog::error("AuthManager: All parallel authentication methods failed");
  return AuthOutcome::Failure;
}

}  // namespace biopass
