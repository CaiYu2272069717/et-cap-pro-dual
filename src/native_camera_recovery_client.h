#pragma once
#include "camera_driver_manager.h"
#include <future>

namespace etcap {
[[nodiscard]] CameraDriverEnumerationResult enumerateNativeCameraRecoveryDevices();
enum class NativeCameraRecoveryOutcome { Rebound, AlreadyNative, NeedsRestart, NoCompatibleDriver, DeviceChanged, Failed, NotAttempted };
struct NativeCameraRecoveryResult {
  QString error;
  bool canceled = false;
  std::vector<NativeCameraRecoveryOutcome> outcomes;
};
[[nodiscard]] std::future<NativeCameraRecoveryResult> startNativeCameraRecovery(const QStringList &instanceIds);
}
