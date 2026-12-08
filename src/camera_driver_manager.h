#pragma once

#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QProcessEnvironment>

#include <filesystem>
#include <vector>

namespace etcap {

struct CameraDriverDeviceInfo {
  int vid = 0;
  int pid = 0;
  QString instanceId;
  QString description;
  QString className;
  QString provider;
  QString version;
  bool libusbKActive = false;
  QString serviceName;
  bool blocksNativeDirectShow = false;
};

struct CameraDriverEnumerationResult {
  std::vector<CameraDriverDeviceInfo> devices;
  bool complete = false;
  QString error;
};

struct CameraDriverInstallerInvocation {
  QString program;
  QStringList arguments;
  QProcessEnvironment environment;

  [[nodiscard]] bool valid() const noexcept {
    return !program.isEmpty() && !arguments.isEmpty();
  }
};

[[nodiscard]] CameraDriverEnumerationResult enumerateSupportedCameraDriverDevices();
[[nodiscard]] QString cameraDriverDeviceDisplayName(const CameraDriverDeviceInfo &device);
[[nodiscard]] QString cameraDriverDeviceKey(const CameraDriverDeviceInfo &device);
[[nodiscard]] bool cameraDriverDeviceHasExpectedName(const CameraDriverDeviceInfo &device);
[[nodiscard]] bool cameraDriverDeviceMatchesPackageIdentity(
    const CameraDriverDeviceInfo &device);
[[nodiscard]] bool cameraDriverDeviceBlocksLibuvcAccess(
    const CameraDriverDeviceInfo &device);
[[nodiscard]] std::filesystem::path findCameraDriverInstallerScript();
[[nodiscard]] bool cameraDriverInstallerScriptIsTrusted(
    const std::filesystem::path &script);
[[nodiscard]] CameraDriverInstallerInvocation cameraDriverInstallerInvocation(
    const std::filesystem::path &script,
    const CameraDriverDeviceInfo &device);
[[nodiscard]] bool launchCameraDriverInstaller(
    const std::filesystem::path &script,
    const CameraDriverDeviceInfo &device);
[[nodiscard]] std::filesystem::path findRestoreUvcDriverScript();
[[nodiscard]] bool launchRestoreUvcDriverScript(
    const std::filesystem::path &script,
    QString *error = nullptr);

}  // namespace etcap
