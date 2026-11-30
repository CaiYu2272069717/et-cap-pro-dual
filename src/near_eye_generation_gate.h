#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <utility>

namespace etcap {

class NearEyeGenerationGate final {
public:
  [[nodiscard]] std::uint64_t current() const noexcept {
    return generation_.load();
  }

  void advance() noexcept {
    generation_.fetch_add(1);
  }

  template <typename Function>
  bool updateIfCurrent(std::uint64_t expectedGeneration, Function &&update) {
    std::lock_guard<std::mutex> lock(modelMutex_);
    if (expectedGeneration != current()) {
      return false;
    }
    std::forward<Function>(update)();
    return true;
  }

  template <typename Function>
  void withModelLock(Function &&operation) const {
    std::lock_guard<std::mutex> lock(modelMutex_);
    std::forward<Function>(operation)();
  }

private:
  std::atomic<std::uint64_t> generation_{0};
  mutable std::mutex modelMutex_;
};

} // namespace etcap
