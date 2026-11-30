#include "uvc_camera_profiles.hpp"
#include <libuvc/libuvc.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <sstream>
#include <utility>

namespace etcap {
namespace {

constexpr int kDetachKernelDriver = 0;
constexpr int kSubdeviceProbeCount = 4;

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

bool envTruthy(const std::string &raw) {
  std::string normalized;
  normalized.reserve(raw.size());
  for (char ch : raw) {
    if (!std::isspace(static_cast<unsigned char>(ch))) {
      normalized.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
  }
  return normalized == "1" || normalized == "true" || normalized == "on" || normalized == "yes";
}

int intervalToFps(uint32_t interval) {
  return interval == 0 ? 0 : static_cast<int>((10000000u + interval / 2u) / interval);
}

std::string formatName(const uvc_format_desc_t *format) {
  if (format == nullptr) {
    return "UNKNOWN";
  }
  if (format->bDescriptorSubtype == UVC_VS_FORMAT_MJPEG) {
    return "MJPG";
  }
  if (format->bDescriptorSubtype == UVC_VS_FORMAT_UNCOMPRESSED) {
    char fourcc[5] = {static_cast<char>(format->fourccFormat[0]), static_cast<char>(format->fourccFormat[1]),
                      static_cast<char>(format->fourccFormat[2]), static_cast<char>(format->fourccFormat[3]), 0};
    return std::string(fourcc);
  }
  return "subtype-" + std::to_string(static_cast<int>(format->bDescriptorSubtype));
}

void appendFrameRate(std::vector<int> *rates, int fps) {
  if (rates == nullptr || fps <= 0 || std::find(rates->begin(), rates->end(), fps) != rates->end()) {
    return;
  }
  rates->push_back(fps);
}

bool modeSupportsFps(const UvcVideoMode &mode, int fps) {
  return mode.defaultFps == fps || std::find(mode.frameRates.begin(), mode.frameRates.end(), fps) != mode.frameRates.end();
}

} // namespace

static UvcCapabilities probeDeviceInCurrentContext(uvc_device_t *device) {
  UvcCapabilities capabilities;
  if (device == nullptr) {
    capabilities.error = "null UVC device";
    return capabilities;
  }

  uvc_error_t lastError = UVC_ERROR_NOT_FOUND;
  for (int subdevice = 0; subdevice < kSubdeviceProbeCount; ++subdevice) {
    uvc_device_handle_t *handle = nullptr;
    lastError = uvc_open_subdevice(device, &handle, kDetachKernelDriver, subdevice);
    if (lastError != UVC_SUCCESS) {
      continue;
    }

    capabilities.opened = true;
    capabilities.subdevice = subdevice;
    for (const uvc_format_desc_t *format = uvc_get_format_descs(handle); format != nullptr; format = format->next) {
      for (const uvc_frame_desc_t *frame = format->frame_descs; frame != nullptr; frame = frame->next) {
        UvcVideoMode mode;
        mode.mjpeg = format->bDescriptorSubtype == UVC_VS_FORMAT_MJPEG;
        mode.format = formatName(format);
        mode.width = frame->wWidth;
        mode.height = frame->wHeight;
        mode.defaultFps = intervalToFps(frame->dwDefaultFrameInterval);
        mode.maxFrameBytes = frame->dwMaxVideoFrameBufferSize;
        appendFrameRate(&mode.frameRates, mode.defaultFps);
        if (frame->intervals != nullptr) {
          for (const uint32_t *interval = frame->intervals; *interval != 0; ++interval) {
            appendFrameRate(&mode.frameRates, intervalToFps(*interval));
          }
        } else {
          appendFrameRate(&mode.frameRates, intervalToFps(frame->dwMinFrameInterval));
          appendFrameRate(&mode.frameRates, intervalToFps(frame->dwMaxFrameInterval));
        }
        capabilities.modes.push_back(std::move(mode));
      }
    }
    uvc_close(handle);
    break;
  }

  if (!capabilities.opened) {
    std::ostringstream error;
    error << "uvc_open_subdevice(0.." << (kSubdeviceProbeCount - 1) << "): " << uvc_strerror(lastError)
          << " (" << lastError << ")";
    capabilities.error = error.str();
  } else if (capabilities.modes.empty()) {
    capabilities.error = "no UVC video modes enumerated";
  }
  return capabilities;
}

UvcCapabilities probeUvcCapabilities(uvc_device_t *device) {
  UvcCapabilities capabilities;
  if (device == nullptr) {
    capabilities.error = "null UVC device";
    return capabilities;
  }

  // This vendored libuvc leaves its event-thread stop flag set after closing the last handle in a context. Probe in a
  // short-lived context so descriptor enumeration cannot poison the caller's later streaming context.
  const uint8_t targetBus = uvc_get_bus_number(device);
  const uint8_t targetAddress = uvc_get_device_address(device);
  uvc_context_t *probeContext = nullptr;
  uvc_error_t ret = uvc_init(&probeContext, nullptr);
  if (ret != UVC_SUCCESS) {
    capabilities.error = std::string("uvc_init: ") + uvc_strerror(ret) + " (" + std::to_string(ret) + ")";
    return capabilities;
  }

  uvc_device_t **probeDevices = nullptr;
  ret = uvc_get_device_list(probeContext, &probeDevices);
  if (ret == UVC_SUCCESS) {
    for (int i = 0; probeDevices[i] != nullptr; ++i) {
      if (uvc_get_bus_number(probeDevices[i]) == targetBus &&
          uvc_get_device_address(probeDevices[i]) == targetAddress) {
        capabilities = probeDeviceInCurrentContext(probeDevices[i]);
        break;
      }
    }
    uvc_free_device_list(probeDevices, 1);
  } else {
    capabilities.error =
        std::string("uvc_get_device_list: ") + uvc_strerror(ret) + " (" + std::to_string(ret) + ")";
  }
  uvc_exit(probeContext);

  if (!capabilities.opened && capabilities.error.empty()) {
    capabilities.error = "UVC device disappeared during isolated capability probe";
  }
  return capabilities;
}

bool supportsMjpegMode(const UvcCapabilities &capabilities, int width, int height, int fps) {
  return std::any_of(capabilities.modes.begin(), capabilities.modes.end(), [&](const UvcVideoMode &mode) {
    return mode.mjpeg && mode.width == width && mode.height == height && modeSupportsFps(mode, fps);
  });
}

bool isKnownGlassesDevice(uint16_t vid, uint16_t pid) {
  if (vid == kProSceneCameraVid &&
      (pid == kProSceneCameraPid || pid == kProIr1CameraPid || pid == kProIr2CameraPid || pid == kProEyeCameraPid)) {
    return true;
  }
  if ((vid == kLiteSceneCameraVid && pid == kLiteSceneCameraPid) ||
      (vid == kLegacySceneCameraVid && pid == kLegacySceneCameraPid) ||
      (vid == kLiteEyeCameraVid && pid == kLiteEyeCameraPid)) {
    return true;
  }
  return false;
}

HardwareKit classifyHardwareKit(uint16_t vid, uint16_t pid) {
  if (vid == 0 && pid == 0) {
    return HardwareKit::Unknown;
  }
  if (vid == kProSceneCameraVid &&
      (pid == kProSceneCameraPid || pid == kProIr1CameraPid || pid == kProIr2CameraPid)) {
    return HardwareKit::OneToThreePro;
  }
  if ((vid == kProV1SceneCameraVid && pid == kProV1SceneCameraPid) ||
      (vid == kProV1EyeCameraVid && pid == kProV1EyeCameraPid)) {
    return HardwareKit::ProV1;
  }
  if ((vid == kLiteSceneCameraVid && pid == kLiteSceneCameraPid) ||
      (vid == kLiteEyeCameraVid && pid == kLiteEyeCameraPid)) {
    return HardwareKit::ThreeUsbLite;
  }
  return HardwareKit::Generic;
}

CameraModel classifyCameraByVidPid(uint16_t vid, uint16_t pid) {
  if ((vid == kProSceneCameraVid && pid == kProSceneCameraPid) ||
      (vid == kLiteSceneCameraVid && pid == kLiteSceneCameraPid) ||
      (vid == kLegacySceneCameraVid && pid == kLegacySceneCameraPid)) {
    return CameraModel::Scene;
  }
  if (vid == kProEyeCameraVid &&
      (pid == kProIr1CameraPid || pid == kProIr2CameraPid || pid == kProEyeCameraPid)) {
    return CameraModel::ProEye240;
  }
  if (vid == kLiteEyeCameraVid && pid == kLiteEyeCameraPid) {
    return CameraModel::LiteEye30;
  }
  return CameraModel::Unknown;
}

CameraModel classifyCamera(const UvcCapabilities &capabilities) {
  // Scene cameras are identified by their required stream capability. Device strings are intentionally ignored.
  if (supportsMjpegMode(capabilities, 1920, 1080, 30)) {
    return CameraModel::Scene;
  }

  // Eye-camera generations are identified by distinctive advertised modes. The Pro descriptor advertises 24 fps;
  // its stream interval is overridden to the camera's actual 240 fps only after the descriptor-based probe.
  if (supportsMjpegMode(capabilities, 640, 480, 24)) {
    return CameraModel::ProEye240;
  }
  if (supportsMjpegMode(capabilities, 320, 240, 120)) {
    return CameraModel::LiteEye30;
  }
  return CameraModel::Unknown;
}

CameraModel classifyCamera(const UvcCapabilities &capabilities, uint16_t vid, uint16_t pid) {
  if (!capabilities.opened) {
    return CameraModel::Unknown;
  }
  if (vid == 0 && pid == 0) {
    return classifyCamera(capabilities);
  }
  const CameraModel byId = classifyCameraByVidPid(vid, pid);
  switch (byId) {
  case CameraModel::Scene:
    return supportsMjpegMode(capabilities, 1920, 1080, 30) ? CameraModel::Scene : CameraModel::Unknown;
  case CameraModel::ProEye240:
    return (supportsMjpegMode(capabilities, 640, 480, 24) || supportsMjpegMode(capabilities, 640, 480, 30) ||
            supportsMjpegMode(capabilities, 640, 480, 240))
               ? CameraModel::ProEye240
               : CameraModel::Unknown;
  case CameraModel::LiteEye30:
    return (supportsMjpegMode(capabilities, 640, 480, 30) || supportsMjpegMode(capabilities, 320, 240, 120))
               ? CameraModel::LiteEye30
               : CameraModel::Unknown;
  case CameraModel::Unknown:
  default:
    // Exclude non-glasses cameras (such as built-in laptop webcams like 174F:246A) from auto-matching Scene/Eye.
    return CameraModel::Unknown;
  }
}

bool isLiteEyeHighFpsEnabled() {
  return envTruthy(readEnvVar("ETCAP_LITE_EYE_120FPS"));
}

CameraStreamProfile streamProfileForCamera(CameraModel model, bool liteHighFps) {
  switch (model) {
  case CameraModel::Scene:
    return CameraStreamProfile{1920, 1080, 30, 30, false};
  case CameraModel::LiteEye30:
    if (liteHighFps) {
      return CameraStreamProfile{320, 240, 120, 120, false};
    }
    return CameraStreamProfile{640, 480, 30, 30, false};
  case CameraModel::ProEye240:
    return CameraStreamProfile{640, 480, 24, 240, true};
  case CameraModel::Unknown:
  default:
    return {};
  }
}

CameraStreamProfile streamProfileForCamera(CameraModel model) {
  return streamProfileForCamera(model, isLiteEyeHighFpsEnabled());
}

const char *pupilDetectorModelFileName(CameraModel model) {
  switch (model) {
  case CameraModel::LiteEye30:
    return "xdc_lite_lraspp.onnx";
  case CameraModel::ProEye240:
    return "xdc_pro_lraspp.onnx";
  case CameraModel::Scene:
  case CameraModel::Unknown:
  default:
    return "";
  }
}

const char *distortionCalibrationFileName(CameraModel model) {
  switch (model) {
  case CameraModel::LiteEye30:
    return "xdc_lite_eye_fisheye_calibration.yaml";
  case CameraModel::ProEye240:
  case CameraModel::Scene:
  case CameraModel::Unknown:
  default:
    return "";
  }
}

const char *cameraModelName(CameraModel model) {
  switch (model) {
  case CameraModel::Scene:
    return "scene";
  case CameraModel::LiteEye30:
    return "eye-lite-30";
  case CameraModel::ProEye240:
    return "eye-pro-240";
  case CameraModel::Unknown:
  default:
    return "unknown";
  }
}

const char *cameraModelDisplayName(CameraModel model) {
  switch (model) {
  case CameraModel::Scene:
    return "Scene 1920x1080 MJPG @ 30";
  case CameraModel::LiteEye30:
    return isLiteEyeHighFpsEnabled() ? "Lite Eye 320x240 MJPG @ 120" : "Lite Eye 640x480 MJPG @ 30";
  case CameraModel::ProEye240:
    return "Pro Eye 640x480 descriptor 24 @ actual 240";
  case CameraModel::Unknown:
  default:
    return "Unknown UVC device";
  }
}

const char *cameraModelOutputPrefix(CameraModel model) {
  switch (model) {
  case CameraModel::LiteEye30:
    return "lite";
  case CameraModel::ProEye240:
    return "pro";
  case CameraModel::Scene:
    return "scene";
  case CameraModel::Unknown:
  default:
    return "unknown";
  }
}

const char *hardwareKitName(HardwareKit kit) {
  switch (kit) {
  case HardwareKit::ThreeUsbLite:
    return "three-usb-lite";
  case HardwareKit::ProV1:
    return "pro-v1";
  case HardwareKit::OneToThreePro:
    return "pro-v2";
  case HardwareKit::Generic:
    return "generic";
  case HardwareKit::Unknown:
  default:
    return "unknown";
  }
}

const char *hardwareKitDisplayName(HardwareKit kit) {
  switch (kit) {
  case HardwareKit::ThreeUsbLite:
    return "3-USB Lite (10BB/0C45)";
  case HardwareKit::ProV1:
    return "Pro V1 (0EDC/0BDE · Right Eye)";
  case HardwareKit::OneToThreePro:
    return "Pro V2 (0BDE · 240fps)";
  case HardwareKit::Generic:
    return "Generic UVC";
  case HardwareKit::Unknown:
  default:
    return "Unknown";
  }
}

const char *captureBackendName(CaptureBackend backend) {
  switch (backend) {
  case CaptureBackend::DirectShowNative:
    return "dshow_native";
  case CaptureBackend::DirectShowFfmpeg:
    return "ffmpeg";
  case CaptureBackend::LibUvc:
  default:
    return "libuvc";
  }
}

std::string cameraCapabilitySummary(const UvcCapabilities &capabilities) {
  std::ostringstream out;
  bool first = true;
  for (const UvcVideoMode &mode : capabilities.modes) {
    if (!mode.mjpeg) {
      continue;
    }
    if (!first) {
      out << ", ";
    }
    first = false;
    out << mode.width << "x" << mode.height << "@";
    if (mode.frameRates.empty()) {
      out << mode.defaultFps;
    } else {
      for (size_t i = 0; i < mode.frameRates.size(); ++i) {
        if (i != 0) {
          out << '/';
        }
        out << mode.frameRates[i];
      }
    }
  }
  if (first) {
    return capabilities.error.empty() ? "no MJPG modes" : capabilities.error;
  }
  return out.str();
}

} // namespace etcap
