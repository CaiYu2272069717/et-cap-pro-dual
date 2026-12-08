#include "camera_driver_manager.h"

#include "camera_driver_policy.h"

#include <QtCore/QByteArray>
#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDebug>
#include <QtCore/QFile>
#include <QtCore/QProcess>
#include <QtCore/QStringList>

#include <algorithm>
#include <array>
#include <cwchar>
#include <system_error>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#include <initguid.h>
#include <devpkey.h>
#include <setupapi.h>
#endif

namespace etcap {
namespace {

[[nodiscard]] bool fileExists(const std::filesystem::path &path) {
  std::error_code error;
  return std::filesystem::is_regular_file(path, error);
}

#ifdef _WIN32
[[nodiscard]] QString windowsDirectoryPath() {
  std::array<wchar_t, MAX_PATH> buffer{};
  const UINT length = GetWindowsDirectoryW(buffer.data(), static_cast<UINT>(buffer.size()));
  return length > 0 && length < buffer.size()
             ? QString::fromWCharArray(buffer.data(), static_cast<qsizetype>(length))
             : QString{};
}

[[nodiscard]] QString windowsSystemDirectoryPath() {
  std::array<wchar_t, MAX_PATH> buffer{};
  const UINT length = GetSystemDirectoryW(buffer.data(), static_cast<UINT>(buffer.size()));
  return length > 0 && length < buffer.size()
             ? QString::fromWCharArray(buffer.data(), static_cast<qsizetype>(length))
             : QString{};
}
#endif

[[nodiscard]] bool readTrustedInstallerScript(
    const std::filesystem::path &path,
    QByteArray *contents) {
  if (!fileExists(path)) {
    return false;
  }
  QFile file(QString::fromStdWString(path.wstring()));
  if (!file.open(QIODevice::ReadOnly)) {
    return false;
  }
  const QByteArray original = file.readAll();
  QByteArray normalized = original;
  normalized.replace("\r\n", "\n");
  normalized.replace('\r', '\n');
  const QByteArray actual =
      QCryptographicHash::hash(normalized, QCryptographicHash::Sha256).toHex();
  const QByteArray expected(
      kCameraDriverInstallerSha256.data(),
      static_cast<qsizetype>(kCameraDriverInstallerSha256.size()));
  if (actual != expected) {
    return false;
  }
  if (contents != nullptr) {
    *contents = original;
  }
  return true;
}

[[nodiscard]] bool selectedDeviceMatchesPackage(
    const CameraDriverDeviceInfo &device,
    const CameraDriverPackage &package) {
  const QByteArray instanceId = device.instanceId.toLatin1();
  if (!isCompositeParentInstance(
          std::string_view(instanceId.constData(), static_cast<std::size_t>(instanceId.size())))) {
    return false;
  }

  const QString expectedPrefix =
      QString::fromLatin1(package.hardwareId.data(), static_cast<int>(package.hardwareId.size())) +
      QLatin1Char('\\');
  return device.instanceId.startsWith(expectedPrefix, Qt::CaseInsensitive);
}

#ifdef _WIN32
[[nodiscard]] QString readRegistryString(
    HDEVINFO deviceInfoSet,
    SP_DEVINFO_DATA *deviceInfoData,
    DWORD property) {
  DWORD dataType = 0;
  DWORD requiredBytes = 0;
  SetupDiGetDeviceRegistryPropertyW(
      deviceInfoSet, deviceInfoData, property, &dataType, nullptr, 0, &requiredBytes);
  if (requiredBytes == 0 || (dataType != REG_SZ && dataType != REG_MULTI_SZ)) {
    return {};
  }

  std::vector<wchar_t> buffer(requiredBytes / sizeof(wchar_t) + 1, L'\0');
  if (!SetupDiGetDeviceRegistryPropertyW(
          deviceInfoSet,
          deviceInfoData,
          property,
          &dataType,
          reinterpret_cast<PBYTE>(buffer.data()),
          static_cast<DWORD>(buffer.size() * sizeof(wchar_t)),
          nullptr)) {
    return {};
  }
  return QString::fromWCharArray(buffer.data());
}

[[nodiscard]] QString readDevicePropertyString(
    HDEVINFO deviceInfoSet,
    SP_DEVINFO_DATA *deviceInfoData,
    const DEVPROPKEY &property) {
  DEVPROPTYPE propertyType = 0;
  DWORD requiredBytes = 0;
  SetupDiGetDevicePropertyW(
      deviceInfoSet, deviceInfoData, &property, &propertyType, nullptr, 0, &requiredBytes, 0);
  if (requiredBytes == 0 || propertyType != DEVPROP_TYPE_STRING) {
    return {};
  }

  std::vector<BYTE> buffer(requiredBytes + sizeof(wchar_t), 0);
  if (!SetupDiGetDevicePropertyW(
          deviceInfoSet,
          deviceInfoData,
          &property,
          &propertyType,
          buffer.data(),
          static_cast<DWORD>(buffer.size()),
          nullptr,
          0)) {
    return {};
  }
  return QString::fromWCharArray(reinterpret_cast<const wchar_t *>(buffer.data()));
}

[[nodiscard]] QString readInstanceId(HDEVINFO deviceInfoSet, SP_DEVINFO_DATA *deviceInfoData) {
  DWORD requiredCharacters = 0;
  SetupDiGetDeviceInstanceIdW(deviceInfoSet, deviceInfoData, nullptr, 0, &requiredCharacters);
  if (requiredCharacters == 0) {
    return {};
  }

  std::vector<wchar_t> buffer(requiredCharacters + 1, L'\0');
  if (!SetupDiGetDeviceInstanceIdW(
          deviceInfoSet,
          deviceInfoData,
          buffer.data(),
          static_cast<DWORD>(buffer.size()),
          nullptr)) {
    return {};
  }
  return QString::fromWCharArray(buffer.data());
}

[[nodiscard]] int parseHexComponent(const QString &instanceId, const QString &marker) {
  const qsizetype markerIndex = instanceId.indexOf(marker, 0, Qt::CaseInsensitive);
  if (markerIndex < 0 || markerIndex + marker.size() + 4 > instanceId.size()) {
    return -1;
  }
  bool valid = false;
  const int value = instanceId.mid(markerIndex + marker.size(), 4).toInt(&valid, 16);
  return valid ? value : -1;
}
#endif

}  // namespace

CameraDriverEnumerationResult enumerateSupportedCameraDriverDevices() {
  CameraDriverEnumerationResult result;
#ifdef _WIN32
  HDEVINFO deviceInfoSet =
      SetupDiGetClassDevsW(nullptr, nullptr, nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
  if (deviceInfoSet == INVALID_HANDLE_VALUE) {
    result.error = QStringLiteral("SetupAPI 无法创建设备枚举集（%1）")
                       .arg(GetLastError());
    return result;
  }

  SP_DEVINFO_DATA deviceInfoData{};
  deviceInfoData.cbSize = sizeof(deviceInfoData);
  for (DWORD index = 0;; ++index) {
    if (!SetupDiEnumDeviceInfo(deviceInfoSet, index, &deviceInfoData)) {
      const DWORD enumerateError = GetLastError();
      if (enumerateError == ERROR_NO_MORE_ITEMS) {
        result.complete = true;
      } else {
        qWarning() << "SetupAPI camera-driver enumeration stopped with error" << enumerateError;
        result.error = QStringLiteral("SetupAPI 设备枚举未完成（%1）")
                           .arg(enumerateError);
      }
      break;
    }
    const QString instanceId = readInstanceId(deviceInfoSet, &deviceInfoData);
    const QByteArray instanceIdLatin1 = instanceId.toLatin1();
    if (!isCompositeParentInstance(std::string_view(
            instanceIdLatin1.constData(), static_cast<std::size_t>(instanceIdLatin1.size())))) {
      continue;
    }

    const int vid = parseHexComponent(instanceId, QStringLiteral("VID_"));
    const int pid = parseHexComponent(instanceId, QStringLiteral("PID_"));
    if (cameraDriverPackageFor(vid, pid) == nullptr) {
      continue;
    }

    CameraDriverDeviceInfo device;
    device.vid = vid;
    device.pid = pid;
    device.instanceId = instanceId;
    // The active driver can replace SPDRP_DEVICEDESC with a generic value such as
    // "USB Composite Device".  The USB descriptor keeps the product identity that
    // the customer sees before and after a driver change.
    device.description = readDevicePropertyString(
        deviceInfoSet, &deviceInfoData, DEVPKEY_Device_BusReportedDeviceDesc);
    if (device.description.trimmed().isEmpty()) {
      device.description = readRegistryString(deviceInfoSet, &deviceInfoData, SPDRP_DEVICEDESC);
    }
    device.className = readRegistryString(deviceInfoSet, &deviceInfoData, SPDRP_CLASS);
    device.serviceName = readRegistryString(deviceInfoSet, &deviceInfoData, SPDRP_SERVICE);
    device.provider =
        readDevicePropertyString(deviceInfoSet, &deviceInfoData, DEVPKEY_Device_DriverProvider);
    device.version =
        readDevicePropertyString(deviceInfoSet, &deviceInfoData, DEVPKEY_Device_DriverVersion);
    device.libusbKActive =
        device.className.compare(QStringLiteral("libusbk devices"), Qt::CaseInsensitive) == 0 ||
        device.provider.compare(QStringLiteral("libusbK"), Qt::CaseInsensitive) == 0 ||
        device.serviceName.compare(QStringLiteral("libusbK"), Qt::CaseInsensitive) == 0;
    device.blocksNativeDirectShow =
        device.libusbKActive ||
        device.serviceName.compare(QStringLiteral("WINUSB"), Qt::CaseInsensitive) == 0 ||
        device.serviceName.compare(QStringLiteral("libusb0"), Qt::CaseInsensitive) == 0 ||
        device.className.compare(QStringLiteral("USBDevice"), Qt::CaseInsensitive) == 0 ||
        device.className.contains(QStringLiteral("libusb"), Qt::CaseInsensitive) ||
        device.provider.contains(QStringLiteral("libusb"), Qt::CaseInsensitive) ||
        device.provider.contains(QStringLiteral("Zadig"), Qt::CaseInsensitive);
    result.devices.push_back(std::move(device));
  }

  SetupDiDestroyDeviceInfoList(deviceInfoSet);

  std::sort(result.devices.begin(), result.devices.end(), [](const auto &left, const auto &right) {
    if (left.vid != right.vid) {
      return left.vid < right.vid;
    }
    if (left.pid != right.pid) {
      return left.pid < right.pid;
    }
    return QString::compare(left.instanceId, right.instanceId, Qt::CaseInsensitive) < 0;
  });
#else
  result.complete = true;
#endif
  return result;
}

QString cameraDriverDeviceDisplayName(const CameraDriverDeviceInfo &device) {
  QString description = device.description.trimmed();
  if (description.isEmpty()) {
    if (const CameraDriverPackage *package = cameraDriverPackageFor(device.vid, device.pid)) {
      description =
          QString::fromUtf8(package->label.data(), static_cast<int>(package->label.size()));
    } else {
      description = QStringLiteral("USB 相机");
    }
  }
  const QString vid = QString::number(device.vid, 16).rightJustified(4, QLatin1Char('0')).toUpper();
  const QString pid = QString::number(device.pid, 16).rightJustified(4, QLatin1Char('0')).toUpper();
  return QStringLiteral("%1 (%2:%3)")
      .arg(description)
      .arg(vid)
      .arg(pid);
}

QString cameraDriverDeviceKey(const CameraDriverDeviceInfo &device) {
  return device.instanceId.trimmed().toUpper();
}

bool cameraDriverDeviceHasExpectedName(const CameraDriverDeviceInfo &device) {
  const CameraDriverPackage *package = cameraDriverPackageFor(device.vid, device.pid);
  if (package == nullptr) {
    return false;
  }

  const QString description = device.description.trimmed();
  const QString expected = QString::fromUtf8(
      package->expectedDeviceName.data(), static_cast<int>(package->expectedDeviceName.size()));
  return description.compare(expected, Qt::CaseInsensitive) == 0 ||
         description.compare(expected + QStringLiteral(" (Composite Parent)"),
                             Qt::CaseInsensitive) == 0;
}

bool cameraDriverDeviceMatchesPackageIdentity(
    const CameraDriverDeviceInfo &device) {
  const CameraDriverPackage *package = cameraDriverPackageFor(device.vid, device.pid);
  return package != nullptr && cameraDriverDeviceHasExpectedName(device) &&
         selectedDeviceMatchesPackage(device, *package);
}

bool cameraDriverDeviceBlocksLibuvcAccess(
    const CameraDriverDeviceInfo &device) {
  return !device.libusbKActive && cameraDriverDeviceMatchesPackageIdentity(device);
}

bool cameraDriverInstallerScriptIsTrusted(
    const std::filesystem::path &script) {
  return readTrustedInstallerScript(script, nullptr);
}

std::filesystem::path findCameraDriverInstallerScript() {
  std::vector<std::filesystem::path> roots;
  const QString applicationDirectory = QCoreApplication::applicationDirPath();
  if (!applicationDirectory.isEmpty()) {
    std::filesystem::path root(applicationDirectory.toStdWString());
    roots.push_back(root);
    roots.push_back(root.parent_path());
    roots.push_back(root.parent_path().parent_path());
  }

  for (const std::filesystem::path &root : roots) {
    const std::array<std::filesystem::path, 2> candidates{
        root / "install_camera_drivers.ps1",
        root / "scripts" / "install_camera_drivers.ps1",
    };
    for (const std::filesystem::path &candidate : candidates) {
      std::error_code canonicalError;
      const std::filesystem::path canonicalCandidate = std::filesystem::weakly_canonical(candidate, canonicalError);
      if (!canonicalError && cameraDriverInstallerScriptIsTrusted(canonicalCandidate)) {
        return canonicalCandidate;
      }
    }
  }
  return {};
}

CameraDriverInstallerInvocation cameraDriverInstallerInvocation(
    const std::filesystem::path &script,
    const CameraDriverDeviceInfo &device) {
  const CameraDriverPackage *package = cameraDriverPackageFor(device.vid, device.pid);
  QByteArray scriptContents;
  if (package == nullptr || !readTrustedInstallerScript(script, &scriptContents) ||
      !cameraDriverDeviceMatchesPackageIdentity(device)) {
    return {};
  }

  QString windowsDirectory;
  QString systemDirectory;
#ifdef _WIN32
  windowsDirectory = windowsDirectoryPath();
  systemDirectory = windowsSystemDirectoryPath();
  if (windowsDirectory.isEmpty() || systemDirectory.isEmpty()) {
    return {};
  }
#else
  return {};
#endif

  const auto encodeArgument = [](const QString &value) {
    return QString::fromLatin1(value.toUtf8().toBase64());
  };
  const QString inMemoryLauncher = QStringLiteral(
      "$PSModuleAutoLoadingPreference='None'; "
      "$compressed=[Convert]::FromBase64String($env:XDCLAB_BOOTSTRAP_PAYLOAD_ZLIB); "
      "$packageRoot=$env:XDCLAB_BOOTSTRAP_PACKAGE_ROOT; "
      "$hardwareId=$env:XDCLAB_BOOTSTRAP_HARDWARE_ID; "
      "$instanceId=$env:XDCLAB_BOOTSTRAP_INSTANCE_ID; "
      "[Environment]::SetEnvironmentVariable('XDCLAB_BOOTSTRAP_PAYLOAD_ZLIB',$null,'Process'); "
      "[Environment]::SetEnvironmentVariable('XDCLAB_BOOTSTRAP_PACKAGE_ROOT',$null,'Process'); "
      "[Environment]::SetEnvironmentVariable('XDCLAB_BOOTSTRAP_HARDWARE_ID',$null,'Process'); "
      "[Environment]::SetEnvironmentVariable('XDCLAB_BOOTSTRAP_INSTANCE_ID',$null,'Process'); "
      "if($compressed.Length -lt 10){throw 'Invalid installer payload'}; "
      "$raw=[byte[]]::new($compressed.Length-10); "
      "[Array]::Copy($compressed,6,$raw,0,$raw.Length); "
      "$input=[IO.MemoryStream]::new($raw); $output=[IO.MemoryStream]::new(); "
      "try{$deflate=[IO.Compression.DeflateStream]::new($input,[IO.Compression.CompressionMode]::Decompress); "
      "try{$deflate.CopyTo($output)}finally{$deflate.Dispose()}; $bytes=$output.ToArray()} "
      "finally{$output.Dispose();$input.Dispose()}; "
      "$payload=[Convert]::ToBase64String($bytes); "
      "$source=[Text.Encoding]::UTF8.GetString($bytes); "
      "$decode={ param($value) "
      "[Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($value)) }; "
      "& ([ScriptBlock]::Create($source)) "
      "-PackageRoot (& $decode $packageRoot) "
      "-HardwareId (& $decode $hardwareId) "
      "-ExpectedInstanceId (& $decode $instanceId) "
      "-Quiet -TrustedPayloadBase64 $payload");
  const QByteArray launcherBytes(
      reinterpret_cast<const char *>(inMemoryLauncher.utf16()),
      inMemoryLauncher.size() * static_cast<qsizetype>(sizeof(char16_t)));

  CameraDriverInstallerInvocation invocation;
  invocation.program =
      systemDirectory + QStringLiteral("\\WindowsPowerShell\\v1.0\\powershell.exe");
  invocation.arguments = {
      QStringLiteral("-NoProfile"),
      QStringLiteral("-WindowStyle"),
      QStringLiteral("Hidden"),
      QStringLiteral("-ExecutionPolicy"),
      QStringLiteral("Bypass"),
      QStringLiteral("-EncodedCommand"),
      QString::fromLatin1(launcherBytes.toBase64()),
  };
  invocation.environment = QProcessEnvironment{};
  invocation.environment.insert(QStringLiteral("SystemRoot"), windowsDirectory);
  invocation.environment.insert(QStringLiteral("WINDIR"), windowsDirectory);
  invocation.environment.insert(
      QStringLiteral("PATH"),
      systemDirectory + QLatin1Char(';') + windowsDirectory + QLatin1Char(';') +
          systemDirectory + QStringLiteral("\\WindowsPowerShell\\v1.0"));
  invocation.environment.insert(
      QStringLiteral("PSModulePath"),
      systemDirectory + QStringLiteral("\\WindowsPowerShell\\v1.0\\Modules"));
  invocation.environment.insert(
      QStringLiteral("TEMP"), windowsDirectory + QStringLiteral("\\Temp"));
  invocation.environment.insert(
      QStringLiteral("TMP"), windowsDirectory + QStringLiteral("\\Temp"));
  const QByteArray compressedScript = qCompress(scriptContents, 9);
  if (compressedScript.size() < 10) {
    return {};
  }
  invocation.environment.insert(
      QStringLiteral("XDCLAB_BOOTSTRAP_PAYLOAD_ZLIB"),
      QString::fromLatin1(compressedScript.toBase64()));
  invocation.environment.insert(
      QStringLiteral("XDCLAB_BOOTSTRAP_PACKAGE_ROOT"),
      encodeArgument(QString::fromStdWString(script.parent_path().wstring())));
  invocation.environment.insert(
      QStringLiteral("XDCLAB_BOOTSTRAP_HARDWARE_ID"),
      encodeArgument(QString::fromLatin1(
          package->hardwareId.data(), static_cast<int>(package->hardwareId.size()))));
  invocation.environment.insert(
      QStringLiteral("XDCLAB_BOOTSTRAP_INSTANCE_ID"),
      encodeArgument(device.instanceId));

  qsizetype environmentCharacters = 1;
  for (const QString &key : invocation.environment.keys()) {
    environmentCharacters += key.size() + 1 + invocation.environment.value(key).size() + 1;
  }
  // CreateProcessW limits an environment block to 32,767 UTF-16 code units.
  // A minimal allowlist also prevents PATH/PSModulePath injection across UAC.
  if (environmentCharacters >= 31000) {
    return {};
  }
  return invocation;
}

bool launchCameraDriverInstaller(
    const std::filesystem::path &script,
    const CameraDriverDeviceInfo &device) {
  const CameraDriverInstallerInvocation invocation =
      cameraDriverInstallerInvocation(script, device);
  if (!invocation.valid()) {
    return false;
  }
  QProcess process;
  process.setProgram(invocation.program);
  process.setArguments(invocation.arguments);
  process.setProcessEnvironment(invocation.environment);
  return process.startDetached();
}

std::filesystem::path findRestoreUvcDriverScript() {
  std::vector<std::filesystem::path> roots;
  const QString applicationDirectory = QCoreApplication::applicationDirPath();
  if (!applicationDirectory.isEmpty()) {
    std::filesystem::path root(applicationDirectory.toStdWString());
    roots.push_back(root);
    roots.push_back(root.parent_path());
    roots.push_back(root.parent_path().parent_path());
  }

  for (const std::filesystem::path &root : roots) {
    const std::array<std::filesystem::path, 3> candidates{
        root / "tools" / "restore_uvc_driver.ps1",
        root / "scripts" / "restore_uvc_driver.ps1",
        root / "restore_uvc_driver.ps1",
    };
    for (const std::filesystem::path &candidate : candidates) {
      std::error_code canonicalError;
      const std::filesystem::path canonicalCandidate =
          std::filesystem::weakly_canonical(candidate, canonicalError);
      if (!canonicalError && fileExists(canonicalCandidate)) {
        return canonicalCandidate;
      }
    }
  }
  return {};
}

bool launchRestoreUvcDriverScript(const std::filesystem::path &script, QString *error) {
  if (!fileExists(script)) {
    if (error != nullptr) {
      *error = QStringLiteral("未找到原生驱动恢复脚本（tools/restore_uvc_driver.ps1）");
    }
    return false;
  }
#ifdef _WIN32
  std::error_code canonicalError;
  const std::filesystem::path canonicalScript =
      std::filesystem::weakly_canonical(script, canonicalError);
  const std::filesystem::path targetScript = canonicalError ? script : canonicalScript;
  const QString systemDirectory = windowsSystemDirectoryPath();
  const QString powershellExe =
      systemDirectory.isEmpty()
          ? QStringLiteral("powershell.exe")
          : (systemDirectory + QStringLiteral("\\WindowsPowerShell\\v1.0\\powershell.exe"));
  const QString scriptNative = QString::fromStdWString(targetScript.wstring());
  const QString params =
      QStringLiteral("-NoProfile -ExecutionPolicy Bypass -File \"%1\"").arg(scriptNative);
  const QString workDir = QString::fromStdWString(targetScript.parent_path().wstring());

  const std::wstring exeW = powershellExe.toStdWString();
  const std::wstring paramsW = params.toStdWString();
  const std::wstring workDirW = workDir.toStdWString();
  const HINSTANCE handle = ShellExecuteW(
      nullptr, L"runas", exeW.c_str(), paramsW.c_str(), workDirW.c_str(), SW_SHOWNORMAL);
  if (reinterpret_cast<INT_PTR>(handle) <= 32) {
    const DWORD lastErr = GetLastError();
    if (error != nullptr) {
      if (lastErr == ERROR_CANCELLED) {
        *error = QStringLiteral("已取消管理员授权，未能启动驱动恢复工具");
      } else {
        *error = QStringLiteral("启动驱动恢复工具失败（错误码 %1）").arg(lastErr);
      }
    }
    return false;
  }
  return true;
#else
  if (error != nullptr) {
    *error = QStringLiteral("当前操作系统不支持 Windows 驱动恢复脚本");
  }
  return false;
#endif
}

}  // namespace etcap
