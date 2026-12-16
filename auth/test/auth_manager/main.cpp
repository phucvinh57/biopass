#include <fcntl.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "auth_manager.h"
#include "status_reporter.h"

namespace {

using biopass::AuthManager;
using biopass::AuthResult;
using biopass::ExecutionMode;
using biopass::IAuthMethod;
using Outcome = biopass::AuthOutcome;

int g_failures = 0;

void expect(bool cond, const std::string& what) {
  std::printf("[%s] %s\n", cond ? "PASS" : "FAIL", what.c_str());
  if (!cond) {
    g_failures++;
  }
}

struct Calls {
  int authenticate = 0;
  int begin = 0;
  int end = 0;
  int deadline = 0;
  std::chrono::steady_clock::time_point attempt_done;
  std::chrono::steady_clock::time_point end_done;
};

struct Spec {
  std::vector<AuthResult> results;
  bool available = true;
  uint32_t retries = 1;
  uint32_t retry_delay_ms = 0;
  // Ends early as Failure once cancelled, like fprintd's verify.
  uint32_t attempt_ms = 0;
  enum class Throw { None, Available, Begin, Attempt, End } throw_at = Throw::None;
  bool throw_non_std = false;
  uint32_t end_ms = 0;
  std::string prompt;
  // False: the method never got as far as comparing a credential (no face seen).
  bool attempted = true;
  std::string reason;
};

struct NotAnException {};

void maybeThrow(const Spec& spec, Spec::Throw at) {
  if (spec.throw_at != at) {
    return;
  }
  if (spec.throw_non_std) {
    throw NotAnException{};
  }
  throw std::runtime_error("fake method blew up");
}

class FakeMethod : public IAuthMethod {
 public:
  FakeMethod(Spec spec, Calls* calls) : spec_(std::move(spec)), calls_(calls) {}

