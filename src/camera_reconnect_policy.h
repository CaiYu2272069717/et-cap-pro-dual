#pragma once

namespace etcap {

inline bool cameraStreamStalled(double lastFrameSeconds, double nowSeconds,
                                double retryIntervalSeconds) {
  return nowSeconds >= lastFrameSeconds &&
         nowSeconds - lastFrameSeconds >= retryIntervalSeconds;
}

}  // namespace etcap
