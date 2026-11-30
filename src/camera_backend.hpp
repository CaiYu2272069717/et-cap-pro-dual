#pragma once

#include "uvc_camera_profiles.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace etcap {

struct RawFramePacket {
  std::vector<uint8_t> jpeg;
  uint32_t width = 0, height = 0, sequence = 0;
  bool sequenceAuthoritative = false;
  double steadySeconds = 0, wallUtcSeconds = 0, captureSeconds = 0;
};

// Borrowed only for the duration of the callback. Unlike RawFramePacket this
// does not copy a driver buffer just to pass it across the backend boundary.
struct RawFrameView {
  const char *data;
  size_t bytes;
  uint32_t width, height, sequence;
  bool sequenceAuthoritative;
  double steadySeconds, wallUtcSeconds, captureSeconds;
};

inline double nowWallUtcSeconds() {
  const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
      std::chrono::system_clock::now().time_since_epoch());
  return static_cast<double>(us.count()) / 1e6;
}

inline double nowSteadySeconds() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct CameraBackendConfig {
  int vid = 0, pid = 0;
  std::string serial;
  int bus = 0, address = 0, subdevice = -1;
  std::string dshowAltName;
  int width = 0, height = 0, descriptorFps = 0, actualFps = 0;
  bool overrideInterval = false;
  float bandwidthFactor = 1.0f;
  std::string label;
};

using FrameCallback = std::function<void(const RawFrameView &)>;
using ErrorCallback = std::function<void(const std::string &)>;

// One control thread owns start/stop/destruction. Frames for each stream are
// serialized; stop() quiesces callbacks before returning, even after failure.
class ICameraBackend {
public:
  virtual ~ICameraBackend() = default;
  virtual bool start(const CameraBackendConfig &cfg, FrameCallback onFrame, ErrorCallback onError) = 0;
  // Called periodically on the owner thread (without a Qt event loop). Most
  // backends push from driver threads; the FFmpeg adapter pumps its pipe here.
  virtual bool service() { return true; }
  virtual void stop() = 0;
  virtual CaptureBackend backendType() const = 0;
};

} // namespace etcap