  std::string name() const override { return "fake"; }
  bool isAvailable() const override {
    maybeThrow(spec_, Spec::Throw::Available);
    return spec_.available;
  }
  uint32_t getRetries() const override { return spec_.retries; }
  uint32_t getRetryDelayMs() const override { return spec_.retry_delay_ms; }
  void beginAuthenticationSession() override {
    calls_->begin++;
    maybeThrow(spec_, Spec::Throw::Begin);
  }
  void endAuthenticationSession() override {
    calls_->end++;
    std::this_thread::sleep_for(std::chrono::milliseconds(spec_.end_ms));
    calls_->end_done = std::chrono::steady_clock::now();
    maybeThrow(spec_, Spec::Throw::End);
  }
  void onDeadline() override { calls_->deadline++; }
  bool attemptedMatch() const override { return spec_.attempted; }
  std::string failReason() const override { return spec_.reason; }
  AuthResult authenticate(const std::string&, const biopass::AuthConfig&,
                          std::atomic<bool>* cancel) override {
    size_t i = static_cast<size_t>(calls_->authenticate++);
    if (!spec_.prompt.empty()) {
      biopass::reportScanStart(spec_.prompt);
    }
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(spec_.attempt_ms);
    while (std::chrono::steady_clock::now() < end) {
      if (cancel != nullptr && cancel->load()) {
        calls_->attempt_done = std::chrono::steady_clock::now();
        return AuthResult::Failure;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    calls_->attempt_done = std::chrono::steady_clock::now();
    maybeThrow(spec_, Spec::Throw::Attempt);
    return spec_.results[i < spec_.results.size() ? i : spec_.results.size() - 1];
  }

 private:
  Spec spec_;
  Calls* calls_;
};

void setUp(AuthManager& manager, ExecutionMode mode, const std::vector<Spec>& specs,
           std::vector<Calls>& calls) {
  calls.assign(specs.size(), Calls{});
  manager.setMode(mode);
  for (size_t i = 0; i < specs.size(); ++i) {
    manager.addMethod(std::make_unique<FakeMethod>(specs[i], &calls[i]));
  }
}

Outcome run(ExecutionMode mode, const std::vector<Spec>& specs,
            std::vector<Calls>* calls = nullptr) {
  std::vector<Calls> local;
  AuthManager manager;
  setUp(manager, mode, specs, calls ? *calls : local);
  return manager.authenticate("someone");
}

long long msSince(std::chrono::steady_clock::time_point start) {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
                                                               start)
      .count();
}

constexpr long long kQuickMs = 1000;
const Spec kSlowRetrier{{AuthResult::Retry}, true, 1000, 5000};
const Spec kSlowAttempt{{AuthResult::Failure}, true, 1, 0, 5000};

void checkTiming() {
  {
    const Spec quick_ok{{AuthResult::Success}, true, 1, 0, 50};
    auto start = std::chrono::steady_clock::now();
    Outcome rc = run(ExecutionMode::Parallel, {kSlowRetrier, quick_ok});
    long long took = msSince(start);
    expect(rc == Outcome::Success, "parallel: success beside a retry sleep -> success");
    expect(took < kQuickMs, "parallel: success not held by a sibling's retry sleep (" +
                                std::to_string(took) + " ms)");

    start = std::chrono::steady_clock::now();
    rc = run(ExecutionMode::Parallel, {kSlowAttempt, quick_ok});
    took = msSince(start);
    expect(rc == Outcome::Success, "parallel: success beside a long attempt -> success");
    expect(took < kQuickMs, "parallel: success not held by a sibling's long attempt (" +
                                std::to_string(took) + " ms)");
  }

  const Spec busy_retrier{{AuthResult::Retry}, true, 1000, 50};
  const Spec ok{{AuthResult::Success}};
  for (ExecutionMode mode : {ExecutionMode::Sequential, ExecutionMode::Parallel}) {
    const std::string label = mode == ExecutionMode::Sequential ? "sequential" : "parallel";
    struct Case {
      std::vector<Spec> specs;
      Outcome want;
      const char* what;
    };
    const std::vector<Case> cases = {
        {{busy_retrier}, Outcome::Failure, "budget stops retries"},
        {{kSlowRetrier}, Outcome::Failure, "budget cuts a retry sleep"},
        {{kSlowAttempt}, Outcome::Failure, "budget cancels an attempt in flight"},
        {{ok}, Outcome::Success, "success within budget -> success"},
    };
    for (const Case& c : cases) {
      std::vector<Calls> calls;
      AuthManager manager;
      setUp(manager, mode, c.specs, calls);
      const auto start = std::chrono::steady_clock::now();
      manager.setDeadline(start + std::chrono::milliseconds(300));
      Outcome rc = manager.authenticate("someone");
      long long took = msSince(start);
      expect(rc == c.want, label + ": " + c.what);
      expect(took < kQuickMs,
             label + ": " + c.what + ", within budget (" + std::to_string(took) + " ms)");
    }
  }

  {
    // Parallel: the winner cancels its siblings before its own (slow)
    // teardown, so face stops capturing as soon as fingerprint matches.
    Spec slow_end_ok{{AuthResult::Success}};
    slow_end_ok.end_ms = 300;
    std::vector<Calls> calls;
    Outcome rc = run(ExecutionMode::Parallel, {slow_end_ok, kSlowAttempt}, &calls);
    expect(rc == Outcome::Success, "parallel: winner with a slow teardown -> success");
    expect(calls[1].attempt_done < calls[0].end_done,
           "parallel: sibling cancelled before the winner's teardown ends");
  }

  {
    std::vector<Calls> calls;
    AuthManager manager;
    setUp(manager, ExecutionMode::Sequential, {kSlowAttempt, ok}, calls);
    manager.setDeadline(std::chrono::steady_clock::now() + std::chrono::milliseconds(300));
    Outcome rc = manager.authenticate("someone");
    expect(rc == Outcome::Failure && calls[1].authenticate == 0,
           "sequential: no method starts after the budget");
  }
}

void checkMode(ExecutionMode mode, const char* label) {
  auto name = [label](const char* what) { return std::string(label) + ": " + what; };
  const Spec ok{{AuthResult::Success}};
  const Spec fail{{AuthResult::Failure}};
  const Spec gone{{AuthResult::Unavailable}};
  const Spec refused{{AuthResult::Success}, false};

  expect(run(mode, {}) == Outcome::Ignore, name("no methods -> ignore"));
  expect(run(mode, {ok}) == Outcome::Success, name("success -> success"));
  expect(run(mode, {fail}) == Outcome::Failure, name("failure -> failure"));
  expect(run(mode, {refused}) == Outcome::Ignore, name("method not available -> ignore"));
  expect(run(mode, {gone, gone}) == Outcome::Ignore, name("all methods unavailable -> ignore"));
  expect(run(mode, {refused, gone}) == Outcome::Ignore,
         name("not available + unavailable -> ignore"));
  expect(run(mode, {gone, fail}) == Outcome::Failure, name("unavailable + failure -> failure"));
  expect(run(mode, {fail, gone}) == Outcome::Failure, name("failure + unavailable -> failure"));
  expect(run(mode, {fail, ok}) == Outcome::Success, name("failure + success -> success"));
  expect(run(mode, {gone, ok}) == Outcome::Success, name("unavailable + success -> success"));
  expect(run(mode, {refused, ok}) == Outcome::Success, name("not available + success -> success"));

  std::vector<Calls> calls;
  expect(run(mode, {Spec{{AuthResult::Retry}, true, 3}}, &calls) == Outcome::Failure,
         name("retries exhausted -> failure"));
  expect(calls[0].authenticate == 3, name("retry count honoured"));

  expect(run(mode, {Spec{{AuthResult::Retry, AuthResult::Success}, true, 3}}) == Outcome::Success,
         name("retry then success -> success"));

  // A method that started scanning was tried, even if it then went away
  // (e.g. camera unplugged mid-attempt).
  expect(
      run(mode, {Spec{{AuthResult::Retry, AuthResult::Unavailable}, true, 3}}) == Outcome::Failure,
      name("retry then unavailable -> failure"));
  expect(run(mode, {gone, Spec{{AuthResult::Retry, AuthResult::Unavailable}, true, 3}}) ==
             Outcome::Failure,
         name("unavailable + retry then unavailable -> failure"));

  run(mode, {fail, refused, ok}, &calls);
  expect(calls[0].begin == 1 && calls[0].end == 1 && calls[2].begin == 1 && calls[2].end == 1,
         name("sessions begin and end once per tried method"));
  expect(calls[1].begin == 0 && calls[1].authenticate == 0,
         name("not-available method is never started"));
}

// "Couldn't try" (no face, camera busy) is not a failed login, but only while
// nothing cut the run short and only for methods that never matched.
void checkCouldntTry(ExecutionMode mode, const char* label) {
  auto name = [label](const std::string& what) { return std::string(label) + ": " + what; };
  auto untried = [](std::vector<AuthResult> results, uint32_t retries = 1) {
    Spec spec{std::move(results), true, retries};
    spec.attempted = false;
    return spec;
  };
  const Spec ok{{AuthResult::Success}};
  const Spec fail{{AuthResult::Failure}};

  std::vector<Calls> calls;
  expect(run(mode, {untried({AuthResult::Failure})}) == Outcome::Ignore,
         name("never matched, failure -> ignore"));
  expect(run(mode, {untried({AuthResult::Retry}, 3)}, &calls) == Outcome::Ignore,
         name("retry loop that never matched -> ignore"));
  expect(calls[0].authenticate == 3 && calls[0].deadline == 0,
         name("retry loop that never matched still uses every retry"));
  expect(run(mode, {untried({AuthResult::Retry, AuthResult::Unavailable}, 3)}) == Outcome::Ignore,
         name("never matched, retry then unavailable -> ignore"));
  expect(run(mode, {untried({AuthResult::Unavailable})}) == Outcome::Ignore,
         name("never matched, unavailable -> ignore"));

  expect(run(mode, {Spec{{AuthResult::Retry}, true, 3}}) == Outcome::Failure,
         name("matched, retries exhausted -> failure"));
  expect(run(mode, {Spec{{AuthResult::Retry, AuthResult::Failure}, true, 3}}) == Outcome::Failure,
         name("matched, then failure -> failure"));

  expect(run(mode, {untried({AuthResult::Failure}), fail}) == Outcome::Failure,
         name("never matched + a method that failed a match -> failure"));
  expect(run(mode, {fail, untried({AuthResult::Failure})}) == Outcome::Failure,
         name("a method that failed a match + never matched -> failure"));
  expect(run(mode, {untried({AuthResult::Failure}), ok}) == Outcome::Success,
         name("never matched + success -> success"));
  expect(run(mode, {untried({AuthResult::Failure}), untried({AuthResult::Retry}, 2)}) ==
             Outcome::Ignore,
         name("two methods that never matched -> ignore"));

  if (mode == ExecutionMode::Parallel) {
    // A winner stops its sibling: that is not the time budget and not a failure to report.
    Spec slow = untried({AuthResult::Failure});
    slow.attempt_ms = 5000;
    const Spec quick_ok{{AuthResult::Success}, true, 1, 0, 50};
    Outcome rc = run(mode, {slow, quick_ok}, &calls);
    expect(rc == Outcome::Success, name("success beside a method that never matched"));
    expect(calls[0].deadline == 0, name("a sibling's success is not reported as the deadline"));
  }

  {
    Spec reasoned = untried({AuthResult::Failure});
    reasoned.reason = "no_face";
    AuthManager manager;
    setUp(manager, mode, {reasoned}, calls);
    expect(manager.authenticate("someone") == Outcome::Ignore && manager.failReason() == "no_face",
           name("the method's reason is surfaced"));
    Spec reasoned_ok = ok;
    reasoned_ok.reason = "stale";
    AuthManager winner;
    setUp(winner, mode, {reasoned_ok}, calls);
    expect(winner.authenticate("someone") == Outcome::Success && winner.failReason().empty(),
           name("no reason after a success"));
  }

  // The budget cut the run: fail closed, whatever the method saw.
  Spec slow_untried = untried({AuthResult::Failure});
  slow_untried.attempt_ms = 5000;
  Spec retrying_untried = untried({AuthResult::Retry}, 1000);
  retrying_untried.retry_delay_ms = 50;
  Spec sleeping_untried = untried({AuthResult::Retry}, 1000);
  sleeping_untried.retry_delay_ms = 5000;
  struct Case {
    Spec spec;
    const char* what;
  };
  const std::vector<Case> cases = {
      {slow_untried, "deadline cancels an attempt that never matched"},
      {retrying_untried, "deadline stops a retry loop that never matched"},
      {sleeping_untried, "deadline cuts the retry sleep of a method that never matched"},
  };
  for (const Case& c : cases) {
    AuthManager manager;
    setUp(manager, mode, {c.spec}, calls);
    const auto start = std::chrono::steady_clock::now();
    manager.setDeadline(start + std::chrono::milliseconds(300));
    expect(manager.authenticate("someone") == Outcome::Failure, name(c.what) + " -> failure");
    expect(calls[0].deadline == 1, name(c.what) + ": method told about the deadline");
  }

  {
    // The deadline passed before the method could start.
    AuthManager manager;
    setUp(manager, mode, {untried({AuthResult::Failure}), fail}, calls);
    manager.setDeadline(std::chrono::steady_clock::now() - std::chrono::milliseconds(1));
    expect(manager.authenticate("someone") != Outcome::Success,
           name("expired budget is no success"));
  }
}

void checkExceptions(ExecutionMode mode, const char* label) {
  auto name = [label](const std::string& what) { return std::string(label) + ": " + what; };
  const Spec ok{{AuthResult::Success}};
  for (bool non_std : {false, true}) {
    const std::string kind = non_std ? "non-std throw" : "std::exception";
    auto throwing = [non_std](Spec::Throw at, AuthResult result = AuthResult::Success) {
      Spec spec{{result}, true, 3};
      spec.throw_at = at;
      spec.throw_non_std = non_std;
      return spec;
    };
    const Spec attempt_throws = throwing(Spec::Throw::Attempt);

    std::vector<Calls> calls;
    expect(run(mode, {attempt_throws}, &calls) == Outcome::Failure,
           name(kind + " in attempt -> failure"));
    expect(calls[0].authenticate == 1, name(kind + " in attempt is not retried"));
    expect(calls[0].begin == 1 && calls[0].end == 1, name(kind + " in attempt ends the session"));

    expect(run(mode, {attempt_throws, ok}) == Outcome::Success,
           name(kind + " in attempt + success -> success"));
    expect(run(mode, {ok, attempt_throws}) == Outcome::Success,
           name("success + " + kind + " in attempt -> success"));

    // Slow sibling: in parallel mode it is still running when the other one throws.
    const Spec slow_ok{{AuthResult::Success}, true, 1, 0, 100};
    expect(run(mode, {attempt_throws, slow_ok}) == Outcome::Success,
           name(kind + " in attempt + slower success -> success"));

    expect(run(mode, {throwing(Spec::Throw::Begin)}, &calls) == Outcome::Failure,
           name(kind + " in session begin -> failure"));
    expect(calls[0].authenticate == 0 && calls[0].end == 1,
           name(kind + " in session begin: no attempt, session ended"));

    expect(run(mode, {throwing(Spec::Throw::End, AuthResult::Failure)}) == Outcome::Failure,
           name(kind + " in session end after failure -> failure"));
    expect(run(mode, {throwing(Spec::Throw::End)}) == Outcome::Failure,
           name(kind + " in session end after success -> failure"));

    expect(run(mode, {throwing(Spec::Throw::Available)}) == Outcome::Ignore,
           name(kind + " in availability check -> ignore"));
    expect(run(mode, {throwing(Spec::Throw::Available), ok}) == Outcome::Success,
           name(kind + " in availability check + success -> success"));
  }
}

std::string promptsOf(ExecutionMode mode, const std::vector<Spec>& specs) {
  int fds[2];
  if (pipe(fds) != 0) {
    return "pipe failed";
  }
  fcntl(fds[0], F_SETFL, O_NONBLOCK);
  biopass::resetScanStart();
  biopass::setStatusFd(fds[1]);
  run(mode, specs);
  biopass::setStatusFd(-1);
  std::string out;
  char buf[256];
  ssize_t n;
  while ((n = read(fds[0], buf, sizeof(buf))) > 0) {
    out.append(buf, static_cast<size_t>(n));
  }
  close(fds[0]);
  return out;
}

void checkScanPrompts() {
  Spec a{{AuthResult::Failure}};
  a.prompt = "A";
  Spec b{{AuthResult::Failure}};
  b.prompt = "B";
  expect(promptsOf(ExecutionMode::Sequential, {a, b}) == "INFO A\nINFO B\n",
         "sequential: each method sends its prompt");

  Spec retrying{{AuthResult::Retry, AuthResult::Failure}, true, 2};
  retrying.prompt = "A";
  expect(promptsOf(ExecutionMode::Sequential, {retrying}) == "INFO A\n",
         "sequential: a retrying method prompts once");

  a.attempt_ms = 50;
  b.attempt_ms = 50;
  const std::string parallel = promptsOf(ExecutionMode::Parallel, {a, b});
  expect(parallel == "INFO A\n" || parallel == "INFO B\n", "parallel: one prompt for the run");
}

void checkStatusChannel() {
  int fds[2];
  if (pipe(fds) != 0) {
    expect(false, "status channel: pipe");
    return;
  }
  fcntl(fds[0], F_SETFL, O_NONBLOCK);
  biopass::resetErrorReported();
  expect(!biopass::errorReported(), "status: no error reported at first");
  biopass::setStatusFd(fds[1]);
  biopass::reportInfo("hi");
  expect(!biopass::errorReported(), "status: INFO is not an error");
  biopass::reportResult("no_face");
  biopass::reportResult("a\nINFO forged");
  biopass::reportError("bad");
  expect(biopass::errorReported(), "status: ERROR sets errorReported");
  biopass::resetScanStart();
  expect(biopass::errorReported(), "status: a new scan keeps errorReported");
  biopass::resetErrorReported();
  expect(!biopass::errorReported(), "status: resetErrorReported clears it");
  biopass::setStatusFd(-1);
  std::string out;
  char buf[256];
  ssize_t n;
  while ((n = read(fds[0], buf, sizeof(buf))) > 0) {
    out.append(buf, static_cast<size_t>(n));
  }
  close(fds[0]);
  expect(out == "INFO hi\nRESULT no_face\nRESULT a INFO forged\nERROR bad\n",
         "status: RESULT line, newlines flattened (got '" + out + "')");
}

}  // namespace

int main() {
  checkMode(ExecutionMode::Sequential, "sequential");
  checkMode(ExecutionMode::Parallel, "parallel");
  checkCouldntTry(ExecutionMode::Sequential, "sequential");
  checkCouldntTry(ExecutionMode::Parallel, "parallel");
  checkExceptions(ExecutionMode::Sequential, "sequential");
  checkExceptions(ExecutionMode::Parallel, "parallel");

  std::vector<Calls> calls;
  run(ExecutionMode::Sequential, {Spec{{AuthResult::Success}}, Spec{{AuthResult::Success}}},
      &calls);
  expect(calls[1].authenticate == 0, "sequential: stops after the first success");

  checkTiming();
  checkScanPrompts();
  checkStatusChannel();

  if (g_failures != 0) {
    std::printf("%d FAILED\n", g_failures);
    return 1;
  }
  std::printf("ALL PASS\n");
  return 0;
}
