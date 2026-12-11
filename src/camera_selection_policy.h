#pragma once

#include "camera_capture.h"

#include <algorithm>
#include <cstdlib>
#include <limits>
#include <string>
#include <tuple>
#include <vector>

#include <QtCore/QString>
#include <QtCore/QStringList>

namespace etcap {

inline constexpr bool kLiteDefaultEyeChannelsSwapped = true;

inline std::string canonicalDirectShowDevicePath(std::string path) {
  for (char &ch : path) {
    if (ch >= 'A' && ch <= 'Z') {
      ch = static_cast<char>(ch + ('a' - 'A'));
    }
  }
  for (const char *prefix : {"@device:pnp:", "@device_pnp_"}) {
    if (path.compare(0, 12, prefix) == 0) {
      return path.substr(12);
    }
  }
  return path;
}

inline bool sameDirectShowDevicePath(const std::string &first, const std::string &second) {
  return !first.empty() && !second.empty() &&
         canonicalDirectShowDevicePath(first) == canonicalDirectShowDevicePath(second);
}

inline std::string lowerAsciiCopy(std::string text) {
  for (char &ch : text) {
    if (ch >= 'A' && ch <= 'Z') {
      ch = static_cast<char>(ch + ('a' - 'A'));
    }
  }
  return text;
}

inline bool isKnownOtherGlassesEyeCamera(const CameraDeviceInfo &device) {
  return (device.vid == kProEyeCameraVid &&
          (device.pid == kProIr1CameraPid || device.pid == kProIr2CameraPid)) ||
         (device.vid == kLiteEyeCameraVid && device.pid == kLiteEyeCameraPid);
}

inline bool isBuiltInOrVirtualCamera(const CameraDeviceInfo &device) {
  // Known glasses VID/PIDs are never treated as built-in laptop webcams.
  if ((device.vid == kProSceneCameraVid &&
       (device.pid == kProSceneCameraPid || device.pid == kProIr1CameraPid ||
        device.pid == kProIr2CameraPid || device.pid == kProEyeCameraPid)) ||
      (device.vid == kLiteSceneCameraVid && device.pid == kLiteSceneCameraPid) ||
      (device.vid == kLegacySceneCameraVid && device.pid == kLegacySceneCameraPid) ||
      (device.vid == kLiteEyeCameraVid && device.pid == kLiteEyeCameraPid)) {
    return false;
  }
  // Common built-in laptop webcam / IR Windows Hello / virtual camera vendors.
  switch (device.vid) {
  case 0x174F: // Syntek (Lenovo Integrated Camera)
  case 0x04F2: // Chicony (ThinkPad / HP / Dell built-in)
  case 0x13D3: // IMC Networks (ASUS / Acer built-in)
  case 0x5986: // Bison / Acer built-in
  case 0x0BDA: // Realtek built-in webcam
  case 0x064E: // Suyin built-in
  case 0x1BCF: // Sunplus built-in
  case 0x2B7E: // Built-in laptop camera
  case 0x30C9: // Luxvisions built-in
  case 0x3277: // Shinetech built-in
  case 0x0408: // Quanta built-in
  case 0x05C8: // Cheng Uei built-in
    return true;
  default:
    break;
  }
  const std::string name = lowerAsciiCopy(device.product);
  static const char *const kExcludedKeywords[] = {
      "integrated", "facetime", "virtual", "obs ", "obs-camera",
      "snap camera", "manycam", "droidcam", "iriun", "chicony", "windows hello",
      "hp wide", "hp truevision", "hp hd", "dell webcam", "lenovo easycamera",
      "front camera", "rear camera", "built-in", "laptop"};
  for (const char *kw : kExcludedKeywords) {
    if (name.find(kw) != std::string::npos) {
      return true;
    }
  }
  return false;
}

inline bool deviceHasMjpgMode(const CameraDeviceInfo &device, int width, int height,
                              int minFps = 0, int maxFps = 1000) {
  return std::any_of(device.mjpgProfiles.begin(), device.mjpgProfiles.end(),
                     [width, height, minFps, maxFps](const CameraStreamProfile &p) {
                       const int fps = p.descriptorFps > 0 ? p.descriptorFps : p.actualFps;
                       return p.width == width && p.height == height &&
                              (minFps <= 0 || fps >= minFps) && fps <= maxFps;
                     });
}

inline bool deviceHasAnyHdMjpgMode(const CameraDeviceInfo &device) {
  return std::any_of(device.mjpgProfiles.begin(), device.mjpgProfiles.end(),
                     [](const CameraStreamProfile &p) {
                       return p.width >= 1280 && p.height >= 720;
                     });
}

inline bool isProV1EyeCamera(const CameraDeviceInfo &device) {
  if (device.vid == kProV1EyeCameraVid && device.pid == kProV1EyeCameraPid) {
    return true;
  }
  // Capability fallback only for same vendor/non-webcam 640x480@24 MJPG IR eye variants
  // (explicitly excluding Pro V2 IR1/IR2 and Lite eyes).
  if (!isBuiltInOrVirtualCamera(device) && !isKnownOtherGlassesEyeCamera(device) &&
      device.vid == kProV1EyeCameraVid && device.pid != kProSceneCameraPid &&
      deviceHasMjpgMode(device, 640, 480, 20, 26) &&
      !deviceHasMjpgMode(device, 1920, 1080)) {
    return true;
  }
  return false;
}

inline const CameraDeviceInfo *selectBestProV1EyeDevice(
    const std::vector<CameraDeviceInfo> &devices) {
  for (const CameraDeviceInfo &device : devices) {
    if (device.vid == kProV1EyeCameraVid && device.pid == kProV1EyeCameraPid) {
      return &device;
    }
  }
  for (const CameraDeviceInfo &device : devices) {
    if (isProV1EyeCamera(device)) {
      return &device;
    }
  }
  return nullptr;
}

// 3-tier Pro V1 Scene camera matching (never relies on FriendlyName):
//   Tier 1: Exact Pro V1 scene VID/PID (0EDC:2B10).
//   Tier 2: Known alternate glasses scene modules (10BB:2B08) if paired with Pro V1 eye.
//   Tier 3: External non-eye, non-built-in UVC camera whose probed DirectShow MJPG
//           capabilities include 1920x1080 (prefer ~30fps), else >= 1280x720 MJPG.
inline const CameraDeviceInfo *selectBestProV1SceneDevice(
    const std::vector<CameraDeviceInfo> &devices,
    bool allowSharedLiteScene = false) {
  // Tier 1: Exact Pro V1 scene VID/PID.
  for (const CameraDeviceInfo &device : devices) {
    if (device.vid == kProV1SceneCameraVid && device.pid == kProV1SceneCameraPid) {
      return &device;
    }
  }
  // Tier 2: Alternate glasses scene VID/PIDs (different production batch using Lite/other scene sensor).
  // Note: Do NOT pick Pro V2 0BDE:B740 if Pro V2 IR eyes are present; only consider external scene modules
  // when Pro V1 eye is attached or as capability match.
  const bool hasProV1Eye = selectBestProV1EyeDevice(devices) != nullptr;
  if (!hasProV1Eye) {
    return nullptr;
  }
  const bool hasLiteEye = std::any_of(devices.begin(), devices.end(), [](const CameraDeviceInfo &d) {
    return (d.vid == kLiteEyeCameraVid && d.pid == kLiteEyeCameraPid);
  });
  if (!hasLiteEye || allowSharedLiteScene) {
    for (const CameraDeviceInfo &device : devices) {
      if (device.vid == kLiteSceneCameraVid && device.pid == kLiteSceneCameraPid) {
        return &device;
      }
    }
  }
  // Tier 3a: Any external USB camera with 1920x1080 MJPG (prefer ~30fps).
  const CameraDeviceInfo *best1080 = nullptr;
  int best1080FpsDelta = std::numeric_limits<int>::max();
  for (const CameraDeviceInfo &device : devices) {
    if (isProV1EyeCamera(device) || isKnownOtherGlassesEyeCamera(device) ||
        isBuiltInOrVirtualCamera(device) ||
        (hasLiteEye && device.vid == kLiteSceneCameraVid && device.pid == kLiteSceneCameraPid) ||
        (device.vid == kProSceneCameraVid && device.pid == kProSceneCameraPid)) {
      continue;
    }
    for (const CameraStreamProfile &p : device.mjpgProfiles) {
      if (p.width == 1920 && p.height == 1080) {
        const int fps = p.descriptorFps > 0 ? p.descriptorFps : p.actualFps;
        const int delta = std::abs(fps - 30);
        if (best1080 == nullptr || delta < best1080FpsDelta) {
          best1080 = &device;
          best1080FpsDelta = delta;
        }
      }
    }
  }
  if (best1080 != nullptr) {
    return best1080;
  }
  // Tier 3b: Any external USB camera with >= 1280x720 MJPG.
  for (const CameraDeviceInfo &device : devices) {
    if (isProV1EyeCamera(device) || isKnownOtherGlassesEyeCamera(device) ||
        isBuiltInOrVirtualCamera(device) ||
        (hasLiteEye && device.vid == kLiteSceneCameraVid && device.pid == kLiteSceneCameraPid) ||
        (device.vid == kProSceneCameraVid && device.pid == kProSceneCameraPid)) {
      continue;
    }
    if (deviceHasAnyHdMjpgMode(device)) {
      return &device;
    }
  }
  return nullptr;
}

inline bool isAlternateLiteSceneCamera(const CameraDeviceInfo &device) {
  return device.vid == kProV1SceneCameraVid && device.pid == kProV1SceneCameraPid;
}

inline bool isAnyLiteSceneCamera(const CameraDeviceInfo &device) {
  return (device.vid == kLiteSceneCameraVid && device.pid == kLiteSceneCameraPid) ||
         isAlternateLiteSceneCamera(device);
}

inline bool isLiteEyeCamera(const CameraDeviceInfo &device) {
  if (device.vid == kLiteEyeCameraVid && device.pid == kLiteEyeCameraPid) {
    return true;
  }
  // Capability fallback for alternate-batch Lite eye modules:
  // external non-webcam, non-Pro camera advertising both 640x480@~30 and 320x240@>=100 MJPG
  // without 1920x1080 MJPG.
  if (!isBuiltInOrVirtualCamera(device) && !isProV1EyeCamera(device) &&
      !isKnownOtherGlassesEyeCamera(device) && !isAnyLiteSceneCamera(device) &&
      !(device.vid == kProSceneCameraVid && device.pid == kProSceneCameraPid) &&
      deviceHasMjpgMode(device, 640, 480, 25, 35) &&
      deviceHasMjpgMode(device, 320, 240, 100, 240) &&
      !deviceHasMjpgMode(device, 1920, 1080)) {
    return true;
  }
  return false;
}

// 3-tier 3-USB Lite Scene camera matching (mirrors Pro V1 3-tier fallback):
//   Tier 1: Exact Lite scene VID/PID (10BB:2B08).
//   Tier 2: Alternate batch glasses scene module (0EDC:2B10).
//   Tier 3: External non-eye, non-built-in, non-Pro-V2 UVC camera with 1920x1080 MJPG
//           (prefer ~30fps), else >= 1280x720 MJPG, when at least one Lite eye is attached.
inline const CameraDeviceInfo *selectBestLiteSceneDevice(
    const std::vector<CameraDeviceInfo> &devices,
    const std::vector<std::pair<int, int>> &excludedDevices = {}) {
  const auto isExcluded = [&excludedDevices](const CameraDeviceInfo &device) {
    return std::find(excludedDevices.begin(), excludedDevices.end(),
                     std::pair<int, int>{device.bus, device.address}) != excludedDevices.end();
  };
  for (const CameraDeviceInfo &device : devices) {
    if (device.vid == kLiteSceneCameraVid && device.pid == kLiteSceneCameraPid &&
        !isExcluded(device)) {
      return &device;
    }
  }
  const bool hasProV1Eye = selectBestProV1EyeDevice(devices) != nullptr;
  if (!hasProV1Eye) {
    for (const CameraDeviceInfo &device : devices) {
      if (isAlternateLiteSceneCamera(device) && !isExcluded(device)) {
        return &device;
      }
    }
  }
  const bool hasLiteEye = std::any_of(devices.begin(), devices.end(),
                                      [](const CameraDeviceInfo &d) { return isLiteEyeCamera(d); });
  if (!hasLiteEye) {
    return nullptr;
  }
  const CameraDeviceInfo *best1080 = nullptr;
  int best1080FpsDelta = std::numeric_limits<int>::max();
  for (const CameraDeviceInfo &device : devices) {
    if (isExcluded(device) || isLiteEyeCamera(device) || isProV1EyeCamera(device) ||
        isKnownOtherGlassesEyeCamera(device) || isBuiltInOrVirtualCamera(device) ||
        (hasProV1Eye && isAlternateLiteSceneCamera(device)) ||
        (device.vid == kProSceneCameraVid && device.pid == kProSceneCameraPid)) {
      continue;
    }
    for (const CameraStreamProfile &p : device.mjpgProfiles) {
      if (p.width == 1920 && p.height == 1080) {
        const int fps = p.descriptorFps > 0 ? p.descriptorFps : p.actualFps;
        const int delta = std::abs(fps - 30);
        if (best1080 == nullptr || delta < best1080FpsDelta) {
          best1080 = &device;
          best1080FpsDelta = delta;
        }
      }
    }
  }
  if (best1080 != nullptr) {
    return best1080;
  }
  for (const CameraDeviceInfo &device : devices) {
    if (isExcluded(device) || isLiteEyeCamera(device) || isProV1EyeCamera(device) ||
        isKnownOtherGlassesEyeCamera(device) || isBuiltInOrVirtualCamera(device) ||
        (hasProV1Eye && isAlternateLiteSceneCamera(device)) ||
        (device.vid == kProSceneCameraVid && device.pid == kProSceneCameraPid)) {
      continue;
    }
    if (deviceHasAnyHdMjpgMode(device)) {
      return &device;
    }
  }
  return nullptr;
}

// Auto-select connected hardware kit supporting Pro V1 and 3-USB Lite:
//   Priority: Pro V1 unless it would borrow the front camera of a complete Lite kit.
//   Sticky: an already connected valid kit is never preempted by plugging another kit in.
inline HardwareKit autoSelectHardwareKit(const std::vector<CameraDeviceInfo> &devices,
                                        HardwareKit connectedKit, bool binocular) {
  const auto *proScene = selectBestProV1EyeDevice(devices) != nullptr
                             ? selectBestProV1SceneDevice(devices, connectedKit == HardwareKit::ProV1)
                             : nullptr;
  const bool proV1Ready = proScene != nullptr;

  int liteEyes = 0;
  std::vector<std::string> seenLiteEyePaths;
  for (const CameraDeviceInfo &device : devices) {
    if (isLiteEyeCamera(device)) {
      if (!device.dshowDevicePath.empty()) {
        const std::string canon = canonicalDirectShowDevicePath(device.dshowDevicePath);
        if (std::find(seenLiteEyePaths.begin(), seenLiteEyePaths.end(), canon) !=
            seenLiteEyePaths.end()) {
          continue;
        }
        seenLiteEyePaths.push_back(canon);
      }
      ++liteEyes;
    }
  }
  const bool liteScene = selectBestLiteSceneDevice(devices) != nullptr;
  const int requiredLiteEyes = binocular ? 2 : 1;
  const bool liteReady = liteScene && liteEyes >= requiredLiteEyes;

  if (connectedKit == HardwareKit::ProV1 && proV1Ready) {
    return HardwareKit::ProV1;
  }
  if (connectedKit == HardwareKit::ThreeUsbLite && liteReady) {
    return HardwareKit::ThreeUsbLite;
  }
  if (liteReady && liteEyes >= 2 && proScene != nullptr &&
      proScene->vid == kLiteSceneCameraVid && proScene->pid == kLiteSceneCameraPid) {
    // 10BB:2B08 is also a Pro V1 fallback. A loose Pro eye must not use it to
    // form a new Pro kit when both Lite eyes already identify a complete kit.
    return HardwareKit::ThreeUsbLite;
  }
  if (proV1Ready) {
    return HardwareKit::ProV1;
  }
  if (liteReady) {
    return HardwareKit::ThreeUsbLite;
  }
  return HardwareKit::Unknown;
}

inline int automaticEyeCameraMatchIndex(bool rightEye, bool channelsSwapped = false) {
  const int normalIndex = rightEye ? 1 : 0;
  return channelsSwapped ? 1 - normalIndex : normalIndex;
}

inline bool isSupportedSceneCamera(const CameraDeviceInfo &device) {
  if (device.vid == kProV1SceneCameraVid && device.pid == kProV1SceneCameraPid) {
    return true;
  }
  if (isProV1EyeCamera(device) || isKnownOtherGlassesEyeCamera(device) ||
      isBuiltInOrVirtualCamera(device)) {
    return false;
  }
  return deviceHasAnyHdMjpgMode(device);
}

inline bool cameraDeviceMatchesSpec(const CameraDeviceInfo &device, const CameraSpec &spec) {
  if (!spec.dshowDevicePath.empty() && !device.dshowDevicePath.empty()) {
    return sameDirectShowDevicePath(device.dshowDevicePath, spec.dshowDevicePath);
  }
  const bool sharedLiteOrProV1Scene =
      spec.label == "Scene" &&
      (spec.hardwareKit == HardwareKit::ThreeUsbLite ||
       spec.hardwareKit == HardwareKit::ProV1) &&
      (isAnyLiteSceneCamera(device) ||
       (isSupportedSceneCamera(device) &&
        !(device.vid == kProSceneCameraVid && device.pid == kProSceneCameraPid)));
  const bool capabilityLiteEye =
      (spec.label == "Left Eye" || spec.label == "Right Eye") &&
      spec.hardwareKit == HardwareKit::ThreeUsbLite && isLiteEyeCamera(device);
  if (spec.hardwareKit != HardwareKit::Unknown &&
      device.hardwareKit != HardwareKit::Unknown &&
      spec.hardwareKit != device.hardwareKit &&
      !sharedLiteOrProV1Scene && !capabilityLiteEye) {
    return false;
  }
  const bool sameKitScene = spec.label == "Scene" && isSupportedSceneCamera(device) &&
                            (spec.hardwareKit == HardwareKit::Unknown ||
                             device.hardwareKit == HardwareKit::Unknown ||
                             device.hardwareKit == spec.hardwareKit ||
                             sharedLiteOrProV1Scene);
  const bool knownEyeByVidPid =
      (spec.label == "Left Eye" || spec.label == "Right Eye") &&
      ((device.vid == spec.vid && device.pid == spec.pid &&
        (device.vid == 0x0C45 || device.vid == 0x0BDE)) ||
       capabilityLiteEye);
  const bool productMatches = spec.product.empty() || device.product == spec.product ||
                              sameKitScene || knownEyeByVidPid;
  const bool serialMatches = spec.serial.empty() || device.serial == spec.serial;
  const bool vidMatches = device.vid == spec.vid || sameKitScene || capabilityLiteEye;
  const bool pidMatches = device.pid == spec.pid || sameKitScene || capabilityLiteEye;
  const bool busMatches = spec.bus == 0 || device.bus == spec.bus;
  const bool addressMatches = spec.address == 0 || device.address == spec.address;
  const bool excluded = std::find(spec.excludedDevices.begin(), spec.excludedDevices.end(),
                                  std::pair<int, int>{device.bus, device.address}) !=
                        spec.excludedDevices.end();
  return productMatches && serialMatches && vidMatches && pidMatches && busMatches && addressMatches &&
         !excluded;
}

inline const CameraDeviceInfo *cameraDeviceForSpec(const std::vector<CameraDeviceInfo> &devices,
                                                    const CameraSpec &spec) {
  // When Scene is in automatic Pro V1 mode (no pinned devicePath/bus/address), use the 3-tier
  // capability-aware Pro V1 scene matcher so different batches/friendly names connect seamlessly.
  if (spec.label == "Scene" &&
      (spec.hardwareKit == HardwareKit::ProV1 || spec.hardwareKit == HardwareKit::Unknown) &&
      spec.dshowDevicePath.empty() &&
      spec.bus == 0 && spec.address == 0 && spec.serial.empty()) {
    if (const CameraDeviceInfo *bestScene = selectBestProV1SceneDevice(devices)) {
      return bestScene;
    }
  }
  // When Scene is in automatic 3-USB Lite mode, strictly prefer the exact Lite scene module
  // (10BB:2B08) so an unrelated external HD USB webcam on a lower bus cannot preempt it.
  if (spec.label == "Scene" && spec.hardwareKit == HardwareKit::ThreeUsbLite &&
      spec.dshowDevicePath.empty() &&
      spec.bus == 0 && spec.address == 0 && spec.serial.empty()) {
    if (const CameraDeviceInfo *bestLiteScene =
            selectBestLiteSceneDevice(devices, spec.excludedDevices)) {
      return bestLiteScene;
    }
  }
  std::vector<const CameraDeviceInfo *> matches;
  for (const CameraDeviceInfo &device : devices) {
    if (cameraDeviceMatchesSpec(device, spec)) {
      matches.push_back(&device);
    }
  }
  std::sort(matches.begin(), matches.end(), [](const CameraDeviceInfo *first, const CameraDeviceInfo *second) {
    return std::tuple<int, int, std::string>{first->bus, first->address,
                                             canonicalDirectShowDevicePath(first->dshowDevicePath)} <
           std::tuple<int, int, std::string>{second->bus, second->address,
                                             canonicalDirectShowDevicePath(second->dshowDevicePath)};
  });
  const int requestedIndex = !spec.dshowDevicePath.empty() ? 0 : std::max(0, spec.matchIndex);
  return requestedIndex < static_cast<int>(matches.size())
             ? matches[static_cast<std::size_t>(requestedIndex)]
             : nullptr;
}

inline QString cameraDeviceKey(const CameraDeviceInfo &device) {
  const QByteArray serial = QByteArray::fromStdString(device.serial).toBase64(QByteArray::Base64UrlEncoding |
                                                                              QByteArray::OmitTrailingEquals);
  const QByteArray product = QByteArray::fromStdString(device.product).toBase64(QByteArray::Base64UrlEncoding |
                                                                                QByteArray::OmitTrailingEquals);
  return QStringLiteral("%1|%2|%3|%4|%5|%6")
      .arg(device.vid)
      .arg(device.pid)
      .arg(device.bus)
      .arg(device.address)
      .arg(QString::fromLatin1(serial))
      .arg(QString::fromLatin1(product));
}

inline bool cameraDeviceFromKey(const QString &key, CameraDeviceInfo *device) {
  if (device == nullptr) {
    return false;
  }
  const QStringList parts = key.split(QLatin1Char('|'));
  if (parts.size() != 6) {
    return false;
  }
  bool vidOk = false;
  bool pidOk = false;
  bool busOk = false;
  bool addressOk = false;
  CameraDeviceInfo parsed;
  parsed.vid = parts[0].toInt(&vidOk);
  parsed.pid = parts[1].toInt(&pidOk);
  parsed.bus = parts[2].toInt(&busOk);
  parsed.address = parts[3].toInt(&addressOk);
  parsed.serial = QByteArray::fromBase64(parts[4].toLatin1(), QByteArray::Base64UrlEncoding).toStdString();
  parsed.product = QByteArray::fromBase64(parts[5].toLatin1(), QByteArray::Base64UrlEncoding).toStdString();
  if (!vidOk || !pidOk || !busOk || !addressOk) {
    return false;
  }
  *device = std::move(parsed);
  return true;
}

inline QString cameraDeviceDisplayName(const CameraDeviceInfo &device) {
  const QString product = device.product.empty() ? QStringLiteral("UVC Camera")
                                                  : QString::fromStdString(device.product);
  const QString identity = device.serial.empty()
                               ? QStringLiteral("USB %1:%2").arg(device.bus).arg(device.address)
                               : QString::fromStdString(device.serial);
  return QStringLiteral("%1 · %2 [%3:%4]")
      .arg(product, identity)
      .arg(device.vid, 4, 16, QLatin1Char('0'))
      .arg(device.pid, 4, 16, QLatin1Char('0'))
      .toUpper();
}

inline const CameraDeviceInfo *cameraDeviceForKey(const std::vector<CameraDeviceInfo> &devices,
                                                   const QString &key) {
  if (key.isEmpty()) {
    return nullptr;
  }
  const auto found = std::find_if(devices.begin(), devices.end(), [&key](const CameraDeviceInfo &device) {
    return cameraDeviceKey(device) == key;
  });
  return found == devices.end() ? nullptr : &*found;
}

inline CameraSpec cameraSpecForDevice(CameraSpec roleSpec, const CameraDeviceInfo &device,
                                      std::string label, bool rotate180) {
  roleSpec.label = std::move(label);
  roleSpec.product = device.product;
  roleSpec.serial = device.serial;
  roleSpec.vid = device.vid;
  roleSpec.pid = device.pid;
  roleSpec.bus = device.bus;
  roleSpec.address = device.address;
  roleSpec.matchIndex = 0;
  roleSpec.excludedDevices.clear();
  roleSpec.rotate180 = rotate180;
  roleSpec.dshowDevicePath = device.dshowDevicePath;
  roleSpec.hardwareKit = device.hardwareKit;
  roleSpec.cameraModel = device.cameraModel;
  roleSpec.backend = device.backend;
  return roleSpec;
}

inline bool cameraStreamProfileValid(const CameraStreamProfile &profile) {
  constexpr int kMaximumDimension = 8192;
  constexpr int kMaximumFps = 1000;
  return profile.width >= 1 && profile.width <= kMaximumDimension && profile.height >= 1 &&
         profile.height <= kMaximumDimension && profile.descriptorFps >= 1 &&
         profile.descriptorFps <= kMaximumFps && profile.actualFps >= 1 &&
         profile.actualFps <= kMaximumFps &&
         (profile.overrideInterval || profile.descriptorFps == profile.actualFps);
}

inline QString cameraStreamProfileKey(const CameraStreamProfile &profile) {
  if (!cameraStreamProfileValid(profile)) {
    return {};
  }
  return QStringLiteral("mjpeg|%1|%2|%3|%4|%5")
      .arg(profile.width)
      .arg(profile.height)
      .arg(profile.descriptorFps)
      .arg(profile.actualFps)
      .arg(profile.overrideInterval ? 1 : 0);
}

inline bool cameraStreamProfileFromKey(const QString &key, CameraStreamProfile *profile) {
  if (profile == nullptr) {
    return false;
  }
  const QStringList parts = key.split(QLatin1Char('|'));
  if (parts.size() != 6 || parts[0] != QStringLiteral("mjpeg")) {
    return false;
  }
  bool widthOk = false;
  bool heightOk = false;
  bool descriptorFpsOk = false;
  bool actualFpsOk = false;
  bool overrideOk = false;
  CameraStreamProfile parsed;
  parsed.width = parts[1].toInt(&widthOk);
  parsed.height = parts[2].toInt(&heightOk);
  parsed.descriptorFps = parts[3].toInt(&descriptorFpsOk);
  parsed.actualFps = parts[4].toInt(&actualFpsOk);
  const int overrideValue = parts[5].toInt(&overrideOk);
  if (!widthOk || !heightOk || !descriptorFpsOk || !actualFpsOk || !overrideOk ||
      (overrideValue != 0 && overrideValue != 1)) {
    return false;
  }
  parsed.overrideInterval = overrideValue == 1;
  if (!cameraStreamProfileValid(parsed)) {
    return false;
  }
  *profile = parsed;
  return true;
}

inline QString cameraStreamProfileDisplayName(const CameraStreamProfile &profile) {
  if (!cameraStreamProfileValid(profile)) {
    return {};
  }
  return QStringLiteral("MJPEG · %1×%2 @ %3 fps")
      .arg(profile.width)
      .arg(profile.height)
      .arg(profile.actualFps);
}

inline CameraSpec cameraSpecWithStreamProfile(CameraSpec spec, const CameraStreamProfile &profile) {
  if (!cameraStreamProfileValid(profile)) {
    return spec;
  }
  spec.width = profile.width;
  spec.height = profile.height;
  spec.descriptorFps = profile.descriptorFps;
  spec.actualFps = profile.actualFps;
  spec.overrideInterval = profile.overrideInterval;
  return spec;
}

inline bool cameraStreamProfileAllowedForDevice(const CameraStreamProfile &profile,
                                                const CameraDeviceInfo &device) {
  if (!cameraStreamProfileValid(profile)) {
    return false;
  }
  if (!profile.overrideInterval) {
    return true;
  }
  return device.vid == 0x0BDE &&
         (device.pid == 0x8076 || device.pid == 0xC0A1 || device.pid == 0xC0A2) &&
         profile.width == 640 && profile.height == 480 &&
         profile.descriptorFps == 24 && profile.actualFps == 240;
}

inline std::vector<CameraStreamProfile> mergedCameraStreamProfiles(
    std::vector<CameraStreamProfile> freshProfiles,
    const std::vector<CameraStreamProfile> &cachedProfiles) {
  for (const CameraStreamProfile &cached : cachedProfiles) {
    if (!cameraStreamProfileValid(cached)) {
      continue;
    }
    const QString cachedKey = cameraStreamProfileKey(cached);
    const bool alreadyPresent =
        std::any_of(freshProfiles.begin(), freshProfiles.end(), [&cachedKey](const auto &profile) {
          return cameraStreamProfileKey(profile) == cachedKey;
        });
    if (!alreadyPresent) {
      freshProfiles.push_back(cached);
    }
  }
  std::sort(freshProfiles.begin(), freshProfiles.end(), [](const auto &first, const auto &second) {
    const long long firstPixels = static_cast<long long>(first.width) * first.height;
    const long long secondPixels = static_cast<long long>(second.width) * second.height;
    return std::tuple<long long, int, int, int, int, bool>{-firstPixels, -first.actualFps, -first.width,
                                                           -first.height, -first.descriptorFps,
                                                           first.overrideInterval} <
           std::tuple<long long, int, int, int, int, bool>{-secondPixels, -second.actualFps, -second.width,
                                                           -second.height, -second.descriptorFps,
                                                           second.overrideInterval};
  });
  return freshProfiles;
}

inline const CameraStreamProfile *recommendedCameraStreamProfile(
    const std::vector<CameraStreamProfile> &profiles, const CameraSpec &rolePreset) {
  const auto exact = std::find_if(profiles.begin(), profiles.end(), [&rolePreset](const auto &profile) {
    return cameraStreamProfileValid(profile) && profile.width == rolePreset.width &&
           profile.height == rolePreset.height && profile.descriptorFps == rolePreset.descriptorFps &&
           profile.actualFps == rolePreset.actualFps && profile.overrideInterval == rolePreset.overrideInterval;
  });
  if (exact != profiles.end()) {
    return &*exact;
  }

  const CameraStreamProfile *best = nullptr;
  auto score = [&rolePreset](const CameraStreamProfile &profile) {
    const int dimensionDistance = std::abs(profile.width - rolePreset.width) +
                                  std::abs(profile.height - rolePreset.height);
    const long long pixels = static_cast<long long>(profile.width) * profile.height;
    return std::tuple<int, int, long long>{dimensionDistance, -profile.actualFps, -pixels};
  };
  for (const CameraStreamProfile &profile : profiles) {
    if (!cameraStreamProfileValid(profile)) {
      continue;
    }
    if (best == nullptr || score(profile) < score(*best)) {
      best = &profile;
    }
  }
  return best;
}

inline bool cameraSelectionConflicts(const QString &first, const QString &second) {
  return !first.isEmpty() && first == second;
}

inline bool cameraSpecsEquivalent(const CameraSpec &first, const CameraSpec &second) {
  return first.label == second.label && first.product == second.product && first.serial == second.serial &&
         first.vid == second.vid && first.pid == second.pid && first.width == second.width &&
         first.height == second.height && first.descriptorFps == second.descriptorFps &&
         first.actualFps == second.actualFps && first.overrideInterval == second.overrideInterval &&
         first.rotate180 == second.rotate180 && first.bandwidthFactor == second.bandwidthFactor &&
         first.bus == second.bus && first.address == second.address && first.matchIndex == second.matchIndex &&
         first.excludedDevices == second.excludedDevices &&
         first.dshowDevicePath == second.dshowDevicePath &&
         first.hardwareKit == second.hardwareKit &&
         first.cameraModel == second.cameraModel &&
         first.backend == second.backend;
}

} // namespace etcap
