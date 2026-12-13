#pragma once

#include <memory>
#include <utility>

namespace biopass {

// Kept for its owner's lifetime. A load that fails (nullptr or throws) keeps
// nothing, so the next get() loads again. Not thread-safe.
template <typename Engine>
class SessionEngine {
 public:
  template <typename Load>
  Engine* get(Load&& load) {
    if (!engine_) {
      engine_ = std::forward<Load>(load)();
    }
    return engine_.get();
  }

  bool loaded() const { return engine_ != nullptr; }

 private:
  std::unique_ptr<Engine> engine_;
};

}  // namespace biopass
