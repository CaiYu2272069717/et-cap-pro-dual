#include "camera_driver_manager.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QTemporaryDir>

#include <filesystem>

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);

  QTemporaryDir untrustedWorkingDirectory;
  if (!untrustedWorkingDirectory.isValid()) {
    return 1;
  }
  const QString untrustedScriptPath =
      untrustedWorkingDirectory.filePath(QStringLiteral("install_camera_drivers.ps1"));
  QFile untrustedScript(untrustedScriptPath);
  if (!untrustedScript.open(QIODevice::WriteOnly) || untrustedScript.write("Write-Output untrusted\n") <= 0) {
    return 2;
  }
  untrustedScript.close();

  const QString originalWorkingDirectory = QDir::currentPath();
  if (!QDir::setCurrent(untrustedWorkingDirectory.path())) {
    return 3;
  }
  const std::filesystem::path discovered = etcap::findCameraDriverInstallerScript();
  (void)QDir::setCurrent(originalWorkingDirectory);
  if (discovered.empty()) {
    return 4;
  }

  std::error_code canonicalError;
  const std::filesystem::path untrustedCanonical =
      std::filesystem::weakly_canonical(std::filesystem::path(untrustedScriptPath.toStdWString()), canonicalError);
  if (canonicalError || discovered == untrustedCanonical) {
    return 5;
  }
  if (discovered.filename() != std::filesystem::path("install_camera_drivers.ps1")) {
    return 6;
  }
  if (!etcap::cameraDriverInstallerScriptIsTrusted(discovered) ||
      etcap::cameraDriverInstallerScriptIsTrusted(untrustedCanonical)) {
    return 18;
  }

  etcap::CameraDriverDeviceInfo mismatched;
  mismatched.vid = 0x0BDE;
  mismatched.pid = 0x8076;
  mismatched.instanceId = QStringLiteral("USB\\VID_0EDC&PID_2B10\\MISMATCH");
  if (etcap::launchCameraDriverInstaller(discovered, mismatched)) {
    return 7;
  }

  etcap::CameraDriverDeviceInfo interfaceDevice;
  interfaceDevice.vid = 0x0BDE;
  interfaceDevice.pid = 0x8076;
  interfaceDevice.instanceId = QStringLiteral("USB\\VID_0BDE&PID_8076&MI_00\\INTERFACE");
  if (etcap::launchCameraDriverInstaller(discovered, interfaceDevice)) {
    return 8;
  }

  etcap::CameraDriverDeviceInfo unsupported;
  unsupported.vid = 0x046D;
  unsupported.pid = 0x082D;
  unsupported.instanceId = QStringLiteral("USB\\VID_046D&PID_082D\\GENERIC");
  if (etcap::launchCameraDriverInstaller(discovered, unsupported)) {
    return 9;
  }

  const etcap::CameraDriverDeviceInfo liteEye{
      0x0C45,
      0x6366,
      QStringLiteral("USB\\VID_0C45&PID_6366\\SN0001"),
      QStringLiteral("USB 2.0 Camera (Composite Parent)"),
      QStringLiteral("USB"),
      QStringLiteral("Microsoft"),
      QStringLiteral("10.0"),
      false};
  if (!etcap::cameraDriverDeviceHasExpectedName(liteEye)) {
    return 10;
  }
  const etcap::CameraDriverInstallerInvocation trustedInvocation =
      etcap::cameraDriverInstallerInvocation(discovered, liteEye);
  const int commandIndex =
      trustedInvocation.arguments.indexOf(QStringLiteral("-EncodedCommand"));
  const QByteArray encodedLauncher = commandIndex >= 0
                                         ? QByteArray::fromBase64(
                                               trustedInvocation.arguments.at(
                                                   commandIndex + 1).toLatin1())
                                         : QByteArray{};
  const QString decodedLauncher =
      encodedLauncher.size() % static_cast<qsizetype>(sizeof(char16_t)) == 0
          ? QString::fromUtf16(
                reinterpret_cast<const char16_t *>(encodedLauncher.constData()),
                encodedLauncher.size() /
                    static_cast<qsizetype>(sizeof(char16_t)))
          : QString{};
  QFile trustedScript(QString::fromStdWString(discovered.wstring()));
  if (!trustedInvocation.valid() || commandIndex < 0) {
    return 20;
  }
  if (!trustedInvocation.program.endsWith(
          QStringLiteral("\\System32\\WindowsPowerShell\\v1.0\\powershell.exe"),
          Qt::CaseInsensitive)) {
    return 21;
  }
  if (trustedInvocation.arguments.contains(QStringLiteral("-File")) ||
      trustedInvocation.arguments.contains(QStringLiteral("-Command")) ||
      trustedInvocation.arguments.size() <= commandIndex + 1) {
    return 22;
  }
  if (!decodedLauncher.contains(
          QStringLiteral("$PSModuleAutoLoadingPreference='None'"))) {
    return 23;
  }
  if (trustedInvocation.arguments.contains(
          QString::fromStdWString(discovered.wstring()))) {
    return 24;
  }
  if (trustedInvocation.environment.value(QStringLiteral("PATH")).contains(
          QStringLiteral(".conda"), Qt::CaseInsensitive)) {
    return 25;
  }
  if (!trustedInvocation.environment.value(QStringLiteral("PSModulePath")).startsWith(
          qEnvironmentVariable("SystemRoot") + QStringLiteral("\\System32"),
          Qt::CaseInsensitive)) {
    return 26;
  }
  if (!trustedScript.open(QIODevice::ReadOnly)) {
    return 27;
  }
  if (qUncompress(QByteArray::fromBase64(
          trustedInvocation.environment.value(
              QStringLiteral("XDCLAB_BOOTSTRAP_PAYLOAD_ZLIB")).toLatin1())) !=
      trustedScript.readAll()) {
    return 28;
  }
  if (QString::fromUtf8(QByteArray::fromBase64(
          trustedInvocation.environment.value(
              QStringLiteral("XDCLAB_BOOTSTRAP_HARDWARE_ID")).toLatin1())) !=
      QStringLiteral("USB\\VID_0C45&PID_6366")) {
    return 29;
  }
  if (QString::fromUtf8(QByteArray::fromBase64(
          trustedInvocation.environment.value(
              QStringLiteral("XDCLAB_BOOTSTRAP_INSTANCE_ID")).toLatin1())) !=
      liteEye.instanceId) {
    return 30;
  }
  if (!etcap::cameraDriverDeviceBlocksLibuvcAccess(liteEye)) {
    return 14;
  }

  etcap::CameraDriverDeviceInfo readyLiteEye = liteEye;
  readyLiteEye.libusbKActive = true;
  if (etcap::cameraDriverDeviceBlocksLibuvcAccess(readyLiteEye)) {
    return 15;
  }

  etcap::CameraDriverDeviceInfo busReportedName = liteEye;
  busReportedName.description = QStringLiteral("USB 2.0 Camera");
  if (!etcap::cameraDriverDeviceHasExpectedName(busReportedName)) {
    return 13;
  }

  etcap::CameraDriverDeviceInfo wrongName = liteEye;
  wrongName.description = QStringLiteral("Integrated Camera");
  if (etcap::cameraDriverDeviceHasExpectedName(wrongName)) {
    return 11;
  }
  if (etcap::cameraDriverDeviceBlocksLibuvcAccess(wrongName)) {
    return 16;
  }
  if (etcap::cameraDriverDeviceMatchesPackageIdentity(wrongName) ||
      etcap::launchCameraDriverInstaller(discovered, wrongName)) {
    return 19;
  }

  etcap::CameraDriverDeviceInfo interfaceLiteEye = liteEye;
  interfaceLiteEye.instanceId =
      QStringLiteral("USB\\VID_0C45&PID_6366&MI_00\\INTERFACE");
  if (etcap::cameraDriverDeviceBlocksLibuvcAccess(interfaceLiteEye)) {
    return 17;
  }

  etcap::CameraDriverDeviceInfo wrongHardware = liteEye;
  wrongHardware.vid = 0x046D;
  wrongHardware.pid = 0x082D;
  if (etcap::cameraDriverDeviceHasExpectedName(wrongHardware)) {
    return 12;
  }

  return 0;
}
