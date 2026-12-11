#include "camera_capture.h"

#include "camera_backend.hpp"
#include "camera_reconnect_policy.h"
#include "camera_selection_policy.h"
#include "dshow_native_backend.hpp"
#include "recording_sequence_policy.h"

#include <libuvc/libuvc.h>

#include <QtCore/QLoggingCategory>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <tuple>
#include <utility>

namespace {

Q_LOGGING_CATEGORY(kCameraLog, "camera")

constexpr int kDetachKernelDriver = 0;
constexpr int kReconnectRetryIntervalMs = 2000;
constexpr int kReconnectPollIntervalMs = 20;
constexpr double kStreamStallTimeoutSeconds = 3.0;
constexpr std::size_t kMaxTrackedRecordingFrameStates = 4096U;

std::string readEnvVar(const char *name) {
  if (name == nullptr || *name == '\0') {
    return {};
  }
#ifdef _WIN32
  char *value = nullptr;
  size_t length = 0;
  if (_dupenv_s(&value, &length, name) != 0 || value == nullptr) {
    return {};
  }
  std::string result(value);
  std::free(value);
  return result;
#else
  const char *value = std::getenv(name);
  return value == nullptr ? std::string{} : std::string(value);
#endif
}

std::string lowerTrimmed(const std::string &raw) {
  std::string out;
  out.reserve(raw.size());
  for (char ch : raw) {
    if (!std::isspace(static_cast<unsigned char>(ch))) {
      out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
  }
  return out;
}

double timevalSeconds(const timeval &value) {
  return static_cast<double>(value.tv_sec) + static_cast<double>(value.tv_usec) / 1'000'000.0;
}

std::string safeString(const char *value) {
  return value == nullptr ? std::string{} : std::string{value};
}

int intervalToFps(std::uint32_t interval) {
  return interval == 0 ? 0 : static_cast<int>((10'000'000U + interval / 2U) / interval);
}

void addStreamProfile(std::vector<etcap::CameraStreamProfile> &profiles, int width, int height,
                      std::uint32_t interval) {
  const int fps = intervalToFps(interval);
  const etcap::CameraStreamProfile candidate{width, height, fps, fps, false};
  if (!etcap::cameraStreamProfileValid(candidate)) {
    return;
  }
  const QString key = etcap::cameraStreamProfileKey(candidate);
  const bool duplicate = std::any_of(profiles.begin(), profiles.end(), [&key](const auto &profile) {
    return etcap::cameraStreamProfileKey(profile) == key;
  });
  if (!duplicate) {
    profiles.push_back(candidate);
  }
}

void addProfilesFromHandle(uvc_device_handle_t *handle,
                           std::vector<etcap::CameraStreamProfile> &profiles) {
  for (const uvc_format_desc_t *format = uvc_get_format_descs(handle); format != nullptr;
       format = format->next) {
    if (format->bDescriptorSubtype != UVC_VS_FORMAT_MJPEG) {
      continue;
    }
    for (const uvc_frame_desc_t *frame = format->frame_descs; frame != nullptr; frame = frame->next) {
      addStreamProfile(profiles, frame->wWidth, frame->wHeight, frame->dwDefaultFrameInterval);
      if (frame->intervals != nullptr) {
        for (const std::uint32_t *interval = frame->intervals; *interval != 0; ++interval) {
          addStreamProfile(profiles, frame->wWidth, frame->wHeight, *interval);
        }
      } else {
        addStreamProfile(profiles, frame->wWidth, frame->wHeight, frame->dwMinFrameInterval);
        addStreamProfile(profiles, frame->wWidth, frame->wHeight, frame->dwMaxFrameInterval);
      }
    }
  }
}

std::string uvcError(const std::string &step, uvc_error_t result) {
  std::ostringstream out;
  out << step << ": " << uvc_strerror(result) << " (" << result << ")";
  return out.str();
}

std::vector<etcap::CameraDeviceInfo> enumerateDirectShowCameraDevices() {
  std::vector<etcap::CameraDeviceInfo> result;
#ifdef _WIN32
  auto nativeDevices = etcap::enumerateNativeDirectShowDevices();
  std::sort(nativeDevices.begin(), nativeDevices.end(),
            [](const etcap::NativeDirectShowDevice &a, const etcap::NativeDirectShowDevice &b) {
              const std::string pathA = etcap::canonicalDirectShowDevicePath(a.devicePath);
              const std::string pathB = etcap::canonicalDirectShowDevicePath(b.devicePath);
              return std::tie(a.vid, a.pid, pathA) < std::tie(b.vid, b.pid, pathB);
            });
  int address = 1;
  std::string filteredSignature;
  std::vector<QString> filteredWarnings;
  for (const auto &dev : nativeDevices) {
    if (dev.devicePath.empty() ||
        (!result.empty() &&
         etcap::sameDirectShowDevicePath(result.back().dshowDevicePath, dev.devicePath))) {
      continue;
    }
    const bool knownGlasses = etcap::isKnownGlassesDevice(dev.vid, dev.pid);
    const bool hasMjpg = !dev.mjpgModes.empty();
    // Keep known glasses devices AND any USB camera exposing MJPG capabilities
    // so alternate scene camera batches can be matched by capability or chosen manually.
    if (!knownGlasses && !hasMjpg) {
      if (!dev.probeError.empty()) {
        const QString msg =
            QStringLiteral("Filtered out DirectShow device %1:%2 \"%3\" (knownGlasses=0, mjpg=0, probeErr=%4)")
                .arg(dev.vid, 4, 16, QLatin1Char('0'))
                .arg(dev.pid, 4, 16, QLatin1Char('0'))
                .arg(QString::fromStdString(dev.friendlyName),
                     QString::fromStdString(dev.probeError));
        filteredSignature += msg.toStdString();
        filteredSignature.push_back('\n');
        filteredWarnings.push_back(msg);
      }
      continue;
    }
    etcap::CameraDeviceInfo info;
    info.product = dev.friendlyName;
    info.serial = "";
    info.vid = static_cast<int>(dev.vid);
    info.pid = static_cast<int>(dev.pid);
    info.bus = 1;
    info.address = address++;
    info.dshowDevicePath = dev.devicePath;
    info.hardwareKit = etcap::classifyHardwareKit(dev.vid, dev.pid);
    info.cameraModel = etcap::classifyCameraByVidPid(dev.vid, dev.pid);
    info.backend = etcap::CaptureBackend::DirectShowNative;
    info.probeError = dev.probeError;
    info.probeElapsedMs = dev.probeElapsedMs;
    for (const auto &mode : dev.mjpgModes) {
      const bool isProEye240 =
          (dev.vid == etcap::kProEyeCameraVid &&
           (dev.pid == etcap::kProEyeCameraPid || dev.pid == etcap::kProIr1CameraPid ||
            dev.pid == etcap::kProIr2CameraPid) &&
           mode.width == 640 && mode.height == 480 && mode.fps == 24);
      info.mjpgProfiles.push_back(etcap::CameraStreamProfile{
          mode.width, mode.height, mode.fps, isProEye240 ? 240 : mode.fps, isProEye240});
    }
    if (info.cameraModel == etcap::CameraModel::Unknown) {
      if (etcap::deviceHasMjpgMode(info, 1920, 1080) || etcap::deviceHasAnyHdMjpgMode(info)) {
        info.cameraModel = etcap::CameraModel::Scene;
      }
    }
    result.push_back(std::move(info));
  }
  {
    static std::mutex s_filteredLogMutex;
    static std::string s_lastFilteredSig;
    std::lock_guard<std::mutex> lock(s_filteredLogMutex);
    if (filteredSignature != s_lastFilteredSig) {
      s_lastFilteredSig = filteredSignature;
      for (const QString &msg : filteredWarnings) {
        qCWarning(kCameraLog).noquote() << msg;
      }
    }
  }
#endif
  return result;
}

std::vector<etcap::CameraDeviceInfo> enumerateLibUvcCameraDevices() {
  std::vector<etcap::CameraDeviceInfo> result;
  uvc_context_t *context = nullptr;
  if (uvc_init(&context, nullptr) != UVC_SUCCESS || context == nullptr) {
    return result;
  }
  uvc_device_t **devices = nullptr;
  if (uvc_get_device_list(context, &devices) != UVC_SUCCESS || devices == nullptr) {
    uvc_exit(context);
    return result;
  }
  for (int index = 0; devices[index] != nullptr; ++index) {
    uvc_device_descriptor_t *descriptor = nullptr;
    if (uvc_get_device_descriptor(devices[index], &descriptor) != UVC_SUCCESS || descriptor == nullptr) {
      continue;
    }
    const uint16_t vid = descriptor->idVendor;
    const uint16_t pid = descriptor->idProduct;
    if (!etcap::isKnownGlassesDevice(vid, pid)) {
      uvc_free_device_descriptor(descriptor);
      continue;
    }
    etcap::CameraDeviceInfo info;
    info.product = safeString(descriptor->product);
    info.serial = safeString(descriptor->serialNumber);
    info.vid = static_cast<int>(vid);
    info.pid = static_cast<int>(pid);
    info.bus = static_cast<int>(uvc_get_bus_number(devices[index]));
    info.address = static_cast<int>(uvc_get_device_address(devices[index]));
    info.hardwareKit = etcap::classifyHardwareKit(vid, pid);
    info.cameraModel = etcap::classifyCameraByVidPid(vid, pid);
    info.backend = etcap::CaptureBackend::LibUvc;
    result.push_back(std::move(info));
    uvc_free_device_descriptor(descriptor);
  }
  uvc_free_device_list(devices, 1);
  uvc_exit(context);
  std::sort(result.begin(), result.end(),
            [](const etcap::CameraDeviceInfo &first, const etcap::CameraDeviceInfo &second) {
              return std::tie(first.bus, first.address, first.vid, first.pid, first.serial) <
                     std::tie(second.bus, second.address, second.vid, second.pid, second.serial);
            });
  return result;
}

} // namespace

CameraSpec scene1080pCameraSpec() {
  CameraSpec spec;
  spec.label = "Scene";
  spec.product = "USB Camera";
  spec.vid = etcap::kLiteSceneCameraVid;
  spec.pid = etcap::kLiteSceneCameraPid;
  spec.width = 1920;
  spec.height = 1080;
  spec.descriptorFps = 30;
  spec.actualFps = 30;
  spec.overrideInterval = false;
  spec.rotate180 = false;
  spec.bandwidthFactor = 2.0f;
  spec.hardwareKit = etcap::HardwareKit::ThreeUsbLite;
  spec.cameraModel = etcap::CameraModel::Scene;
  spec.backend = etcap::preferNativeDirectShowCapture() ? etcap::CaptureBackend::DirectShowNative
                                                        : etcap::CaptureBackend::LibUvc;
  return spec;
}

CameraSpec leftEyeCameraSpec() {
  CameraSpec spec;
  spec.label = "Left Eye";
  spec.product = "USB 2.0 Camera";
  spec.vid = etcap::kLiteEyeCameraVid;
  spec.pid = etcap::kLiteEyeCameraPid;
  spec.width = 640;
  spec.height = 480;
  spec.descriptorFps = 30;
  spec.actualFps = 30;
  spec.overrideInterval = false;
  spec.rotate180 = true;
  spec.bandwidthFactor = 2.0f;
  spec.matchIndex = etcap::automaticEyeCameraMatchIndex(false, etcap::kLiteDefaultEyeChannelsSwapped);
  spec.hardwareKit = etcap::HardwareKit::ThreeUsbLite;
  spec.cameraModel = etcap::CameraModel::LiteEye30;
  spec.backend = etcap::preferNativeDirectShowCapture() ? etcap::CaptureBackend::DirectShowNative
                                                        : etcap::CaptureBackend::LibUvc;
  return spec;
}

CameraSpec rightEyeCameraSpec() {
  CameraSpec spec;
  spec.label = "Right Eye";
  spec.product = "USB 2.0 Camera";
  spec.vid = etcap::kLiteEyeCameraVid;
  spec.pid = etcap::kLiteEyeCameraPid;
  spec.width = 640;
  spec.height = 480;
  spec.descriptorFps = 30;
  spec.actualFps = 30;
  spec.overrideInterval = false;
  spec.rotate180 = false;
  spec.bandwidthFactor = 2.0f;
  spec.matchIndex = etcap::automaticEyeCameraMatchIndex(true, etcap::kLiteDefaultEyeChannelsSwapped);
  spec.hardwareKit = etcap::HardwareKit::ThreeUsbLite;
  spec.cameraModel = etcap::CameraModel::LiteEye30;
  spec.backend = etcap::preferNativeDirectShowCapture() ? etcap::CaptureBackend::DirectShowNative
                                                        : etcap::CaptureBackend::LibUvc;
  return spec;
}

CameraSpec liteLeftEye120CameraSpec() {
  CameraSpec spec = leftEyeCameraSpec();
  spec.width = 320;
  spec.height = 240;
  spec.descriptorFps = 120;
  spec.actualFps = 120;
  return spec;
}

CameraSpec liteRightEye120CameraSpec() {
  CameraSpec spec = rightEyeCameraSpec();
  spec.width = 320;
  spec.height = 240;
  spec.descriptorFps = 120;
  spec.actualFps = 120;
  return spec;
}

CameraSpec proV1Scene1080pCameraSpec() {
  CameraSpec spec;
  spec.label = "Scene";
  spec.product = "";
  spec.vid = etcap::kProV1SceneCameraVid;
  spec.pid = etcap::kProV1SceneCameraPid;
  spec.width = 1920;
  spec.height = 1080;
  spec.descriptorFps = 30;
  spec.actualFps = 30;
  spec.overrideInterval = false;
  spec.rotate180 = false;
  spec.bandwidthFactor = 1.0f;
  spec.hardwareKit = etcap::HardwareKit::ProV1;
  spec.cameraModel = etcap::CameraModel::Scene;
  spec.backend = etcap::preferNativeDirectShowCapture() ? etcap::CaptureBackend::DirectShowNative
                                                        : etcap::CaptureBackend::LibUvc;
  return spec;
}

CameraSpec proV1RightEyeCameraSpec() {
  CameraSpec spec;
  spec.label = "Right Eye";
  spec.product = "";
  spec.vid = etcap::kProV1EyeCameraVid;
  spec.pid = etcap::kProV1EyeCameraPid;
  spec.width = 640;
  spec.height = 480;
  spec.descriptorFps = 24;
  spec.actualFps = 240;
  spec.overrideInterval = true;
  spec.rotate180 = false;
  spec.bandwidthFactor = 1.0f;
  spec.hardwareKit = etcap::HardwareKit::ProV1;
  spec.cameraModel = etcap::CameraModel::ProEye240;
  spec.backend = etcap::preferNativeDirectShowCapture() ? etcap::CaptureBackend::DirectShowNative
                                                        : etcap::CaptureBackend::LibUvc;
  return spec;
}

CameraSpec proScene1080pCameraSpec() {
  CameraSpec spec;
  spec.label = "Scene";
  spec.product = "RGB FHD CAM0";
  spec.vid = etcap::kProSceneCameraVid;
  spec.pid = etcap::kProSceneCameraPid;
  spec.width = 1920;
  spec.height = 1080;
  spec.descriptorFps = 30;
  spec.actualFps = 30;
  spec.overrideInterval = false;
  spec.rotate180 = false;
  spec.bandwidthFactor = 1.0f;
  spec.hardwareKit = etcap::HardwareKit::OneToThreePro;
  spec.cameraModel = etcap::CameraModel::Scene;
  spec.backend = etcap::preferNativeDirectShowCapture() ? etcap::CaptureBackend::DirectShowNative
                                                        : etcap::CaptureBackend::LibUvc;
  return spec;
}

CameraSpec proLeftEyeCameraSpec() {
  CameraSpec spec;
  spec.label = "Left Eye";
  spec.product = "IR CAM1";
  spec.vid = etcap::kProEyeCameraVid;
  spec.pid = etcap::kProIr1CameraPid;
  spec.width = 640;
  spec.height = 480;
  spec.descriptorFps = 24;
  spec.actualFps = 240;
  spec.overrideInterval = true;
  spec.rotate180 = true;
  spec.bandwidthFactor = 1.0f;
  spec.hardwareKit = etcap::HardwareKit::OneToThreePro;
  spec.cameraModel = etcap::CameraModel::ProEye240;
  spec.backend = etcap::preferNativeDirectShowCapture() ? etcap::CaptureBackend::DirectShowNative
                                                        : etcap::CaptureBackend::LibUvc;
  return spec;
}

CameraSpec proRightEyeCameraSpec() {
  CameraSpec spec;
  spec.label = "Right Eye";
  spec.product = "IR CAM2";
  spec.vid = etcap::kProEyeCameraVid;
  spec.pid = etcap::kProIr2CameraPid;
  spec.width = 640;
  spec.height = 480;
  spec.descriptorFps = 24;
  spec.actualFps = 240;
  spec.overrideInterval = true;
  spec.rotate180 = false;
  spec.bandwidthFactor = 1.0f;
  spec.hardwareKit = etcap::HardwareKit::OneToThreePro;
  spec.cameraModel = etcap::CameraModel::ProEye240;
  spec.backend = etcap::preferNativeDirectShowCapture() ? etcap::CaptureBackend::DirectShowNative
                                                        : etcap::CaptureBackend::LibUvc;
  return spec;
}

CameraSpec disabledCameraSpec(const std::string &label) {
  CameraSpec spec;
  spec.label = label;
  return spec;
}

namespace etcap {

bool preferNativeDirectShowCapture() {
#ifdef _WIN32
  const std::string requested = lowerTrimmed(readEnvVar("ETCAP_CAPTURE_BACKEND"));
  if (requested == "libuvc") {
    return false;
  }
  return true;
#else
  return false;
#endif
}

std::vector<CameraDeviceInfo> enumerateCameraDevices() {
  const std::string requested = lowerTrimmed(readEnvVar("ETCAP_CAPTURE_BACKEND"));
  if (requested == "libuvc") {
    return enumerateLibUvcCameraDevices();
  }
#ifdef _WIN32
  // On Windows, DirectShow native capture is the primary backend for all usbvideo
  // kits. Never fall back blindly to libuvc when DirectShow returns empty during USB hot-plug.
  return enumerateDirectShowCameraDevices();
#else
  return enumerateLibUvcCameraDevices();
#endif
}

std::vector<CameraStreamProfile> enumerateCameraStreamProfiles(const CameraDeviceInfo &device) {
  std::vector<CameraStreamProfile> profiles;
  if (device.backend == CaptureBackend::DirectShowNative) {
    if (!device.mjpgProfiles.empty()) {
      return device.mjpgProfiles;
    }
    if (device.vid == kProSceneCameraVid && device.pid == kProSceneCameraPid) {
      profiles.push_back(CameraStreamProfile{1920, 1080, 30, 30, false});
    } else if (device.vid == kProEyeCameraVid &&
               (device.pid == kProIr1CameraPid || device.pid == kProIr2CameraPid ||
                device.pid == kProEyeCameraPid)) {
      profiles.push_back(CameraStreamProfile{640, 480, 24, 240, true});
    } else if ((device.vid == kLiteSceneCameraVid && device.pid == kLiteSceneCameraPid) ||
               (device.vid == kLegacySceneCameraVid && device.pid == kLegacySceneCameraPid)) {
      profiles.push_back(CameraStreamProfile{1920, 1080, 30, 30, false});
    } else if (device.vid == kLiteEyeCameraVid && device.pid == kLiteEyeCameraPid) {
      profiles.push_back(CameraStreamProfile{640, 480, 30, 30, false});
      profiles.push_back(CameraStreamProfile{320, 240, 120, 120, false});
    } else {
      profiles.push_back(CameraStreamProfile{1920, 1080, 30, 30, false});
      profiles.push_back(CameraStreamProfile{1280, 720, 30, 30, false});
    }
    return profiles;
  }

  uvc_context_t *context = nullptr;
  if (uvc_init(&context, nullptr) != UVC_SUCCESS || context == nullptr) {
    return profiles;
  }
  uvc_device_t **devices = nullptr;
  if (uvc_get_device_list(context, &devices) != UVC_SUCCESS || devices == nullptr) {
    uvc_exit(context);
    return profiles;
  }

  uvc_device_t *matched = nullptr;
  for (int index = 0; devices[index] != nullptr && matched == nullptr; ++index) {
    uvc_device_descriptor_t *descriptor = nullptr;
    if (uvc_get_device_descriptor(devices[index], &descriptor) != UVC_SUCCESS || descriptor == nullptr) {
      continue;
    }
    const bool matches = static_cast<int>(descriptor->idVendor) == device.vid &&
                         static_cast<int>(descriptor->idProduct) == device.pid &&
                         static_cast<int>(uvc_get_bus_number(devices[index])) == device.bus &&
                         static_cast<int>(uvc_get_device_address(devices[index])) == device.address &&
                         (device.serial.empty() || safeString(descriptor->serialNumber) == device.serial);
    uvc_free_device_descriptor(descriptor);
    if (matches) {
      matched = devices[index];
      uvc_ref_device(matched);
    }
  }
  uvc_free_device_list(devices, 1);

  if (matched != nullptr) {
    for (int subdevice = 0; subdevice < 4; ++subdevice) {
      uvc_device_handle_t *handle = nullptr;
      if (uvc_open_subdevice(matched, &handle, kDetachKernelDriver, subdevice) == UVC_SUCCESS &&
          handle != nullptr) {
        addProfilesFromHandle(handle, profiles);
        uvc_close(handle);
      }
    }
    uvc_unref_device(matched);
  }
  uvc_exit(context);

  if (device.vid == kProEyeCameraVid &&
      (device.pid == kProEyeCameraPid || device.pid == kProIr1CameraPid || device.pid == kProIr2CameraPid)) {
    const CameraStreamProfile pro240{640, 480, 24, 240, true};
    const QString proKey = cameraStreamProfileKey(pro240);
    const bool exists = std::any_of(profiles.begin(), profiles.end(), [&proKey](const auto &profile) {
      return cameraStreamProfileKey(profile) == proKey;
    });
    if (!exists) {
      profiles.push_back(pro240);
    }
  }

  return mergedCameraStreamProfiles(std::move(profiles), {});
}

} // namespace etcap

struct CameraCapture::MatchedDevice {
  uvc_device_t *device = nullptr;
  std::string error;
};

CameraCapture::CameraCapture(CameraSpec spec) : spec_(std::move(spec)) {}

CameraCapture::~CameraCapture() {
  stop();
}

void CameraCapture::start() {
  if (!enabled() || running_.exchange(true)) {
    return;
  }
  streamThread_ = std::thread([this] { runSafely(); });
}

void CameraCapture::stop() {
  stopRecording();
  running_.store(false);
  if (streamThread_.joinable()) {
    streamThread_.join();
  }
}

void CameraCapture::restart() {
  stop();
  start();
}

void CameraCapture::setSpec(CameraSpec spec) {
  stop();
  spec_ = std::move(spec);
  std::lock_guard<std::mutex> lock(frameMutex_);
  snapshot_ = Snapshot{};
  fpsCount_.store(0);
  fps_.store(0.0);
  lastFrameSeconds_.store(0.0);
  fpsStartSeconds_ = 0.0;
}

Snapshot CameraCapture::snapshot() const {
  std::lock_guard<std::mutex> lock(frameMutex_);
  Snapshot copy = snapshot_;
  copy.fps = fps_.load();
  return copy;
}

const CameraSpec &CameraCapture::spec() const noexcept { return spec_; }

bool CameraCapture::enabled() const noexcept {
  return spec_.vid > 0 && spec_.pid > 0 && spec_.width > 0 && spec_.height > 0;
}

bool CameraCapture::isRunning() const noexcept { return running_.load(); }

bool CameraCapture::startRecording(const std::filesystem::path &mjpegPath) {
  stopRecording();
  {
    std::lock_guard<std::mutex> lock(recordStateMutex_);
    recordingFrameWriteStates_.clear();
    recordingFrameWriteOrder_.clear();
    lastQualityStats_ = {};
  }
  const double expectedFps = spec_.actualFps > 0 ? static_cast<double>(spec_.actualFps) : 30.0;
  const bool authoritative = (spec_.backend == etcap::CaptureBackend::LibUvc);
  const bool ok = asyncRecorder_.start(
      mjpegPath, expectedFps, authoritative,
      [this](uint32_t seq, etcap::RecorderWriteState state) {
        RecordingFrameWriteState mapped = RecordingFrameWriteState::Written;
        switch (state) {
        case etcap::RecorderWriteState::Written:
          mapped = RecordingFrameWriteState::Written;
          break;
        case etcap::RecorderWriteState::DroppedByQueue:
          mapped = RecordingFrameWriteState::DroppedByWriterQueue;
          break;
        case etcap::RecorderWriteState::WriteFailed:
          mapped = RecordingFrameWriteState::WriteFailed;
          break;
        }
        std::lock_guard<std::mutex> lock(recordStateMutex_);
        setRecordingFrameWriteStateLocked(seq, mapped);
      });
  if (!ok) {
    setError("Could not open recording files for " + spec_.label);
    return false;
  }
  recording_.store(true, std::memory_order_release);
  return true;
}

void CameraCapture::finishRecordingInput() {
  recording_.store(false, std::memory_order_release);
  asyncRecorder_.finishInput();
}

void CameraCapture::stopRecording() {
  recording_.store(false, std::memory_order_release);
  asyncRecorder_.stop();
  std::lock_guard<std::mutex> lock(recordStateMutex_);
  lastQualityStats_ = asyncRecorder_.lastStats();
  lastQualityStats_.backend = etcap::captureBackendName(spec_.backend);
}

bool CameraCapture::isRecording() const noexcept { return recording_.load(); }

RecordingStats CameraCapture::recordingStats() const {
  RecordingStats stats;
  stats.queuedBytes = asyncRecorder_.queuedBytes();
  stats.writtenFrames = asyncRecorder_.writtenFrames();
  stats.droppedByWriterQueue = asyncRecorder_.droppedByQueue();
  stats.failedWrites = asyncRecorder_.failedWrites();
  stats.sequenceDiscontinuities = asyncRecorder_.sequenceDiscontinuities();
  return stats;
}

etcap::ChannelQualityStats CameraCapture::lastQualityStats() const {
  std::lock_guard<std::mutex> lock(recordStateMutex_);
  return lastQualityStats_;
}

RecordingFrameWriteState CameraCapture::recordingFrameWriteState(uint32_t sequence) const {
  std::lock_guard<std::mutex> lock(recordStateMutex_);
  const auto found = recordingFrameWriteStates_.find(sequence);
  return found == recordingFrameWriteStates_.end() ? RecordingFrameWriteState::Unavailable
                                                   : found->second;
}

void CameraCapture::uvcFrameCallback(uvc_frame_t *frame, void *userPtr) {
  auto *self = static_cast<CameraCapture *>(userPtr);
  if (self == nullptr || frame == nullptr || frame->data == nullptr || frame->data_bytes == 0) {
    return;
  }
  const double steady = etcap::nowSteadySeconds();
  const double wallUtc = etcap::nowWallUtcSeconds();
  const double captureSec = timevalSeconds(frame->capture_time);
  const bool hasCapture = captureSec > 0.0;
  self->onRawFrame(static_cast<const char *>(frame->data), frame->data_bytes,
                   frame->width, frame->height, frame->sequence, true,
                   steady, wallUtc, captureSec, hasCapture);
}

void CameraCapture::runSafely() {
  try {
    qCInfo(kCameraLog).noquote()
        << QStringLiteral("[%1] Capture thread start (backend=%2, vid:pid=%3:%4, req=%5x%6@%7, pinnedPath=%8)")
               .arg(QString::fromStdString(spec_.label),
                    QString::fromLatin1(etcap::captureBackendName(spec_.backend)))
               .arg(spec_.vid, 4, 16, QLatin1Char('0'))
               .arg(spec_.pid, 4, 16, QLatin1Char('0'))
               .arg(spec_.width)
               .arg(spec_.height)
               .arg(spec_.descriptorFps)
               .arg(spec_.dshowDevicePath.empty() ? QStringLiteral("<auto>")
                                                  : QString::fromStdString(spec_.dshowDevicePath));
    if (spec_.backend == etcap::CaptureBackend::DirectShowNative) {
      runDirectShow();
    } else {
      runLibUvc();
    }
    qCInfo(kCameraLog).noquote()
        << QStringLiteral("[%1] Capture thread exited cleanly")
               .arg(QString::fromStdString(spec_.label));
  } catch (const std::exception &ex) {
    qCWarning(kCameraLog).noquote()
        << QStringLiteral("[%1] Camera thread exception: %2")
               .arg(QString::fromStdString(spec_.label), QString::fromUtf8(ex.what()));
    setError(std::string("Camera thread exception: ") + ex.what());
  } catch (...) {
    qCWarning(kCameraLog).noquote()
        << QStringLiteral("[%1] Camera thread failed with unknown exception")
               .arg(QString::fromStdString(spec_.label));
    setError("Camera thread failed with an unknown exception.");
  }
}

void CameraCapture::runDirectShow() {
#ifndef _WIN32
  runLibUvc();
#else
  int consecutiveFailures = 0;
  bool forceFreshEnumeration = false;
  int boundVid = spec_.vid;
  int boundPid = spec_.pid;
  const bool hasPinnedPath = !spec_.dshowDevicePath.empty();
  while (running_.load()) {
    std::string devicePath = forceFreshEnumeration ? std::string{} : spec_.dshowDevicePath;
    int effectiveVid = boundVid != 0 ? boundVid : spec_.vid;
    int effectivePid = boundPid != 0 ? boundPid : spec_.pid;
    const bool usedCachedPath = !devicePath.empty();
    if (devicePath.empty()) {
      const double enumStartSec = etcap::nowSteadySeconds();
      const auto devices = enumerateDirectShowCameraDevices();
      const double enumElapsedMs = (etcap::nowSteadySeconds() - enumStartSec) * 1000.0;
      const etcap::CameraDeviceInfo *matched = nullptr;
      if (hasPinnedPath) {
        for (const auto &dev : devices) {
          if (etcap::sameDirectShowDevicePath(dev.dshowDevicePath, spec_.dshowDevicePath)) {
            matched = &dev;
            break;
          }
        }
      }
      if (matched == nullptr) {
        std::vector<etcap::CameraDeviceInfo> candidates;
        if (forceFreshEnumeration && boundVid != 0 && boundPid != 0) {
          for (const auto &dev : devices) {
            if (dev.vid == boundVid && dev.pid == boundPid) {
              candidates.push_back(dev);
            }
          }
        }
        const auto &pool = (forceFreshEnumeration && boundVid != 0 && boundPid != 0)
                               ? candidates
                               : devices;
        CameraSpec searchSpec = spec_;
        if (forceFreshEnumeration) {
          searchSpec.dshowDevicePath.clear();
          searchSpec.bus = 0;
          searchSpec.address = 0;
        }
        matched = etcap::cameraDeviceForSpec(pool, searchSpec);
      }
      if (matched != nullptr) {
        devicePath = matched->dshowDevicePath;
        effectiveVid = matched->vid;
        effectivePid = matched->pid;
        if (boundVid == 0 && boundPid == 0 && matched->vid != 0 && matched->pid != 0) {
          boundVid = matched->vid;
          boundPid = matched->pid;
        }
        qCInfo(kCameraLog).noquote()
            << QStringLiteral("[%1] Fresh enum matched %2:%3 \"%4\" in %5 ms (candidates=%6, forceFresh=%7, path=%8)")
                   .arg(QString::fromStdString(spec_.label))
                   .arg(matched->vid, 4, 16, QLatin1Char('0'))
                   .arg(matched->pid, 4, 16, QLatin1Char('0'))
                   .arg(QString::fromStdString(matched->product))
                   .arg(enumElapsedMs, 0, 'f', 1)
                   .arg(devices.size())
                   .arg(forceFreshEnumeration ? 1 : 0)
                   .arg(QString::fromStdString(devicePath));
      } else {
        qCWarning(kCameraLog).noquote()
            << QStringLiteral("[%1] Fresh enum found NO match in %2 ms (candidates=%3, target=%4:%5, attempt=%6)")
                   .arg(QString::fromStdString(spec_.label))
                   .arg(enumElapsedMs, 0, 'f', 1)
                   .arg(devices.size())
                   .arg(spec_.vid, 4, 16, QLatin1Char('0'))
                   .arg(spec_.pid, 4, 16, QLatin1Char('0'))
                   .arg(consecutiveFailures + 1);
      }
    }
    if (devicePath.empty()) {
      forceFreshEnumeration = true;
      ++consecutiveFailures;
      setDisconnected(spec_.label + " camera not found (retrying self-check)");
      waitForReconnectRetry();
      continue;
    }

    etcap::CameraBackendConfig cfg;
    cfg.vid = effectiveVid;
    cfg.pid = effectivePid;
    cfg.serial = spec_.serial;
    cfg.dshowAltName = devicePath;
    cfg.width = spec_.width;
    cfg.height = spec_.height;
    cfg.descriptorFps = spec_.descriptorFps;
    cfg.actualFps = spec_.actualFps;
    cfg.overrideInterval = spec_.overrideInterval;
    cfg.bandwidthFactor = spec_.bandwidthFactor;
    cfg.label = spec_.label;

    etcap::NativeDirectShowBackend backend;
    std::string backendError;
    std::atomic<bool> receivedAnyFrame{false};
    std::atomic<bool> loggedFirstFrame{false};
    std::atomic<uint64_t> sessionFrameCount{0};
    const double openAttemptStartSeconds = etcap::nowSteadySeconds();
    std::atomic<double> streamRunReadySeconds{openAttemptStartSeconds};
    const bool started = backend.start(
        cfg,
        [this, &receivedAnyFrame, &loggedFirstFrame, &sessionFrameCount, &devicePath,
         openAttemptStartSeconds, &streamRunReadySeconds, usedCachedPath](const etcap::RawFrameView &view) {
          receivedAnyFrame.store(true, std::memory_order_relaxed);
          sessionFrameCount.fetch_add(1, std::memory_order_relaxed);
          if (!loggedFirstFrame.exchange(true, std::memory_order_acq_rel)) {
            const double runReady = streamRunReadySeconds.load(std::memory_order_acquire);
            const double afterRunMs = (view.steadySeconds - runReady) * 1000.0;
            const double totalMs = (view.steadySeconds - openAttemptStartSeconds) * 1000.0;
            qCInfo(kCameraLog).noquote()
                << QStringLiteral("[%1] First frame arrived: %2x%3 (%4 bytes), afterRun=%5 ms, totalOpen=%6 ms, cachedPath=%7")
                       .arg(QString::fromStdString(spec_.label))
                       .arg(view.width)
                       .arg(view.height)
                       .arg(view.bytes)
                       .arg(afterRunMs, 0, 'f', 1)
                       .arg(totalMs, 0, 'f', 1)
                       .arg(usedCachedPath ? 1 : 0);
          }
          // DirectShow sample time is graph-local; leave hasCaptureTime=false so
          // scene_gaze_export aligns Scene and Eye on the unified host steady_clock.
          onRawFrame(view.data, view.bytes, view.width, view.height, view.sequence, false,
                      view.steadySeconds, view.wallUtcSeconds, 0.0, false, devicePath);
        },
        [&backendError](const std::string &err) { backendError = err; });

    if (!started) {
      // Self-check failed to start: clear cached device path so next retry re-enumerates fresh PnP path.
      forceFreshEnumeration = true;
      ++consecutiveFailures;
      const std::string errMsg =
          backendError.empty() ? (spec_.label + " DirectShow start failed") : backendError;
      qCWarning(kCameraLog).noquote()
          << QStringLiteral("[%1] Stream open failed (attempt=%2, cachedPath=%3): %4")
                 .arg(QString::fromStdString(spec_.label))
                 .arg(consecutiveFailures)
                 .arg(usedCachedPath ? 1 : 0)
                 .arg(QString::fromStdString(errMsg));
      setDisconnected(errMsg);
      backend.stop();
      waitForReconnectRetry();
      continue;
    }

    {
      std::lock_guard<std::mutex> lock(frameMutex_);
      snapshot_.error.clear();
    }

    const double streamStartSeconds = etcap::nowSteadySeconds();
    streamRunReadySeconds.store(streamStartSeconds, std::memory_order_release);
    lastFrameSeconds_.store(streamStartSeconds);
    fpsStartSeconds_ = streamStartSeconds;
    fpsCount_.store(0);
    bool stalled = false;
    bool firstFrameTimedOut = false;

    while (running_.load()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      const double now = etcap::nowSteadySeconds();
      if (!receivedAnyFrame.load(std::memory_order_relaxed) &&
          (now - streamStartSeconds) >= kStreamStallTimeoutSeconds) {
        firstFrameTimedOut = true;
        stalled = true;
        break;
      }
      if (etcap::cameraStreamStalled(lastFrameSeconds_.load(), now, kStreamStallTimeoutSeconds)) {
        stalled = true;
        break;
      }
    }

    const double stopNow = etcap::nowSteadySeconds();
    backend.stop();
    if (stalled && running_.load()) {
      // Re-enumerate fresh device paths on stall or first-frame timeout.
      forceFreshEnumeration = true;
      ++consecutiveFailures;
      const uint64_t framesReceived = sessionFrameCount.load(std::memory_order_relaxed);
      if (firstFrameTimedOut) {
        qCWarning(kCameraLog).noquote()
            << QStringLiteral("[%1] First-frame self-check TIMEOUT after %2 s (limit=%3 s, cachedPath=%4, attempt=%5, path=%6)")
                   .arg(QString::fromStdString(spec_.label))
                   .arg(stopNow - streamStartSeconds, 0, 'f', 2)
                   .arg(kStreamStallTimeoutSeconds, 0, 'f', 1)
                   .arg(usedCachedPath ? 1 : 0)
                   .arg(consecutiveFailures)
                   .arg(QString::fromStdString(devicePath));
      } else {
        qCWarning(kCameraLog).noquote()
            << QStringLiteral("[%1] Stream STALLED after %2 frames (silent=%3 s, attempt=%4, path=%5)")
                   .arg(QString::fromStdString(spec_.label))
                   .arg(framesReceived)
                   .arg(stopNow - lastFrameSeconds_.load(), 0, 'f', 2)
                   .arg(consecutiveFailures)
                   .arg(QString::fromStdString(devicePath));
      }
      setDisconnected(firstFrameTimedOut
                          ? (spec_.label + " first-frame self-check timeout; re-enumerating...")
                          : (spec_.label + " camera disconnected; retrying..."));
      waitForReconnectRetry();
    } else {
      consecutiveFailures = 0;
      forceFreshEnumeration = false;
    }
  }
#endif
}

void CameraCapture::runLibUvc() {
  while (running_.load()) {
    uvc_context_t *context = nullptr;
    uvc_error_t ret = uvc_init(&context, nullptr);
    if (ret != UVC_SUCCESS) {
      setDisconnected(uvcError("uvc_init", ret));
      waitForReconnectRetry();
      continue;
    }

    MatchedDevice match = findUvcDevice(context);
    if (match.device == nullptr) {
      uvc_exit(context);
      setDisconnected(match.error);
      waitForReconnectRetry();
      continue;
    }

    uvc_stream_ctrl_t control{};
    uvc_device_handle_t *handle = openCompatibleSubdevice(match.device, &control);
    uvc_unref_device(match.device);
    if (handle == nullptr) {
      uvc_exit(context);
      waitForReconnectRetry();
      continue;
    }

    ret = uvc_start_streaming(handle, &control, &CameraCapture::uvcFrameCallback, this, 0,
                              kDetachKernelDriver);
    if (ret != UVC_SUCCESS) {
      setDisconnected(uvcError("uvc_start_streaming", ret));
      uvc_close(handle);
      uvc_exit(context);
      waitForReconnectRetry();
      continue;
    }

    {
      std::lock_guard<std::mutex> lock(frameMutex_);
      snapshot_.error.clear();
    }

    const double streamStartSeconds = etcap::nowSteadySeconds();
    lastFrameSeconds_.store(streamStartSeconds);
    fpsStartSeconds_ = streamStartSeconds;
    fpsCount_.store(0);
    bool stalled = false;

    while (running_.load()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      if (etcap::cameraStreamStalled(lastFrameSeconds_.load(), etcap::nowSteadySeconds(),
                                     kStreamStallTimeoutSeconds)) {
        stalled = true;
        break;
      }
    }

    uvc_stop_streaming(handle);
    uvc_close(handle);
    uvc_exit(context);
    if (stalled && running_.load()) {
      setDisconnected(spec_.label + " camera disconnected; retrying...");
      waitForReconnectRetry();
    }
  }
}

void CameraCapture::onRawFrame(const char *data, size_t bytes, uint32_t width, uint32_t height,
                                uint32_t rawSequence, bool sequenceAuthoritative,
                                double steadySec, double wallUtcSec,
                                double captureSec, bool hasCaptureTime,
                                std::string_view directShowDevicePath) {
  if (data == nullptr || bytes == 0) {
    return;
  }

  uint32_t seq = 0;
  double monotonicSteady = steadySec;
  {
    std::lock_guard<std::mutex> lock(frameMutex_);
    if (monotonicSteady <= lastMonotonicSteady_) {
      monotonicSteady = lastMonotonicSteady_ + 1e-5;
    }
    lastMonotonicSteady_ = monotonicSteady;
    seq = sequenceAuthoritative ? rawSequence : monotonicSequence_.fetch_add(1, std::memory_order_relaxed) + 1;
    if (sequenceAuthoritative) {
      monotonicSequence_.store(seq, std::memory_order_relaxed);
    }

    // Reuse QByteArray buffer capacity when possible to avoid allocator churn at 240fps.
    const qsizetype qBytes = static_cast<qsizetype>(bytes);
    if (snapshot_.jpeg.capacity() < qBytes) {
      snapshot_.jpeg.reserve(qBytes + 4096);
    }
    snapshot_.jpeg.resize(qBytes);
    std::memcpy(snapshot_.jpeg.data(), data, bytes);
    snapshot_.steadySeconds = monotonicSteady;
    snapshot_.captureSeconds = hasCaptureTime ? captureSec : 0.0;
    snapshot_.hasCaptureTime = hasCaptureTime;
    snapshot_.sequence = seq;
    snapshot_.width = width;
    snapshot_.height = height;
    snapshot_.bytes = bytes;
    snapshot_.hasFrame = true;
    snapshot_.error.clear();
    if (snapshot_.directShowDevicePath != directShowDevicePath) {
      snapshot_.directShowDevicePath.assign(directShowDevicePath);
    }
  }

  lastFrameSeconds_.store(monotonicSteady);
  if (fpsStartSeconds_ <= 0.0) {
    fpsStartSeconds_ = monotonicSteady;
  }
  const int count = fpsCount_.fetch_add(1) + 1;
  const double elapsed = monotonicSteady - fpsStartSeconds_;
  if (elapsed >= 1.0) {
    fps_.store(static_cast<double>(count) / elapsed);
    fpsCount_.store(0);
    fpsStartSeconds_ = monotonicSteady;
  }

  if (recording_.load(std::memory_order_acquire)) {
    {
      std::lock_guard<std::mutex> lock(recordStateMutex_);
      setRecordingFrameWriteStateLocked(seq, RecordingFrameWriteState::Pending);
    }
    const bool enqueued = asyncRecorder_.enqueue(
        data, bytes, width, height, seq, sequenceAuthoritative,
        monotonicSteady, wallUtcSec, hasCaptureTime ? captureSec : 0.0);
    if (!enqueued) {
      std::lock_guard<std::mutex> lock(recordStateMutex_);
      if (recordingFrameWriteStates_[seq] == RecordingFrameWriteState::Pending) {
        setRecordingFrameWriteStateLocked(seq, RecordingFrameWriteState::DroppedByWriterQueue);
      }
    }
  }
}

void CameraCapture::setError(const std::string &error) {
  std::lock_guard<std::mutex> lock(frameMutex_);
  snapshot_.error = error;
}

void CameraCapture::setDisconnected(const std::string &error) {
  fpsCount_.store(0);
  fps_.store(0.0);
  lastFrameSeconds_.store(0.0);
  fpsStartSeconds_ = 0.0;
  std::lock_guard<std::mutex> lock(frameMutex_);
  snapshot_.jpeg.clear();
  snapshot_.fps = 0.0;
  snapshot_.bytes = 0;
  snapshot_.hasFrame = false;
  snapshot_.hasCaptureTime = false;
  snapshot_.error = error;
}

void CameraCapture::waitForReconnectRetry() {
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(kReconnectRetryIntervalMs);
  while (running_.load() && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(kReconnectPollIntervalMs));
  }
}

