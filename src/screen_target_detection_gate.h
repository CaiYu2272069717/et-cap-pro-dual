#pragma once

#include <cmath>
#include <cstdint>
#include <limits>

namespace etcap {

// Limits costly screen-target recognition to fresh scene frames at 10 Hz.
// Frames that cannot be sampled must not consume the next recognition slot.
class ScreenTargetDetectionGate final {
public:
  static constexpr double kMinimumIntervalSeconds = 0.100;

  [[nodiscard]] bool shouldDetect(uint32_t sceneSequence, double sceneSeconds,
                                  bool canSample = true) {
    if (!canSample || sceneSequence == 0 || !std::isfinite(sceneSeconds)) {
      return false;
    }
    if (sceneSequence == lastDetectedSequence_) {
      return false;
    }
    if (std::isfinite(lastDetectedSeconds_) && sceneSeconds >= lastDetectedSeconds_ &&
        sceneSeconds - lastDetectedSeconds_ < kMinimumIntervalSeconds) {
      return false;
    }

    lastDetectedSequence_ = sceneSequence;
    lastDetectedSeconds_ = sceneSeconds;
    return true;
  }

  void reset() {
    lastDetectedSequence_ = std::numeric_limits<uint32_t>::max();
    lastDetectedSeconds_ = -std::numeric_limits<double>::infinity();
  }

private:
  uint32_t lastDetectedSequence_ = std::numeric_limits<uint32_t>::max();
  double lastDetectedSeconds_ = -std::numeric_limits<double>::infinity();
};

}  // namespace etcap
