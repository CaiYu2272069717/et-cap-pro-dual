#pragma once

#include "near_eye_preview_processor.h"

#include <cmath>
#include <cstddef>
#include <deque>
#include <vector>

namespace etcap {

// Keeps the prior eye frames needed by the 15-frame near-eye ROI stability detector.
class NearEyeStabilityHistory final {
public:
  static constexpr std::size_t kPreviousFrameCount = 14;

  void append(const NearEyePreviewFrame &frame) {
    if (!frame.hasFrame || frame.jpeg.isEmpty() || frame.width <= 0 || frame.height <= 0 ||
        !std::isfinite(frame.steadySeconds)) {
      return;
    }
    frames_.push_back(frame);
    while (frames_.size() > kPreviousFrameCount) {
      frames_.pop_front();
    }
  }

  [[nodiscard]] std::vector<NearEyePreviewFrame>
  framesBefore(const NearEyePreviewFrame &current) const {
    std::vector<NearEyePreviewFrame> prior;
    if (!current.hasFrame || !std::isfinite(current.steadySeconds)) {
      return prior;
    }
    prior.reserve(frames_.size());
    for (const NearEyePreviewFrame &frame : frames_) {
      if (frame.hasFrame && frame.sequence != current.sequence &&
          std::isfinite(frame.steadySeconds) && frame.steadySeconds < current.steadySeconds) {
        prior.push_back(frame);
      }
    }
    return prior;
  }

  void clear() { frames_.clear(); }

private:
  std::deque<NearEyePreviewFrame> frames_;
};

}  // namespace etcap