CameraCapture::MatchedDevice CameraCapture::findUvcDevice(uvc_context_t *context) {
  uvc_device_t **devices = nullptr;
  uvc_error_t ret = uvc_get_device_list(context, &devices);
  if (ret != UVC_SUCCESS) {
    return {nullptr, uvcError("uvc_get_device_list", ret)};
  }

  struct Candidate {
    uvc_device_t *device = nullptr;
    etcap::CameraDeviceInfo info;
  };
  std::vector<Candidate> candidates;
  for (int index = 0; devices[index] != nullptr; ++index) {
    uvc_device_descriptor_t *descriptor = nullptr;
    if (uvc_get_device_descriptor(devices[index], &descriptor) != UVC_SUCCESS || descriptor == nullptr) {
      continue;
    }
    etcap::CameraDeviceInfo info;
    info.product = safeString(descriptor->product);
    info.serial = safeString(descriptor->serialNumber);
    info.vid = static_cast<int>(descriptor->idVendor);
    info.pid = static_cast<int>(descriptor->idProduct);
    info.bus = static_cast<int>(uvc_get_bus_number(devices[index]));
    info.address = static_cast<int>(uvc_get_device_address(devices[index]));
    info.backend = etcap::CaptureBackend::LibUvc;
    info.hardwareKit = etcap::classifyHardwareKit(descriptor->idVendor, descriptor->idProduct);
    uvc_free_device_descriptor(descriptor);
    if (etcap::cameraDeviceMatchesSpec(info, spec_)) {
      candidates.push_back(Candidate{devices[index], std::move(info)});
    }
  }

  std::sort(candidates.begin(), candidates.end(), [](const Candidate &a, const Candidate &b) {
    return std::pair<int, int>{a.info.bus, a.info.address} <
           std::pair<int, int>{b.info.bus, b.info.address};
  });

  uvc_device_t *matched = nullptr;
  const int requestedIndex = std::max(0, spec_.matchIndex);
  if (requestedIndex < static_cast<int>(candidates.size())) {
    matched = candidates[static_cast<std::size_t>(requestedIndex)].device;
    uvc_ref_device(matched);
  }
  uvc_free_device_list(devices, 1);

  if (matched == nullptr) {
    return {nullptr, spec_.label + " UVC device not found"};
  }
  return {matched, {}};
}

