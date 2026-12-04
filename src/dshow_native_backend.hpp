#pragma once

#include "camera_backend.hpp"

#include <memory>

namespace etcap {

struct NativeDirectShowMode {
  int width = 0;
  int height = 0;
  int fps = 0;
};

struct NativeDirectShowDevice {
  std::string friendlyName;
  std::string devicePath; // Unmodified DevicePath from the moniker property bag.
  uint16_t vid = 0, pid = 0;
  std::vector<NativeDirectShowMode> mjpgModes;
};

std::vector<NativeDirectShowDevice> enumerateNativeDirectShowDevices();

class NativeDirectShowBackend final : public ICameraBackend {
public:
  NativeDirectShowBackend();
  ~NativeDirectShowBackend() override;
  bool start(const CameraBackendConfig &, FrameCallback, ErrorCallback) override;
  void stop() override;
  CaptureBackend backendType() const override { return CaptureBackend::DirectShowNative; }

private:
  struct State;
  std::unique_ptr<State> state_;
};

} // namespace etcap
