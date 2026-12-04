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
  if ((device.vid == kProSceneCameraVid &&
       (device.pid == kProSceneCameraPid || device.pid == kProIr1CameraPid ||
        device.pid == kProIr2CameraPid || device.pid == kProEyeCameraPid)) ||
      (device.vid == kLiteSceneCameraVid && device.pid == kLiteSceneCameraPid) ||
      (device.vid == kLegacySceneCameraVid && device.pid == kLegacySceneCameraPid) ||
      (device.vid == kLiteEyeCameraVid && device.pid == kLiteEyeCameraPid)) {
    return false;
  }
  switch (device.vid) {
  case 0x174F:
  case 0x04F2:
  case 0x13D3:
  case 0x5986:
  case 0x0BDA:
  case 0x064E:
  case 0x1BCF:
  case 0x2B7E:
  case 0x30C9:
  case 0x3277:
  case 0x0408:
  case 0x05C8:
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

// 3-tier Pro V1 Scene matcher (strictly avoids stealing another plugged kit's scene camera):
//   Tier 1: Exact Pro V1 scene (0EDC:2B10).
//   Tier 2: External non-eye, non-built-in, non-other-kit UVC camera exposing 1920x1080 MJPG.
//   Tier 3: External non-eye, non-built-in, non-other-kit UVC camera exposing >= 1280x720 MJPG.
inline const CameraDeviceInfo *selectBestProV1SceneDevice(
    const std::vector<CameraDeviceInfo> &devices) {
  for (const CameraDeviceInfo &device : devices) {
    if (device.vid == kProV1SceneCameraVid && device.pid == kProV1SceneCameraPid) {
      return &device;
    }
  }
  if (selectBestProV1EyeDevice(devices) == nullptr) {
    return nullptr;
  }
  const auto isOtherKitScene = [](const CameraDeviceInfo &d) {
    return (d.vid == kProSceneCameraVid && d.pid == kProSceneCameraPid) ||
           (d.vid == kLiteSceneCameraVid && d.pid == kLiteSceneCameraPid);
  };
  const CameraDeviceInfo *best1080 = nullptr;
  int best1080FpsDelta = std::numeric_limits<int>::max();
  for (const CameraDeviceInfo &device : devices) {
    if (isProV1EyeCamera(device) || isKnownOtherGlassesEyeCamera(device) ||
        isBuiltInOrVirtualCamera(device) || isOtherKitScene(device)) {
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
    if (isProV1EyeCamera(device) || isKnownOtherGlassesEyeCamera(device) ||
        isBuiltInOrVirtualCamera(device) || isOtherKitScene(device)) {
      continue;
    }
    if (deviceHasAnyHdMjpgMode(device)) {
      return &device;
    }
  }
  return nullptr;
}

// Match the expected USB topology, not camera names or the order Windows enumerates them.
// An already selected, still complete kit takes precedence over newly attached kits.
// Supports Pro V2 (OneToThreePro), Pro V1 (with MJPG capability scene fallback), and 3-USB Lite.
inline HardwareKit autoSelectHardwareKit(const std::vector<CameraDeviceInfo> &devices,
                                        HardwareKit connectedKit, bool binocular) {
  const auto has = [&devices](int vid, int pid) {
    return std::any_of(devices.begin(), devices.end(), [vid, pid](const auto &device) {
      return device.vid == vid && device.pid == pid;
    });
  };
  const CameraDeviceInfo *firstLiteEye = nullptr;
  bool hasSecondLiteEye = false;
  for (const auto &device : devices) {
    if (device.vid != kLiteEyeCameraVid || device.pid != kLiteEyeCameraPid) {
      continue;
    }
    if (firstLiteEye == nullptr) {
      firstLiteEye = &device;
    } else if ((!device.dshowDevicePath.empty() && !firstLiteEye->dshowDevicePath.empty() &&
                !sameDirectShowDevicePath(device.dshowDevicePath, firstLiteEye->dshowDevicePath)) ||
               (device.dshowDevicePath.empty() != firstLiteEye->dshowDevicePath.empty()) ||
               (device.dshowDevicePath.empty() &&
                std::tie(device.bus, device.address) !=
                    std::tie(firstLiteEye->bus, firstLiteEye->address))) {
      hasSecondLiteEye = true;
    }
  }
  const bool proV2Ready = has(kProSceneCameraVid, kProSceneCameraPid) &&
                          has(kProEyeCameraVid, kProIr1CameraPid) &&
                          (!binocular || has(kProEyeCameraVid, kProIr2CameraPid));
  const bool proV1Ready = selectBestProV1EyeDevice(devices) != nullptr &&
                          selectBestProV1SceneDevice(devices) != nullptr;
  const bool liteReady = has(kLiteSceneCameraVid, kLiteSceneCameraPid) &&
                         firstLiteEye != nullptr && (!binocular || hasSecondLiteEye);
  if ((connectedKit == HardwareKit::OneToThreePro && proV2Ready) ||
      (connectedKit == HardwareKit::ProV1 && proV1Ready) ||
      (connectedKit == HardwareKit::ThreeUsbLite && liteReady)) {
    return connectedKit;
  }
  if (proV2Ready) return HardwareKit::OneToThreePro;
  if (proV1Ready) return HardwareKit::ProV1;
  if (liteReady) return HardwareKit::ThreeUsbLite;
  return HardwareKit::Unknown;
}

inline int automaticEyeCameraMatchIndex(bool rightEye, bool channelsSwapped = false) {
  const int normalIndex = rightEye ? 1 : 0;
  return channelsSwapped ? 1 - normalIndex : normalIndex;
}

inline bool isSupportedSceneCamera(const CameraDeviceInfo &device) {
  if ((device.vid == 0x10BB && device.pid == 0x2B08) ||
      (device.vid == 0x0EDC && device.pid == 0x2B10) ||
      (device.vid == 0x0BDE && device.pid == 0xB740)) {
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
  if (spec.hardwareKit != HardwareKit::Unknown &&
      device.hardwareKit != HardwareKit::Unknown &&
      spec.hardwareKit != device.hardwareKit) {
    return false;
  }
  const bool sameKitScene = spec.label == "Scene" && isSupportedSceneCamera(device) &&
                            (spec.hardwareKit == HardwareKit::Unknown ||
                             device.hardwareKit == HardwareKit::Unknown ||
                             device.hardwareKit == spec.hardwareKit);
  const bool knownEyeByVidPid =
      (spec.label == "Left Eye" || spec.label == "Right Eye") &&
      device.vid == spec.vid && device.pid == spec.pid &&
      (device.vid == 0x0C45 || device.vid == 0x0BDE);
  const bool productMatches = spec.product.empty() || device.product == spec.product ||
                              sameKitScene || knownEyeByVidPid;
  const bool serialMatches = spec.serial.empty() || device.serial == spec.serial;
  const bool vidMatches = device.vid == spec.vid || sameKitScene;
  const bool pidMatches = device.pid == spec.pid || sameKitScene;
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
  // For Pro V1 Scene in automatic mode, allow 3-tier MJPG capability matching across batches.
  if (spec.label == "Scene" && spec.hardwareKit == HardwareKit::ProV1 &&
      spec.dshowDevicePath.empty() && spec.bus == 0 && spec.address == 0 &&
      spec.serial.empty()) {
    if (const CameraDeviceInfo *bestScene = selectBestProV1SceneDevice(devices)) {
      return bestScene;
    }
  }
  std::vector<const CameraDeviceInfo *> matches;
  for (const CameraDeviceInfo &device : devices) {
    if (cameraDeviceMatchesSpec(device, spec)) {
      matches.push_back(&device);
    }
  }
  std::sort(matches.begin(), matches.end(), [](const CameraDeviceInfo *first, const CameraDeviceInfo *second) {
    return std::pair<int, int>{first->bus, first->address} <
           std::pair<int, int>{second->bus, second->address};
  });
  const int requestedIndex = std::max(0, spec.matchIndex);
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