uvc_device_handle_t *CameraCapture::openCompatibleSubdevice(uvc_device_t *device,
                                                            uvc_stream_ctrl_t *control) {
  uvc_error_t lastOpenError = UVC_ERROR_NOT_FOUND;
  for (int subdevice = 0; subdevice < 4; ++subdevice) {
    uvc_device_handle_t *handle = nullptr;
    lastOpenError = uvc_open_subdevice(device, &handle, kDetachKernelDriver, subdevice);
    if (lastOpenError != UVC_SUCCESS || handle == nullptr) {
      continue;
    }
    if (configureUvcStream(handle, control, false)) {
      return handle;
    }
    uvc_close(handle);
  }
  setDisconnected(uvcError("uvc_open_subdevice", lastOpenError));
  return nullptr;
}

bool CameraCapture::configureUvcStream(uvc_device_handle_t *handle, uvc_stream_ctrl_t *control,
                                       bool reportError) {
  const uvc_error_t ret = uvc_get_stream_ctrl_format_size(
      handle, control, UVC_FRAME_FORMAT_MJPEG, spec_.width, spec_.height, spec_.descriptorFps,
      kDetachKernelDriver);
  if (ret != UVC_SUCCESS) {
    if (reportError) {
      setDisconnected(uvcError("uvc_get_stream_ctrl_format_size", ret));
    }
    return false;
  }
  if (spec_.overrideInterval && spec_.actualFps > 0) {
    control->dwFrameInterval = static_cast<uint32_t>(10'000'000 / spec_.actualFps);
  }
  if (spec_.bandwidthFactor > 0.0f) {
    control->dwMaxPayloadTransferSize =
        static_cast<uint32_t>(control->dwMaxPayloadTransferSize * spec_.bandwidthFactor);
  }
  return true;
}

void CameraCapture::setRecordingFrameWriteStateLocked(uint32_t sequence,
                                                      RecordingFrameWriteState state) {
  const auto existing = recordingFrameWriteStates_.find(sequence);
  if (existing == recordingFrameWriteStates_.end()) {
    recordingFrameWriteOrder_.push_back(sequence);
    recordingFrameWriteStates_.emplace(sequence, state);
  } else {
    existing->second = state;
  }
  while (recordingFrameWriteOrder_.size() > kMaxTrackedRecordingFrameStates) {
    const uint32_t oldest = recordingFrameWriteOrder_.front();
    recordingFrameWriteOrder_.pop_front();
    recordingFrameWriteStates_.erase(oldest);
  }
}
