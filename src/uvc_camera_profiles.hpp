#pragma once

#include <cstdint>
#include <string>
#include <vector>

typedef struct uvc_device uvc_device_t;

namespace etcap {

constexpr uint16_t kLiteSceneCameraVid = 0x10bb;
constexpr uint16_t kLiteSceneCameraPid = 0x2b08;
constexpr uint16_t kProV1SceneCameraVid = 0x0edc;
constexpr uint16_t kProV1SceneCameraPid = 0x2b10;
constexpr uint16_t kLegacySceneCameraVid = kProV1SceneCameraVid;
constexpr uint16_t kLegacySceneCameraPid = kProV1SceneCameraPid;
constexpr uint16_t kLiteEyeCameraVid = 0x0c45;
constexpr uint16_t kLiteEyeCameraPid = 0x6366;

constexpr uint16_t kProV1EyeCameraVid = 0x0bde;
constexpr uint16_t kProV1EyeCameraPid = 0x8076;
constexpr uint16_t kProSceneCameraVid = 0x0bde;
constexpr uint16_t kProSceneCameraPid = 0xb740;
constexpr uint16_t kProEyeCameraVid = 0x0bde;
constexpr uint16_t kProEyeCameraPid = kProV1EyeCameraPid;
constexpr uint16_t kProIr1CameraPid = 0xc0a1;
constexpr uint16_t kProIr2CameraPid = 0xc0a2;

enum class CameraModel {
  Unknown,
  Scene,
  LiteEye30,
  ProEye240,
};

enum class HardwareKit {
  Unknown,
  ThreeUsbLite,
  ProV1,
  OneToThreePro, // Pro V2 (1-to-3 binocular 240fps)
  Generic,
};

enum class CaptureBackend {
  LibUvc,
  DirectShowNative,
  DirectShowFfmpeg,
};

struct UvcVideoMode {
  bool mjpeg = false;
  std::string format;
  int width = 0;
  int height = 0;
  int defaultFps = 0;
  std::vector<int> frameRates;
  uint32_t maxFrameBytes = 0;
};

struct UvcCapabilities {
  bool opened = false;
  int subdevice = -1;
  std::vector<UvcVideoMode> modes;
  std::string error;
};

struct CameraStreamProfile {
  int width = 0;
  int height = 0;
  int descriptorFps = 0;
  int actualFps = 0;
  bool overrideInterval = false;
};

UvcCapabilities probeUvcCapabilities(uvc_device_t *device);
bool supportsMjpegMode(const UvcCapabilities &capabilities, int width, int height, int fps);
bool isKnownGlassesDevice(uint16_t vid, uint16_t pid);
HardwareKit classifyHardwareKit(uint16_t vid, uint16_t pid);
CameraModel classifyCameraByVidPid(uint16_t vid, uint16_t pid);
CameraModel classifyCamera(const UvcCapabilities &capabilities);
CameraModel classifyCamera(const UvcCapabilities &capabilities, uint16_t vid, uint16_t pid);
bool isLiteEyeHighFpsEnabled();
CameraStreamProfile streamProfileForCamera(CameraModel model);
CameraStreamProfile streamProfileForCamera(CameraModel model, bool liteHighFps);
const char *pupilDetectorModelFileName(CameraModel model);
const char *distortionCalibrationFileName(CameraModel model);
const char *cameraModelName(CameraModel model);
const char *cameraModelDisplayName(CameraModel model);
const char *cameraModelOutputPrefix(CameraModel model);
const char *hardwareKitName(HardwareKit kit);
const char *hardwareKitDisplayName(HardwareKit kit);
const char *captureBackendName(CaptureBackend backend);
std::string cameraCapabilitySummary(const UvcCapabilities &capabilities);

} // namespace etcap
