#include <libuvc/libuvc.h>

#include "onnx_inference.hpp"
#include "async_recorder.hpp"
#include "dshow_native_backend.hpp"
#include "uvc_camera_profiles.hpp"

#include <QtCore/QByteArray>
#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QEvent>
#include <QtCore/QPointF>
#include <QtCore/QProcess>
#include <QtCore/QRegularExpression>
#include <QtCore/QSignalBlocker>
#include <QtCore/QStandardPaths>
#include <QtCore/QStringList>
#include <QtCore/QTimer>
#include <QtCore/QVariant>
#include <QtGui/QCloseEvent>
#include <QtGui/QFont>
#include <QtGui/QFontDatabase>
#include <QtGui/QFontMetrics>
#include <QtGui/QImage>
#include <QtGui/QKeyEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPen>
#include <QtGui/QResizeEvent>
#include <QtGui/QScreen>
#include <QtGui/QWindow>
#include <QtWidgets/QApplication>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDialog>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QSizePolicy>
#include <QtWidgets/QSlider>
#include <QtWidgets/QStatusBar>
#include <QtWidgets/QStyle>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QWidget>

#include <opencv2/core.hpp>
#include <opencv2/dnn.hpp>
#if __has_include(<opencv2/geometry/2d.hpp>)
#include <opencv2/geometry/2d.hpp>
#endif
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#ifdef _WIN32
#ifndef _WINSOCK2API_
#define _WINSOCK2API_
#endif
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <exception>
#include <filesystem>
#include <functional>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

constexpr int kDetachKernelDriver = 0;
constexpr double kPi = 3.14159265358979323846;
constexpr int kDisplayFps = 30;
constexpr int kUvcFirstFrameTimeoutMs = 1500;
constexpr int kUvcFrameStallTimeoutMs = 2000;
constexpr int kDshowFirstFrameTimeoutMs = 4500;
constexpr int kDshowFrameStallTimeoutMs = 3000;
constexpr int kProSceneMasterWarmupTimeoutMs = 1800;
constexpr int kProSceneMasterSettleMs = 300;
constexpr int kUvcRestartDelayMs = 250;
constexpr int kUvcMaxStartAttempts = 6;
constexpr double kCalibrationJudgeDelaySeconds = 0.50;
constexpr double kCalibrationStableSeconds = 0.50;
constexpr double kCalibrationGapSeconds = 2.00;
constexpr const char *kDisabledStatusText = "disabled";
// Run pupil segmentation on the DirectML GPU backend. The inference worker consumes the latest preprocessed eye frame.
constexpr bool kLivePupilDetectionEnabled = true;
constexpr bool kCalibrationManualEnterSampling = true;
constexpr const char *kLiteEyeCameraProduct = "USB 2.0 Camera";
constexpr const char *kProEyeCameraProduct = "USB Camera";
constexpr double kEyePreviewUndistortFocalScale = 1.0;
constexpr const char *kEyePreviewUndistortProjection = "original_focal_full_frame";
constexpr int kYoloInputSize = 640;
constexpr double kPupilConfThreshold = 0.25;
constexpr float kYoloMaskThreshold = 0.50f;
constexpr int kPupilStabilityFrameCount = 15;
constexpr int kPupilPreviousFrameCount = kPupilStabilityFrameCount - 1;
constexpr double kPupilBackendHistoryFps = 30.0;
constexpr double kPupilBackendHistoryMinIntervalSeconds = 0.90 / kPupilBackendHistoryFps;
constexpr int kPupilBackendHistoryMaxFrames = 120;
constexpr int kPupilRoiSize = 96;
constexpr double kPupilRoiExpansionFactor = 2.0;
constexpr double kPupilStableDiffThreshold = 0.020;
constexpr int kFiveCalibrationPointCount = 5;
constexpr int kNineCalibrationPointCount = 9;
constexpr int kSixteenCalibrationPointCount = 16;
constexpr double kCalibrationOuterEdgeGap = 0.02;
constexpr double kFivePointCornerInset = 0.10;
constexpr double kCalibrationMarkerMinScale = 0.60;
constexpr double kCalibrationMarkerMaxScale = 1.00;
constexpr double kCalibrationMarkerBaseRadiusScreenScale = 0.024;
constexpr double kCalibrationMarkerOuterRadiusScale = 1.60;
constexpr double kCalibrationMarkerCutoutRadiusScale = 0.98;
constexpr double kCalibrationMarkerInnerBaseScale = 0.40;
constexpr const char *kCalibrationMarkerCenterColor = "#f5222d";
constexpr double kCircleMarkerTargetMiddleOuterRatio =
    kCalibrationMarkerCutoutRadiusScale / kCalibrationMarkerOuterRadiusScale;
constexpr double kCircleMarkerTargetDotOuterRatio =
    kCalibrationMarkerInnerBaseScale / kCalibrationMarkerOuterRadiusScale;
constexpr double kUiDesignWidth = 1920.0;
constexpr double kUiDesignContentHeight = 1000.0;
constexpr double kMinUiScale = 0.25;
constexpr int kMainWindowMinWidth = 640;
constexpr int kMainWindowMinHeight = 360;

double clampedCalibrationMarkerScale(double scale) {
  return std::clamp(scale, kCalibrationMarkerMinScale, kCalibrationMarkerMaxScale);
}

double calibrationMarkerBaseRadiusForSize(double width, double height, double markerScale) {
  return kCalibrationMarkerBaseRadiusScreenScale * std::min(width, height) *
         clampedCalibrationMarkerScale(markerScale);
}

double calibrationMarkerOuterRadiusForSize(double width, double height, double markerScale) {
  return calibrationMarkerBaseRadiusForSize(width, height, markerScale) * kCalibrationMarkerOuterRadiusScale;
}

struct FisheyeCalibration {
  bool enabled = false;
  std::string profile;
  std::string sourceRecord;
  std::filesystem::path assetPath;
  int imageWidth = 0;
  int imageHeight = 0;
  double rmsReprojectionErrorPx = 0.0;
  double meanViewErrorPx = 0.0;
  double maxViewErrorPx = 0.0;
  cv::Mat cameraMatrix;
  cv::Mat distortionCoefficients;
  cv::Mat newCameraMatrix;
};

struct CameraSpec {
  std::string label;
  std::string product;
  std::string serial;
  int vid = 0;
  int pid = 0;
  int width = 0;
  int height = 0;
  int descriptorFps = 0;
  int actualFps = 0;
  bool overrideInterval = false;
  bool rotate180 = false;
  float bandwidthFactor = 2.0f;
  int bus = 0;
  int address = 0;
  int subdevice = -1;
  FisheyeCalibration fisheye;
  std::string pupilDetectorOnnxFileName;
  etcap::CameraModel model = etcap::CameraModel::Unknown;
  etcap::HardwareKit kit = etcap::HardwareKit::Unknown;
  etcap::CaptureBackend backend = etcap::CaptureBackend::LibUvc;
  std::string dshowAltName;
  std::string pnpInstanceId;
};

CameraSpec scene1080pSpec() {
  const etcap::CameraStreamProfile profile = etcap::streamProfileForCamera(etcap::CameraModel::Scene);
  CameraSpec spec{"Scene", "", "", 0, 0, profile.width, profile.height, profile.descriptorFps, profile.actualFps,
                  profile.overrideInterval, false, 2.0f};
  spec.model = etcap::CameraModel::Scene;
  return spec;
}

CameraSpec liteEyeCameraSpec(const std::string &label) {
  const etcap::CameraStreamProfile profile = etcap::streamProfileForCamera(etcap::CameraModel::LiteEye30);
  CameraSpec spec{label, kLiteEyeCameraProduct, "", etcap::kLiteEyeCameraVid, etcap::kLiteEyeCameraPid, profile.width,
                  profile.height, profile.descriptorFps, profile.actualFps, profile.overrideInterval, true, 2.0f};
  spec.model = etcap::CameraModel::LiteEye30;
  spec.kit = etcap::HardwareKit::ThreeUsbLite;
  spec.pupilDetectorOnnxFileName = etcap::pupilDetectorModelFileName(spec.model);
  return spec;
}

CameraSpec proEyeCameraSpec(const std::string &label) {
  // The Pro firmware advertises 24 fps, but accepts a 240 fps UVC interval after the descriptor-based probe.
  const etcap::CameraStreamProfile profile = etcap::streamProfileForCamera(etcap::CameraModel::ProEye240);
  CameraSpec spec{label, kProEyeCameraProduct, "", etcap::kProEyeCameraVid, etcap::kProEyeCameraPid, profile.width,
                  profile.height, profile.descriptorFps, profile.actualFps, profile.overrideInterval, true, 2.0f};
  spec.model = etcap::CameraModel::ProEye240;
  spec.kit = etcap::HardwareKit::OneToThreePro;
  spec.pupilDetectorOnnxFileName = etcap::pupilDetectorModelFileName(spec.model);
  return spec;
}

CameraSpec disabledCameraSpec(const std::string &label) {
  return CameraSpec{label, "", "", 0, 0, 0, 0, 0, 0, false, false, 0.0f};
}

bool cameraSpecEnabled(const CameraSpec &spec) {
  if (spec.model == etcap::CameraModel::Unknown || spec.width <= 0 || spec.height <= 0) {
    return false;
  }
  if (spec.backend != etcap::CaptureBackend::LibUvc) {
    return !spec.dshowAltName.empty();
  }
  return spec.subdevice >= 0;
}

bool eyePreviewUsesFullFrameTransform(const CameraSpec &spec) {
  // Keep Pro callbacks lightweight at 240 fps: raw MJPEG is retained here and transformed by the 30 fps consumer.
  return cameraSpecEnabled(spec) && spec.fisheye.enabled &&
         (spec.label == "Left Eye" || spec.label == "Right Eye") && spec.width == 640 && spec.height == 480;
}

struct Snapshot {
  QByteArray jpeg;
  double fps = 0.0;
  double steadySeconds = 0.0;
  double captureSeconds = 0.0;
  uint32_t sequence = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  size_t bytes = 0;
  bool hasFrame = false;
  bool hasCaptureTime = false;
  std::string error;
};

struct PupilEllipse {
  bool valid = false;
  double cx = 0.0;
  double cy = 0.0;
  double majorRadius = 0.0;
  double minorRadius = 0.0;
  double thetaRadians = 0.0;
};

struct PupilObservation {
  bool active = false;
  bool detected = false;
  double cx = 0.0;
  double cy = 0.0;
  double confidence = 0.0;
  double ellipseMajorRadius = 0.0;
  double ellipseMinorRadius = 0.0;
  double ellipseThetaRadians = 0.0;
  int roiX = 0;
  int roiY = 0;
  int roiWidth = 0;
  int roiHeight = 0;
  int imageWidth = 0;
  int imageHeight = 0;
  uint32_t sequence = 0;
  double steadySeconds = 0.0;
  PupilEllipse ellipse;
};

struct FivePointTarget {
  int pointIndex = 0;
  int region = 0;
  const char *name = "";
  QPointF normalized;
};

struct FivePointSample {
  int pointIndex = 0;
  int region = 0;
  std::string name;
  std::string sampleTrigger;
  bool pupilDetected = false;
  double targetU = 0.0;
  double targetV = 0.0;
  double eyeCx = 0.0;
  double eyeCy = 0.0;
  double confidence = 0.0;
  double stableSeconds = 0.0;
  double diffMeanNorm = 0.0;
  double diffMaxNorm = 0.0;
  double ellipseMajorRadius = 0.0;
  double ellipseMinorRadius = 0.0;
  double ellipseThetaRadians = 0.0;
  int roiX = 0;
  int roiY = 0;
  int roiWidth = 0;
  int roiHeight = 0;
  int eyeWidth = 0;
  int eyeHeight = 0;
  int sceneWidth = 0;
  int sceneHeight = 0;
  uint32_t eyeSequence = 0;
  uint32_t sceneSequence = 0;
  double eyeSteadySeconds = 0.0;
  double sceneSteadySeconds = 0.0;
  std::string pairDirectory;
  std::string stabilityEye;
  std::string eyeImageFile;
  std::string leftEyeImageFile;
  std::string rightEyeImageFile;
  std::string sceneImageFile;
  std::string eyeAnnotatedImageFile;
  std::string leftEyeAnnotatedImageFile;
  std::string rightEyeAnnotatedImageFile;
  std::string sceneAnnotatedImageFile;
  std::string dataFile;
};

struct NinePointSample {
  int pointIndex = 0;
  int region = 0;
  std::string sampleTrigger;
  bool pupilDetected = false;
  bool targetResolved = false;
  double targetU = 0.0;
  double targetV = 0.0;
  double displayX = 0.0;
  double displayY = 0.0;
  double eyeCx = 0.0;
  double eyeCy = 0.0;
  double confidence = 0.0;
  double stableSeconds = 0.0;
  double diffMeanNorm = 0.0;
  double diffMaxNorm = 0.0;
  double ellipseMajorRadius = 0.0;
  double ellipseMinorRadius = 0.0;
  double ellipseThetaRadians = 0.0;
  int roiX = 0;
  int roiY = 0;
  int roiWidth = 0;
  int roiHeight = 0;
  int sceneWidth = 0;
  int sceneHeight = 0;
  uint32_t eyeSequence = 0;
  uint32_t sceneSequence = 0;
  double eyeSteadySeconds = 0.0;
  double sceneSteadySeconds = 0.0;
  double markerU = 0.0;
  double markerV = 0.0;
  double markerRadius = 0.0;
  double markerInnerRadius = 0.0;
  double markerScore = 0.0;
  std::string frameDirectory;
  std::string stabilityEye;
  std::string eyeImageFile;
  std::string leftEyeImageFile;
  std::string rightEyeImageFile;
  std::string sceneImageFile;
  std::string eyeAnnotatedImageFile;
  std::string leftEyeAnnotatedImageFile;
  std::string rightEyeAnnotatedImageFile;
  std::string sceneAnnotatedImageFile;
  Snapshot sceneFrame;
  PupilObservation leftPupil;
  PupilObservation rightPupil;
};

struct CircleMarkerDetection {
  bool valid = false;
  QPointF center;
  double radius = 0.0;
  double innerRadius = 0.0;
  double score = 0.0;
};

struct CxCyToUvQuadraticMapping {
  bool valid = false;
  std::array<double, 5> uCoefficients = {};
  std::array<double, 5> vCoefficients = {};
  int sampleCount = 0;
  int sceneWidth = 0;
  int sceneHeight = 0;
  double meanErrorPx = 0.0;
  double maxErrorPx = 0.0;

  static std::array<double, 5> features(double cx, double cy) {
    return {1.0, cx, cy, cx * cx, cy * cy};
  }

  QPointF predict(double cx, double cy) const {
    std::array<double, 5> f = features(cx, cy);
    double u = 0.0;
    double v = 0.0;
    for (size_t i = 0; i < f.size(); ++i) {
      u += uCoefficients[i] * f[i];
      v += vCoefficients[i] * f[i];
    }
    return QPointF(u, v);
  }
};

struct UvcDeviceInfo {
  std::string product;
  std::string serial;
  int vid = 0;
  int pid = 0;
  int bus = 0;
  int address = 0;
  int subdevice = -1;
  etcap::UvcCapabilities capabilities;
  etcap::CameraModel model = etcap::CameraModel::Unknown;
  etcap::HardwareKit kit = etcap::HardwareKit::Unknown;
  etcap::CaptureBackend backend = etcap::CaptureBackend::LibUvc;
  std::string dshowAltName;
  std::string pnpInstanceId;
};

std::string safe(const char *value) {
  return value ? value : "";
}

std::string readEnvString(const char *name) {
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

std::string trimAndLowerAscii(const std::string &input) {
  size_t first = 0;
  while (first < input.size() && std::isspace(static_cast<unsigned char>(input[first]))) {
    ++first;
  }
  size_t last = input.size();
  while (last > first && std::isspace(static_cast<unsigned char>(input[last - 1]))) {
    --last;
  }
  std::string out;
  out.reserve(last - first);
  for (size_t i = first; i < last; ++i) {
    out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(input[i]))));
  }
  return out;
}

QString ffmpegExecutablePath() {
  QString fromEnv = QString::fromStdString(readEnvString("ETCAP_FFMPEG_PATH")).trimmed();
  if (fromEnv.size() >= 2 && fromEnv.startsWith('"') && fromEnv.endsWith('"')) {
    fromEnv = fromEnv.mid(1, fromEnv.size() - 2).trimmed();
  }
  if (!fromEnv.isEmpty()) {
    return fromEnv;
  }
  QString found = QStandardPaths::findExecutable("ffmpeg");
  return found.isEmpty() ? QStringLiteral("ffmpeg") : found;
}

bool isExcludedNonGlassesCamera(int vid, const std::string &product) {
  if (vid == 0x174f) {
    return true;
  }
  const std::string lower = trimAndLowerAscii(product);
  for (const char *token : {"integrated", "virtual", "obs", "manycam", "snap camera", "nvidia broadcast",
                            "windows hello", "front camera", "rear camera", "facetime", "webcast"}) {
    if (lower.find(token) != std::string::npos) {
      return true;
    }
  }
  return false;
}

etcap::UvcCapabilities syntheticCapabilitiesForModel(etcap::CameraModel model) {
  etcap::UvcCapabilities caps;
  const etcap::CameraStreamProfile profile = etcap::streamProfileForCamera(model);
  if (profile.width <= 0 || profile.height <= 0 || profile.descriptorFps <= 0) {
    return caps;
  }
  caps.opened = true;
  caps.subdevice = 0;
  caps.modes.push_back(etcap::UvcVideoMode{
      true, "MJPG", profile.width, profile.height, profile.descriptorFps, {profile.descriptorFps}, 0});
  return caps;
}

std::vector<UvcDeviceInfo> enumerateLibUvcDevices() {
  std::vector<UvcDeviceInfo> devices;
  uvc_context_t *ctx = nullptr;
  uvc_error_t ret = uvc_init(&ctx, nullptr);
  if (ret != UVC_SUCCESS) {
    return devices;
  }

  uvc_device_t **list = nullptr;
  ret = uvc_get_device_list(ctx, &list);
  if (ret != UVC_SUCCESS) {
    uvc_exit(ctx);
    return devices;
  }

  for (int i = 0; list[i] != nullptr; ++i) {
    uvc_device_descriptor_t *desc = nullptr;
    ret = uvc_get_device_descriptor(list[i], &desc);
    if (ret != UVC_SUCCESS || !desc) {
      continue;
    }
    UvcDeviceInfo device;
    device.product = safe(desc->product);
    device.serial = safe(desc->serialNumber);
    device.vid = static_cast<int>(desc->idVendor);
    device.pid = static_cast<int>(desc->idProduct);
    device.bus = static_cast<int>(uvc_get_bus_number(list[i]));
    device.address = static_cast<int>(uvc_get_device_address(list[i]));
    device.capabilities = etcap::probeUvcCapabilities(list[i]);
    device.subdevice = device.capabilities.subdevice;
    device.kit = etcap::classifyHardwareKit(desc->idVendor, desc->idProduct);
    device.backend = etcap::CaptureBackend::LibUvc;
    device.model = etcap::classifyCamera(device.capabilities, desc->idVendor, desc->idProduct);
    devices.push_back(std::move(device));
    uvc_free_device_descriptor(desc);
  }

  uvc_free_device_list(list, 1);
  uvc_exit(ctx);

  bool hasKitScene = false;
  bool hasKnownEye = false;
  for (const auto &device : devices) {
    if (!device.capabilities.opened || device.subdevice < 0) {
      continue;
    }
    if (device.model == etcap::CameraModel::Scene) {
      hasKitScene = true;
    } else if (device.model == etcap::CameraModel::LiteEye30 || device.model == etcap::CameraModel::ProEye240) {
      hasKnownEye = true;
    }
  }
  if (!hasKitScene && hasKnownEye) {
    for (auto &device : devices) {
      if (device.capabilities.opened && device.subdevice >= 0 && device.model == etcap::CameraModel::Unknown &&
          !isExcludedNonGlassesCamera(device.vid, device.product) &&
          etcap::supportsMjpegMode(device.capabilities, 1920, 1080, 30)) {
        device.model = etcap::CameraModel::Scene;
        device.kit = etcap::HardwareKit::Generic;
        break;
      }
    }
  }
  return devices;
}

std::vector<UvcDeviceInfo> enumerateFfmpegDevices() {
  std::vector<UvcDeviceInfo> devices;
#ifdef _WIN32
  QProcess process;
  process.setProgram(ffmpegExecutablePath());
  process.setArguments({"-hide_banner", "-list_devices", "true", "-f", "dshow", "-i", "dummy"});
  process.setProcessChannelMode(QProcess::SeparateChannels);
  process.start();
  if (!process.waitForStarted(3000)) {
    return devices;
  }
  if (!process.waitForFinished(5000)) {
    process.kill();
    process.waitForFinished(1000);
  }

  const QString rawOutput =
      QString::fromUtf8(process.readAllStandardError()) + "\n" + QString::fromUtf8(process.readAllStandardOutput());
  const QStringList lines = rawOutput.split(QRegularExpression(R"([\r\n]+)"), Qt::SkipEmptyParts);

  const QRegularExpression typedDeviceRe(R"re(\[dshow\s+@[^\]]+\]\s+"([^"]+)"\s+\(([^)]+)\))re");
  const QRegularExpression legacyDeviceRe(R"re(\[dshow\s+@[^\]]+\]\s+"([^"]+)"\s*$)re");
  const QRegularExpression altNameRe(R"re(Alternative name\s+"([^"]+)")re");
  const QRegularExpression vidPidRe(R"re(vid_([0-9a-fA-F]{4})&pid_([0-9a-fA-F]{4}))re",
                                    QRegularExpression::CaseInsensitiveOption);
  const QRegularExpression instanceRe(R"re(#([^#]+)#\{)re");

  bool inLegacyVideoSection = false;
  QString pendingVideoName;
  std::vector<UvcDeviceInfo> genericSceneCandidates;

  for (const QString &line : lines) {
    if (line.contains("DirectShow video devices", Qt::CaseInsensitive)) {
      inLegacyVideoSection = true;
      pendingVideoName.clear();
      continue;
    }
    if (line.contains("DirectShow audio devices", Qt::CaseInsensitive)) {
      inLegacyVideoSection = false;
      pendingVideoName.clear();
      continue;
    }

    const QRegularExpressionMatch altMatch = altNameRe.match(line);
    if (altMatch.hasMatch()) {
      if (!pendingVideoName.isEmpty()) {
        const QString friendlyName = pendingVideoName;
        const QString altName = altMatch.captured(1).trimmed();
        pendingVideoName.clear();

        if (!altName.startsWith("@device_pnp_", Qt::CaseInsensitive)) {
          continue;
        }
        const QRegularExpressionMatch idMatch = vidPidRe.match(altName);
        if (!idMatch.hasMatch()) {
          continue;
        }
        bool vidOk = false;
        bool pidOk = false;
        const uint16_t vid = static_cast<uint16_t>(idMatch.captured(1).toUInt(&vidOk, 16));
        const uint16_t pid = static_cast<uint16_t>(idMatch.captured(2).toUInt(&pidOk, 16));
        if (!vidOk || !pidOk) {
          continue;
        }

        const QRegularExpressionMatch instMatch = instanceRe.match(altName);
        const std::string pnpInstance =
            instMatch.hasMatch() ? instMatch.captured(1).toStdString() : altName.toStdString();

        UvcDeviceInfo device;
        device.product = friendlyName.toStdString();
        device.vid = static_cast<int>(vid);
        device.pid = static_cast<int>(pid);
        device.subdevice = 0;
        device.backend = etcap::CaptureBackend::DirectShowFfmpeg;
        device.dshowAltName = altName.toStdString();
        device.pnpInstanceId = pnpInstance;

        if (etcap::isKnownGlassesDevice(vid, pid)) {
          device.kit = etcap::classifyHardwareKit(vid, pid);
          device.model = etcap::classifyCameraByVidPid(vid, pid);
          device.capabilities = syntheticCapabilitiesForModel(device.model);
          devices.push_back(std::move(device));
        } else if (!isExcludedNonGlassesCamera(device.vid, device.product)) {
          device.kit = etcap::HardwareKit::Generic;
          device.model = etcap::CameraModel::Scene;
          device.capabilities = syntheticCapabilitiesForModel(etcap::CameraModel::Scene);
          genericSceneCandidates.push_back(std::move(device));
        }
      }
      continue;
    }

    const QRegularExpressionMatch typedMatch = typedDeviceRe.match(line);
    if (typedMatch.hasMatch()) {
      const QString kind = typedMatch.captured(2).trimmed().toLower();
      if (kind == "video") {
        pendingVideoName = typedMatch.captured(1);
      } else {
        pendingVideoName.clear();
      }
      continue;
    }

    if (inLegacyVideoSection) {
      const QRegularExpressionMatch legacyMatch = legacyDeviceRe.match(line);
      if (legacyMatch.hasMatch()) {
        pendingVideoName = legacyMatch.captured(1);
      }
    }
  }

  bool hasKitScene = false;
  bool hasKnownEye = false;
  for (const auto &device : devices) {
    if (device.model == etcap::CameraModel::Scene) {
      hasKitScene = true;
    } else if (device.model == etcap::CameraModel::LiteEye30 || device.model == etcap::CameraModel::ProEye240) {
      hasKnownEye = true;
    }
  }
  if (!hasKitScene && hasKnownEye && !genericSceneCandidates.empty()) {
    devices.push_back(std::move(genericSceneCandidates.front()));
  }
#endif
  return devices;
}

std::vector<UvcDeviceInfo> enumerateNativeDevices() {
  std::vector<UvcDeviceInfo> devices, generic;
  bool scene = false, eye = false;
  for (const auto &d : etcap::enumerateNativeDirectShowDevices()) {
    if (!d.vid || !d.pid || isExcludedNonGlassesCamera(d.vid, d.friendlyName)) continue;
    UvcDeviceInfo device;
    device.product = d.friendlyName;
    device.dshowAltName = d.devicePath;
    device.pnpInstanceId = d.devicePath;
    device.vid = d.vid;
    device.pid = d.pid;
    device.subdevice = 0;
    device.backend = etcap::CaptureBackend::DirectShowNative;
    device.kit = etcap::classifyHardwareKit(d.vid, d.pid);
    device.model = etcap::classifyCameraByVidPid(d.vid, d.pid);
    if (device.model == etcap::CameraModel::Unknown) {
      device.model = etcap::CameraModel::Scene;
      device.capabilities = syntheticCapabilitiesForModel(device.model);
      generic.push_back(std::move(device));
    } else {
      scene |= device.model == etcap::CameraModel::Scene;
      eye |= device.model != etcap::CameraModel::Scene;
      device.capabilities = syntheticCapabilitiesForModel(device.model);
      devices.push_back(std::move(device));
    }
  }
  if (!scene && eye && !generic.empty()) devices.push_back(std::move(generic.front()));
  return devices;
}

std::vector<UvcDeviceInfo> enumerateUvcDevices() {
  const std::string mode = trimAndLowerAscii(readEnvString("ETCAP_CAPTURE_BACKEND"));
  if (mode == "libuvc") {
    return enumerateLibUvcDevices();
  }
  if (mode == "dshow" || mode == "dshow_native" || mode == "directshow") return enumerateNativeDevices();
  if (mode == "ffmpeg") return enumerateFfmpegDevices();

  // Default "auto": try libuvc first; if no supported cameras could be opened by libuvc (e.g. Windows native
  // usbvideo.sys driver returns UVC_ERROR_NOT_FOUND / -5 or UVC_ERROR_ACCESS / -3), try native COM, then FFmpeg.
  std::vector<UvcDeviceInfo> libuvcDevices = enumerateLibUvcDevices();
  const bool anyLibUvcOpened = std::any_of(libuvcDevices.begin(), libuvcDevices.end(), [](const UvcDeviceInfo &device) {
    return device.capabilities.opened && device.subdevice >= 0 && device.model != etcap::CameraModel::Unknown;
  });
  if (anyLibUvcOpened) {
    return libuvcDevices;
  }
  auto native = enumerateNativeDevices();
  if (!native.empty()) return native;
  std::vector<UvcDeviceInfo> dshowDevices = enumerateFfmpegDevices();
  return dshowDevices.empty() ? libuvcDevices : dshowDevices;
}

double nowSeconds() {
  using clock = std::chrono::steady_clock;
  return std::chrono::duration<double>(clock::now().time_since_epoch()).count();
}

double timevalToSeconds(const timeval &value) {
  return static_cast<double>(value.tv_sec) + static_cast<double>(value.tv_usec) / 1000000.0;
}

std::string timestampFolder() {
  std::time_t t = std::time(nullptr);
  std::tm tm{};
  localtime_s(&tm, &t);
  std::ostringstream out;
  out << std::put_time(&tm, "%y%m%d-%H%M%S");
  return out.str();
}

QString defaultSaveDirectory() {
  QString xdcCapVideos = QDir::home().filePath("Videos/XDC-CAP");
  if (QDir(xdcCapVideos).exists() || QDir().mkpath(xdcCapVideos)) {
    return xdcCapVideos;
  }

  QString movies = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
  return movies.isEmpty() ? QDir::homePath() : movies;
}

QImage decodeSnapshotImage(const Snapshot &snapshot) {
  if (!snapshot.hasFrame || snapshot.jpeg.isEmpty()) {
    return {};
  }
  return QImage::fromData(snapshot.jpeg, "JPG");
}

cv::Mat qImageToRedChannelMat(const QImage &image) {
  // The marker center is red; luminance conversion can merge it into the dark cutout near the screen edges.
  QImage rgb = image.convertToFormat(QImage::Format_RGB888);
  if (rgb.isNull()) {
    return {};
  }
  cv::Mat view(rgb.height(), rgb.width(), CV_8UC3, const_cast<uchar *>(rgb.constBits()), rgb.bytesPerLine());
  cv::Mat redChannel;
  cv::extractChannel(view, redChannel, 0);
  return redChannel;
}

bool saveJpegImage(const QImage &image, const std::filesystem::path &path, QString *error,
                   const char *description) {
  if (image.isNull()) {
    if (error != nullptr) {
      *error = QString("No image was available for %1.").arg(description);
    }
    return false;
  }
  if (!image.save(QString::fromStdWString(path.wstring()), "JPG", 95)) {
    if (error != nullptr) {
      *error = QString("Could not save %1.").arg(description);
    }
    return false;
  }
  return true;
}

bool saveSnapshotJpeg(const Snapshot &snapshot, const std::filesystem::path &path, QString *error,
                      const char *description) {
  if (!snapshot.hasFrame || snapshot.jpeg.isEmpty()) {
    if (error != nullptr) {
      *error = QString("No image was available for %1.").arg(description);
    }
    return false;
  }

  std::ofstream frame(path, std::ios::binary);
  if (!frame.is_open()) {
    if (error != nullptr) {
      *error = QString("Could not save %1.").arg(description);
    }
    return false;
  }
  frame.write(snapshot.jpeg.constData(), static_cast<std::streamsize>(snapshot.jpeg.size()));
  return true;
}

QImage annotatedEyeImage(const QImage &eyeImage, const PupilEllipse &ellipse, const QRect &roi) {
  if (eyeImage.isNull()) {
    return {};
  }

  QImage annotated = eyeImage.convertToFormat(QImage::Format_RGB32);
  QPainter painter(&annotated);
  painter.setRenderHint(QPainter::Antialiasing);
  double scale = std::max(1.0, std::min(annotated.width(), annotated.height()) / 480.0);
  int roiWidth = std::max(2, static_cast<int>(std::round(2.0 * scale)));
  int ellipseWidth = std::max(3, static_cast<int>(std::round(3.0 * scale)));
  int centerRadius = std::max(3, static_cast<int>(std::round(4.0 * scale)));

  if (!roi.isNull() && roi.width() > 0 && roi.height() > 0) {
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(QColor("#39d46a"), roiWidth));
    painter.drawRect(roi.adjusted(0, 0, -1, -1));
  }

  if (ellipse.valid) {
    painter.save();
    painter.translate(QPointF(ellipse.cx, ellipse.cy));
    painter.rotate(ellipse.thetaRadians * 180.0 / kPi);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(QColor("#101010"), ellipseWidth + 2));
    painter.drawEllipse(QPointF(0.0, 0.0), ellipse.majorRadius, ellipse.minorRadius);
    painter.setPen(QPen(QColor("#f4f4f4"), ellipseWidth));
    painter.drawEllipse(QPointF(0.0, 0.0), ellipse.majorRadius, ellipse.minorRadius);
    painter.restore();

    painter.setPen(QPen(QColor("#101010"), ellipseWidth + 2));
    painter.setBrush(QColor("#f4f4f4"));
    painter.drawEllipse(QPointF(ellipse.cx, ellipse.cy), centerRadius, centerRadius);
  }

  return annotated;
}

QImage annotatedSceneImage(const Snapshot &sceneFrame, const QPointF &target) {
  QImage sceneImage = decodeSnapshotImage(sceneFrame);
  if (sceneImage.isNull()) {
    return {};
  }

  QImage annotated = sceneImage.convertToFormat(QImage::Format_RGB32);
  QPainter painter(&annotated);
  painter.setRenderHint(QPainter::Antialiasing);
  double scale = std::max(1.0, std::min(annotated.width(), annotated.height()) / 1080.0);
  int radius = std::max(10, static_cast<int>(std::round(14.0 * scale)));
  int arm = std::max(22, static_cast<int>(std::round(30.0 * scale)));
  int width = std::max(4, static_cast<int>(std::round(5.0 * scale)));
  QPointF center(std::clamp(target.x(), 0.0, static_cast<double>(annotated.width() - 1)),
                 std::clamp(target.y(), 0.0, static_cast<double>(annotated.height() - 1)));

  painter.setBrush(Qt::NoBrush);
  painter.setPen(QPen(QColor("#101010"), width + 3));
  painter.drawEllipse(center, radius, radius);
  painter.drawLine(QPointF(center.x() - arm, center.y()), QPointF(center.x() + arm, center.y()));
  painter.drawLine(QPointF(center.x(), center.y() - arm), QPointF(center.x(), center.y() + arm));

  painter.setPen(QPen(QColor("#39d46a"), width));
  painter.drawEllipse(center, radius, radius);
  painter.drawLine(QPointF(center.x() - arm, center.y()), QPointF(center.x() + arm, center.y()));
  painter.drawLine(QPointF(center.x(), center.y() - arm), QPointF(center.x(), center.y() + arm));
  painter.setBrush(QColor("#f4f4f4"));
  painter.setPen(QPen(QColor("#101010"), std::max(2, width / 2)));
  painter.drawEllipse(center, std::max(4, radius / 3), std::max(4, radius / 3));
  return annotated;
}

class CircleMarkerDetector {
private:
  struct CircleContourCandidate {
    int index = -1;
    cv::Point2f center;
    float radius = 0.0f;
    double area = 0.0;
    double circularity = 0.0;
  };

  static double clamp01(double value) {
    return std::clamp(value, 0.0, 1.0);
  }

  static double ratioScore(double ratio, double target) {
    if (target <= 0.0) {
      return 0.0;
    }
    return clamp01(1.0 - std::abs(ratio - target) / target);
  }

  static double meanInCircle(const cv::Mat &channel, const cv::Point2f &center, double radius) {
    radius = std::max(1.0, radius);
    cv::Mat mask = cv::Mat::zeros(channel.size(), CV_8UC1);
    cv::circle(mask, center, static_cast<int>(std::round(radius)), cv::Scalar(255), cv::FILLED, cv::LINE_AA);
    return cv::mean(channel, mask)[0];
  }

  static double meanInAnnulus(const cv::Mat &channel, const cv::Point2f &center, double innerRadius,
                              double outerRadius) {
    outerRadius = std::max(1.0, outerRadius);
    innerRadius = std::clamp(innerRadius, 0.0, outerRadius - 1.0);
    cv::Mat mask = cv::Mat::zeros(channel.size(), CV_8UC1);
    cv::circle(mask, center, static_cast<int>(std::round(outerRadius)), cv::Scalar(255), cv::FILLED, cv::LINE_AA);
    if (innerRadius > 0.0) {
      cv::circle(mask, center, static_cast<int>(std::round(innerRadius)), cv::Scalar(0), cv::FILLED, cv::LINE_AA);
    }
    return cv::mean(channel, mask)[0];
  }

  static std::vector<int> nestedCandidates(int parent, const std::vector<cv::Vec4i> &hierarchy, int maxDepth) {
    std::vector<int> result;
    if (parent < 0 || parent >= static_cast<int>(hierarchy.size()) || maxDepth <= 0) {
      return result;
    }
    std::vector<std::pair<int, int>> stack;
    for (int child = hierarchy[parent][2]; child >= 0; child = hierarchy[child][0]) {
      stack.push_back({child, 1});
    }
    while (!stack.empty()) {
      auto [index, depth] = stack.back();
      stack.pop_back();
      result.push_back(index);
      if (depth >= maxDepth || index < 0 || index >= static_cast<int>(hierarchy.size())) {
        continue;
      }
      for (int child = hierarchy[index][2]; child >= 0; child = hierarchy[child][0]) {
        stack.push_back({child, depth + 1});
      }
    }
    return result;
  }

  void evaluateNestedContours(const cv::Mat &channel, const cv::Mat &binary, double minRadius, double maxRadius,
                              double minArea, CircleMarkerDetection *best, double *bestScore,
                              int *candidateCount) const {
    std::vector<std::vector<cv::Point>> contours;
    std::vector<cv::Vec4i> hierarchy;
    cv::findContours(binary, contours, hierarchy, cv::RETR_TREE, cv::CHAIN_APPROX_TC89_KCOS);
    if (hierarchy.empty()) {
      return;
    }

    std::vector<CircleContourCandidate> candidates(contours.size());
    std::vector<bool> valid(contours.size(), false);
    for (int i = 0; i < static_cast<int>(contours.size()); ++i) {
      const std::vector<cv::Point> &contour = contours[i];
      if (contour.size() < 5) {
        continue;
      }
      double area = std::abs(cv::contourArea(contour));
      if (area < minArea) {
        continue;
      }
      double perimeter = cv::arcLength(contour, true);
      if (perimeter <= 0.0) {
        continue;
      }
      cv::RotatedRect ellipse = cv::fitEllipse(contour);
      double major = std::max(ellipse.size.width, ellipse.size.height);
      double minor = std::min(ellipse.size.width, ellipse.size.height);
      if (major <= 0.0 || minor <= 0.0) {
        continue;
      }
      double radius = 0.25 * (major + minor);
      if (!std::isfinite(ellipse.center.x) || !std::isfinite(ellipse.center.y) || !std::isfinite(radius) ||
          radius < minRadius || radius > maxRadius || ellipse.center.x < 0.0f || ellipse.center.y < 0.0f ||
          ellipse.center.x >= channel.cols || ellipse.center.y >= channel.rows) {
        continue;
      }
      double circularity = minor / major;
      if (circularity < 0.35) {
        continue;
      }
      candidates[i] = CircleContourCandidate{i, ellipse.center, static_cast<float>(radius), area, circularity};
      valid[i] = true;
      ++(*candidateCount);
    }

    double minDim = static_cast<double>(std::min(channel.cols, channel.rows));
    double targetRingRatio = 1.0 / kCircleMarkerTargetMiddleOuterRatio;
    double targetDotRatio = 1.0 / kCircleMarkerTargetDotOuterRatio;
    auto updateBest = [&](const CircleContourCandidate &outer, const CircleContourCandidate &middle,
                          const CircleContourCandidate &dot) {
      double outerDotDistance = cv::norm(outer.center - dot.center);
      double outerMiddleDistance = cv::norm(outer.center - middle.center);
      double maxCenterDistance = std::max(5.0, static_cast<double>(outer.radius) * 0.22);
      if (outerDotDistance > maxCenterDistance || outerMiddleDistance > maxCenterDistance) {
        return;
      }

      cv::Point2f center = (outer.center + middle.center + dot.center) * (1.0f / 3.0f);
      double ringMean = meanInAnnulus(channel, center, dot.radius * 1.25, middle.radius * 0.88);
      double outerMean = meanInAnnulus(channel, center, middle.radius * 1.05, outer.radius * 0.92);
      double dotMean = meanInCircle(channel, center, dot.radius * 0.75);
      if (outerMean <= ringMean + 3.0 || dotMean <= ringMean + 3.0) {
        return;
      }

      double alignmentScore =
          clamp01(1.0 - (outerDotDistance + outerMiddleDistance) / (2.0 * maxCenterDistance));
      double sizeScore = clamp01(static_cast<double>(outer.radius) / (minDim * 0.055));
      double brightnessScore = clamp01((outerMean - ringMean) / 70.0) + clamp01((dotMean - ringMean) / 70.0);
      double ringRatio = outer.radius / middle.radius;
      double dotRatio = outer.radius / dot.radius;
      double score = 2.2 * alignmentScore + 0.4 * sizeScore + 0.7 * brightnessScore + outer.circularity +
                     0.6 * dot.circularity + 1.2 * ratioScore(ringRatio, targetRingRatio) +
                     1.0 * ratioScore(dotRatio, targetDotRatio) + 0.8 * middle.circularity;

      if (score > *bestScore) {
        *best = CircleMarkerDetection{true, QPointF(center.x, center.y), outer.radius, dot.radius, score};
        *bestScore = score;
      }
    };

    for (int outerIndex = 0; outerIndex < static_cast<int>(candidates.size()); ++outerIndex) {
      if (!valid[outerIndex]) {
        continue;
      }
      const CircleContourCandidate &outer = candidates[outerIndex];
      for (int middleIndex : nestedCandidates(outer.index, hierarchy, 2)) {
        if (middleIndex < 0 || middleIndex >= static_cast<int>(candidates.size()) || !valid[middleIndex]) {
          continue;
        }
        const CircleContourCandidate &middle = candidates[middleIndex];
        if (outer.radius <= middle.radius) {
          continue;
        }
        double ringRatio = outer.radius / middle.radius;
        if (ringRatio <= 1.2 || ringRatio >= 2.0) {
          continue;
        }
        for (int dotIndex : nestedCandidates(middle.index, hierarchy, 2)) {
          if (dotIndex < 0 || dotIndex >= static_cast<int>(candidates.size()) || !valid[dotIndex]) {
            continue;
          }
          const CircleContourCandidate &dot = candidates[dotIndex];
          if (middle.radius <= dot.radius) {
            continue;
          }
          double dotRatio = outer.radius / dot.radius;
          if (dotRatio <= 2.5 || dotRatio >= 6.0) {
            continue;
          }
          updateBest(outer, middle, dot);
        }
      }
    }
  }

public:
  CircleMarkerDetection detect(const Snapshot &snapshot, QString *error) const {
    QImage image = decodeSnapshotImage(snapshot);
    if (image.isNull()) {
      if (error != nullptr) {
        *error = "Scene frame could not be decoded for circle-marker detection.";
      }
      return {};
    }
    cv::Mat redChannel = qImageToRedChannelMat(image);
    if (redChannel.empty()) {
      if (error != nullptr) {
        *error = "Scene frame red channel could not be extracted for circle-marker detection.";
      }
      return {};
    }

    double minDim = static_cast<double>(std::min(redChannel.cols, redChannel.rows));
    double minRadius = std::max(4.0, minDim * 0.004);
    double maxRadius = std::max(minRadius + 1.0, minDim * 0.25);
    double minArea = kPi * minRadius * minRadius * 0.15;

    cv::Mat blurred;
    cv::GaussianBlur(redChannel, blurred, cv::Size(5, 5), 0.0);

    CircleMarkerDetection best;
    double bestScore = -std::numeric_limits<double>::infinity();
    int candidateCount = 0;
    for (double adaptiveConstant : {36.0, 18.0, 3.0}) {
      cv::Mat binary;
      cv::adaptiveThreshold(blurred, binary, 255.0, cv::ADAPTIVE_THRESH_GAUSSIAN_C, cv::THRESH_BINARY, 29,
                            adaptiveConstant);
      evaluateNestedContours(redChannel, binary, minRadius, maxRadius, minArea, &best, &bestScore, &candidateCount);
    }

    if (!best.valid && error != nullptr) {
      *error = QString("No concentric circle calibration marker was detected. Candidates: %1.")
                   .arg(candidateCount);
    }
    return best;
  }
};

const std::array<FivePointTarget, 5> &fivePointTargets() {
  static const std::array<FivePointTarget, 5> targets = {
      FivePointTarget{1, 1, "center", QPointF(0.5, 0.5)},
      FivePointTarget{2, 2, "top_left", QPointF(kFivePointCornerInset, kFivePointCornerInset)},
      FivePointTarget{3, 3, "top_right", QPointF(1.0 - kFivePointCornerInset, kFivePointCornerInset)},
      FivePointTarget{4, 4, "bottom_left", QPointF(kFivePointCornerInset, 1.0 - kFivePointCornerInset)},
      FivePointTarget{5, 5, "bottom_right", QPointF(1.0 - kFivePointCornerInset, 1.0 - kFivePointCornerInset)},
  };
  return targets;
}

std::string jsonEscape(const std::string &value) {
  std::ostringstream out;
  for (char ch : value) {
    switch (ch) {
    case '\\':
      out << "\\\\";
      break;
    case '"':
      out << "\\\"";
      break;
    case '\n':
      out << "\\n";
      break;
    case '\r':
      out << "\\r";
      break;
    case '\t':
      out << "\\t";
      break;
    default:
      out << ch;
      break;
    }
  }
  return out.str();
}

double missingNumber() {
  return std::numeric_limits<double>::quiet_NaN();
}

void writeJsonNumberOrNull(std::ostream &out, double value) {
  if (std::isfinite(value)) {
    out << value;
  } else {
    out << "null";
  }
}

std::filesystem::path findRuntimeAsset(const std::string &fileName) {
  std::filesystem::path appDir = QCoreApplication::applicationDirPath().toStdWString();
  if (appDir.empty() || fileName.empty()) {
    return {};
  }

  // Runtime assets are tied to the executable installation. Never allow the process working directory to override
  // packaged camera models or calibration files with a same-named file.
  const std::array<std::filesystem::path, 2> candidates = {
      appDir / "assets" / fileName,
      appDir / fileName,
  };

  for (const auto &candidate : candidates) {
    std::error_code ec;
    if (std::filesystem::is_regular_file(candidate, ec)) {
      return candidate;
    }
  }
  return {};
}

std::filesystem::path findPupilDetectorModel(const CameraSpec &spec) {
  const std::string expectedModel = etcap::pupilDetectorModelFileName(spec.model);
  if (expectedModel.empty() || spec.pupilDetectorOnnxFileName != expectedModel) {
    return {};
  }
  return findRuntimeAsset(expectedModel);
}

std::filesystem::path findEyeFisheyeCalibrationAsset(etcap::CameraModel model) {
  const std::string fileName = etcap::distortionCalibrationFileName(model);
  return fileName.empty() ? std::filesystem::path{} : findRuntimeAsset(fileName);
}

FisheyeCalibration loadEyeFisheyeCalibrationProfile(etcap::CameraModel model, const std::string &profile) {
  FisheyeCalibration calibration;
  std::filesystem::path assetPath = findEyeFisheyeCalibrationAsset(model);
  if (assetPath.empty() || profile.empty()) {
    return calibration;
  }
  calibration.profile = profile;

  cv::FileStorage storage(assetPath.string(), cv::FileStorage::READ);
  if (!storage.isOpened()) {
    return calibration;
  }

  cv::FileNode node = storage[profile];
  if (node.empty()) {
    return calibration;
  }

  calibration.assetPath = assetPath;
  node["source_record"] >> calibration.sourceRecord;
  calibration.imageWidth = static_cast<int>(node["image_width"]);
  calibration.imageHeight = static_cast<int>(node["image_height"]);
  calibration.rmsReprojectionErrorPx = static_cast<double>(node["rms_reprojection_error_px"]);
  calibration.meanViewErrorPx = static_cast<double>(node["mean_view_error_px"]);
  calibration.maxViewErrorPx = static_cast<double>(node["max_view_error_px"]);
  node["camera_matrix"] >> calibration.cameraMatrix;
  node["distortion_coefficients"] >> calibration.distortionCoefficients;
  node["new_camera_matrix_balance_0"] >> calibration.newCameraMatrix;

  bool valid = calibration.imageWidth > 0 && calibration.imageHeight > 0 &&
               calibration.cameraMatrix.rows == 3 && calibration.cameraMatrix.cols == 3 &&
               calibration.distortionCoefficients.total() >= 4 &&
               calibration.newCameraMatrix.rows == 3 && calibration.newCameraMatrix.cols == 3;
  calibration.enabled = valid;
  return calibration;
}

FisheyeCalibration eyeFisheyeCalibrationForLabel(etcap::CameraModel model, const std::string &label) {
  if (label == "Left Eye") {
    return loadEyeFisheyeCalibrationProfile(model, "left_eye");
  }
  if (label == "Right Eye") {
    return loadEyeFisheyeCalibrationProfile(model, "right_eye");
  }
  return {};
}

std::string flattenedMatrixCsv(const cv::Mat &matrix) {
  if (matrix.empty()) {
    return "";
  }
  cv::Mat asDouble;
  matrix.convertTo(asDouble, CV_64F);
  std::ostringstream out;
  out << std::setprecision(12);
  for (int row = 0; row < asDouble.rows; ++row) {
    for (int col = 0; col < asDouble.cols; ++col) {
      if (row > 0 || col > 0) {
        out << ',';
      }
      out << asDouble.at<double>(row, col);
    }
  }
  return out.str();
}

QString formatDuration(double seconds) {
  int total = std::max(0, static_cast<int>(std::floor(seconds)));
  return QString("%1:%2")
      .arg(total / 60, 2, 10, QChar('0'))
      .arg(total % 60, 2, 10, QChar('0'));
}

QString responsiveApplicationStyleSheet(double scale) {
  auto px = [scale](int value, int minimum = 1) {
    return std::max(minimum, static_cast<int>(std::round(value * scale)));
  };

  return QString(R"(
    QWidget {
      background-color: #434343;
      color: #f0f0f0;
      font-family: "JetBrains Mono";
      font-size: %1px;
      letter-spacing: 0px;
    }
    QLabel {
      background: transparent;
    }
    QLineEdit, QPushButton, QComboBox {
      min-width: 0px;
      min-height: 0px;
    }
    QLineEdit {
      background-color: #262626;
      color: #f0f0f0;
      border: %2px solid #f0f0f0;
      border-radius: %3px;
      padding: 0 %4px;
      selection-background-color: #5f8dd3;
    }
    QComboBox {
      background-color: #262626;
      color: #f0f0f0;
      border: %2px solid #f0f0f0;
      border-radius: %3px;
      padding: 0 %4px;
    }
    QComboBox:disabled {
      background-color: #3b3b3b;
      color: #8d8d8d;
      border-color: #4a4a4a;
    }
    QComboBox QAbstractItemView {
      background-color: #262626;
      color: #f0f0f0;
      border: %2px solid #f0f0f0;
      selection-background-color: #5f8dd3;
      selection-color: #ffffff;
    }
    QPushButton {
      background-color: #595959;
      color: #f0f0f0;
      border: %2px solid #f0f0f0;
      border-radius: %3px;
      padding: 0 %5px;
      font-weight: 400;
    }
    QPushButton:hover {
      background-color: #666666;
    }
    QPushButton#saveDirButton {
      background-color: #262626;
      color: #f0f0f0;
      border: %2px solid #f0f0f0;
      border-radius: %3px;
      padding: 0 %4px;
      text-align: left;
    }
    QPushButton#saveDirButton:hover {
      background-color: #262626;
    }
    QPushButton:disabled {
      background-color: #3b3b3b;
      color: #8d8d8d;
      border-color: #4a4a4a;
    }
    QStatusBar {
      background-color: #383838;
      color: #f5f5f5;
    }
  )")
      .arg(px(24, 6))
      .arg(px(1))
      .arg(px(8, 2))
      .arg(px(20, 4))
      .arg(px(18, 4));
}

class EyeStabilityDetector {
public:
  using FramePreprocessor = std::function<QImage(const Snapshot &)>;

  struct Result {
    bool valid = false;
    bool stable = false;
    bool dataQualityOk = false;
    bool pupilDetected = false;
    double diffMeanNorm = 0.0;
    double diffMaxNorm = 0.0;
    double confidence = 0.0;
    double stableSeconds = 0.0;
    int windowFrames = 0;
    int roiX = 0;
    int roiY = 0;
    int roiWidth = 0;
    int roiHeight = 0;
    Snapshot frame;
    QImage orientedFrame;
    PupilEllipse ellipse;
    std::string error;
  };

  struct WorkItem {
    Snapshot currentFrame;
    std::vector<Snapshot> previousFrames;
  };

  EyeStabilityDetector() = default;

  ~EyeStabilityDetector() {
    stop();
  }

  EyeStabilityDetector(const EyeStabilityDetector &) = delete;
  EyeStabilityDetector &operator=(const EyeStabilityDetector &) = delete;

  bool start(const std::filesystem::path &modelPath, FramePreprocessor framePreprocessor, std::string *error) {
    stop();
    if (!framePreprocessor) {
      if (error != nullptr) {
        *error = "The pupil detector frame preprocessor is not configured.";
      }
      return false;
    }
    if (!detector_.load(modelPath, error)) {
      std::lock_guard<std::mutex> lock(mutex_);
      result_ = Result{};
      result_.error = error == nullptr ? "Could not load pupil model." : *error;
      return false;
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      running_ = true;
      stopRequested_ = false;
      framePreprocessor_ = std::move(framePreprocessor);
      backendName_ = detector_.backendName();
      usingGpu_ = detector_.usingGpu();
      resetStateLocked();
      queue_.clear();
      result_ = Result{};
    }
    worker_ = std::thread([this] { run(); });
    return true;
  }

  void stop() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stopRequested_ = true;
      running_ = false;
    }
    cv_.notify_all();
    if (worker_.joinable()) {
      worker_.join();
    }
  }

  void reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    resetStateLocked();
    queue_.clear();
    result_ = Result{};
  }

  void submit(const Snapshot &currentFrame, std::vector<Snapshot> previousFrames) {
    if (!currentFrame.hasFrame) {
      return;
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (!running_ || stopRequested_) {
        return;
      }
      queue_.clear();
      queue_.push_back(WorkItem{currentFrame, std::move(previousFrames)});
    }
    cv_.notify_one();
  }

  Result result() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return result_;
  }

  std::string backendName() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return backendName_;
  }

  bool usingGpu() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return usingGpu_;
  }

public:
  struct PupilDetection {
    bool valid = false;
    double confidence = 0.0;
    cv::Rect box;
    cv::Rect roi;
    PupilEllipse ellipse;
  };

  static double trimmedMeanAbsDiff(const std::vector<float> &a, const std::vector<float> &b) {
    std::vector<float> diffs;
    diffs.reserve(a.size());
    for (size_t i = 0; i < a.size(); ++i) {
      diffs.push_back(std::abs(a[i] - b[i]));
    }
    if (diffs.empty()) {
      return 0.0;
    }

    std::sort(diffs.begin(), diffs.end());
    size_t trim = static_cast<size_t>(std::floor(diffs.size() * 0.05));
    size_t begin = std::min(trim, diffs.size());
    size_t end = diffs.size() - std::min(trim, diffs.size() - begin);
    if (begin >= end) {
      begin = 0;
      end = diffs.size();
    }

    double sum = 0.0;
    for (size_t i = begin; i < end; ++i) {
      sum += diffs[i];
    }
    return sum / static_cast<double>(end - begin);
  }

  class PupilYoloSegDetector {
  public:
    bool load(const std::filesystem::path &modelPath, std::string *error) {
      if (error != nullptr) {
        error->clear();
      }
      if (modelPath.empty()) {
        if (error != nullptr) {
          *error = "The configured pupil detector ONNX model was not found.";
        }
        return false;
      }
      try {
        OnnxInferenceSession candidate;
        std::string inferenceError;
        if (!candidate.load(modelPath, &inferenceError)) {
          if (error != nullptr) {
            *error = inferenceError;
          }
          return false;
        }

        const int inputShape[] = {1, 3, kYoloInputSize, kYoloInputSize};
        cv::Mat validationBlob = cv::Mat::zeros(4, inputShape, CV_32F);
        std::vector<cv::Mat> outputs;
        if (!candidate.run(validationBlob, &outputs, &inferenceError)) {
          if (error != nullptr) {
            *error = inferenceError;
          }
          return false;
        }
        PrototypeTensor prototype;
        DetectionTensor detections;
        if (!findOutputTensors(outputs, &detections, &prototype)) {
          if (error != nullptr) {
            *error = "The ONNX model does not expose a supported YOLO-Seg output contract: " + modelPath.string();
          }
          return false;
        }
        inference_ = std::move(candidate);
      } catch (const cv::Exception &ex) {
        if (error != nullptr) {
          *error = "OpenCV could not validate " + modelPath.string() + ": " + ex.what();
        }
        return false;
      } catch (const std::exception &ex) {
        if (error != nullptr) {
          *error = "Could not validate " + modelPath.string() + ": " + ex.what();
        }
        return false;
      } catch (...) {
        if (error != nullptr) {
          *error = "Unknown error while validating " + modelPath.string();
        }
        return false;
      }
      return true;
    }

    std::string backendName() const {
      return inference_.backendName();
    }

    bool usingGpu() const noexcept {
      return inference_.usingGpu();
    }

    PupilDetection detect(const QImage &image, std::string *error = nullptr) noexcept {
      PupilDetection best;
      if (error != nullptr) {
        error->clear();
      }
      try {
        if (image.isNull() || !inference_.loaded()) {
          return best;
        }

        QImage rgb = image.convertToFormat(QImage::Format_RGB888);
        cv::Mat rgbMat(rgb.height(), rgb.width(), CV_8UC3, const_cast<uchar *>(rgb.constBits()), rgb.bytesPerLine());
        double scale = std::min(kYoloInputSize / static_cast<double>(rgbMat.cols),
                                kYoloInputSize / static_cast<double>(rgbMat.rows));
        int resizedW = std::max(1, static_cast<int>(std::round(rgbMat.cols * scale)));
        int resizedH = std::max(1, static_cast<int>(std::round(rgbMat.rows * scale)));
        int padX = (kYoloInputSize - resizedW) / 2;
        int padY = (kYoloInputSize - resizedH) / 2;

        cv::Mat input(kYoloInputSize, kYoloInputSize, CV_8UC3, cv::Scalar(114, 114, 114));
        cv::Mat resized;
        cv::resize(rgbMat, resized, cv::Size(resizedW, resizedH), 0.0, 0.0, cv::INTER_LINEAR);
        resized.copyTo(input(cv::Rect(padX, padY, resizedW, resizedH)));

        cv::Mat blob;
        cv::dnn::blobFromImage(input, blob, 1.0 / 255.0, cv::Size(kYoloInputSize, kYoloInputSize), cv::Scalar(),
                               false, false, CV_32F);
        std::vector<cv::Mat> outputs;
        std::string inferenceError;
        if (!inference_.run(blob, &outputs, &inferenceError)) {
          if (error != nullptr) {
            *error = inferenceError;
          }
          return best;
        }

        PrototypeTensor prototype;
        DetectionTensor detections;
        if (!findOutputTensors(outputs, &detections, &prototype)) {
          if (error != nullptr) {
            *error = "The pupil model returned an unsupported YOLO-Seg output contract.";
          }
          return best;
        }

        Candidate candidate;
        if (!selectBestCandidate(detections, prototype.channels, &candidate)) {
          return best;
        }

        cv::Rect inputBox = clippedRect(candidate.x0, candidate.y0, candidate.x1, candidate.y1, kYoloInputSize,
                                        kYoloInputSize);
        cv::Mat mask = buildOriginalMask(prototype, candidate.maskCoefficients, inputBox, padX, padY, resizedW,
                                         resizedH, rgbMat.cols, rgbMat.rows);
        cv::RotatedRect fittedEllipse;
        if (!fitEllipseFromMask(mask, &fittedEllipse)) {
          return best;
        }

        PupilEllipse ellipse = canonicalizeEllipse(fittedEllipse);
        cv::Rect ellipseBox = ellipseBoundingRect(ellipse, rgbMat.cols, rgbMat.rows);
        if (!ellipse.valid || ellipseBox.empty()) {
          return best;
        }

        best.valid = true;
        best.confidence = candidate.confidence;
        best.box = ellipseBox;
        best.roi = expandedRoi(ellipseBox, rgbMat.cols, rgbMat.rows);
        best.ellipse = ellipse;
        return best;
      } catch (const cv::Exception &ex) {
        if (error != nullptr) {
          *error = std::string("OpenCV pupil inference failed: ") + ex.what();
        }
      } catch (const std::exception &ex) {
        if (error != nullptr) {
          *error = std::string("Pupil inference failed: ") + ex.what();
        }
      } catch (...) {
        if (error != nullptr) {
          *error = "Unknown pupil inference failure.";
        }
      }
      return best;
    }

  private:
    enum class PrototypeLayout {
      Nchw4,
      Nhwc4,
      Chw3,
      Hwc3
    };

    struct DetectionTensor {
      cv::Mat mat;
      int rows = 0;
      int cols = 0;
      bool transposed = false;

      float valueAt(int row, int col) const {
        const float *data = reinterpret_cast<const float *>(mat.data);
        return transposed ? data[col * rows + row] : data[row * cols + col];
      }
    };

    struct PrototypeTensor {
      cv::Mat mat;
      int channels = 0;
      int height = 0;
      int width = 0;
      PrototypeLayout layout = PrototypeLayout::Nchw4;

      float valueAt(int channel, int y, int x) const {
        const float *data = reinterpret_cast<const float *>(mat.data);
        switch (layout) {
        case PrototypeLayout::Nchw4:
          return data[(channel * height + y) * width + x];
        case PrototypeLayout::Nhwc4:
          return data[(y * width + x) * channels + channel];
        case PrototypeLayout::Chw3:
          return data[(channel * height + y) * width + x];
        case PrototypeLayout::Hwc3:
          return data[(y * width + x) * channels + channel];
        }
        return 0.0f;
      }
    };

    struct Candidate {
      double confidence = 0.0;
      double x0 = 0.0;
      double y0 = 0.0;
      double x1 = 0.0;
      double y1 = 0.0;
      std::vector<float> maskCoefficients;
    };

    static bool makeDetectionTensor(const cv::Mat &raw, DetectionTensor *view) {
      cv::Mat mat = raw;
      if (mat.empty()) {
        return false;
      }
      if (mat.type() != CV_32F) {
        mat.convertTo(mat, CV_32F);
      }
      if (!mat.isContinuous()) {
        mat = mat.clone();
      }

      int rows = 0;
      int cols = 0;
      bool transposed = false;
      if (mat.dims == 3) {
        int d1 = mat.size[1];
        int d2 = mat.size[2];
        if (d1 <= 256 && d2 > d1) {
          cols = d1;
          rows = d2;
          transposed = true;
        } else {
          rows = d1;
          cols = d2;
        }
      } else if (mat.dims == 2) {
        int d0 = mat.size[0];
        int d1 = mat.size[1];
        if (d0 <= 256 && d1 > d0) {
          cols = d0;
          rows = d1;
          transposed = true;
        } else {
          rows = d0;
          cols = d1;
        }
      } else {
        return false;
      }

      if (rows <= 0 || cols < 6) {
        return false;
      }
      view->mat = mat;
      view->rows = rows;
      view->cols = cols;
      view->transposed = transposed;
      return true;
    }

    static bool makePrototypeTensor(const cv::Mat &raw, PrototypeTensor *view) {
      cv::Mat mat = raw;
      if (mat.empty()) {
        return false;
      }
      if (mat.type() != CV_32F) {
        mat.convertTo(mat, CV_32F);
      }
      if (!mat.isContinuous()) {
        mat = mat.clone();
      }

      PrototypeTensor candidate;
      candidate.mat = mat;
      if (mat.dims == 4) {
        int d1 = mat.size[1];
        int d2 = mat.size[2];
        int d3 = mat.size[3];
        if (d3 > 0 && d3 <= 128 && d1 > 1 && d1 <= kYoloInputSize && d2 > 1 && d2 <= kYoloInputSize) {
          candidate.channels = d3;
          candidate.height = d1;
          candidate.width = d2;
          candidate.layout = PrototypeLayout::Nhwc4;
        } else if (d1 > 0 && d1 <= 128 && d2 > 1 && d2 <= kYoloInputSize && d3 > 1 && d3 <= kYoloInputSize) {
          candidate.channels = d1;
          candidate.height = d2;
          candidate.width = d3;
          candidate.layout = PrototypeLayout::Nchw4;
        } else {
          return false;
        }
      } else if (mat.dims == 3) {
        int d0 = mat.size[0];
        int d1 = mat.size[1];
        int d2 = mat.size[2];
        if (d2 > 1 && d2 <= 128 && d0 > 1 && d0 <= kYoloInputSize && d1 > 1 && d1 <= kYoloInputSize) {
          candidate.channels = d2;
          candidate.height = d0;
          candidate.width = d1;
          candidate.layout = PrototypeLayout::Hwc3;
        } else if (d0 > 1 && d0 <= 128 && d1 > 1 && d1 <= kYoloInputSize && d2 > 1 && d2 <= kYoloInputSize) {
          candidate.channels = d0;
          candidate.height = d1;
          candidate.width = d2;
          candidate.layout = PrototypeLayout::Chw3;
        } else {
          return false;
        }
      } else {
        return false;
      }

      if (candidate.channels <= 0 || candidate.height <= 1 || candidate.width <= 1) {
        return false;
      }
      *view = candidate;
      return true;
    }

    static bool findOutputTensors(const std::vector<cv::Mat> &outputs, DetectionTensor *detections,
                                  PrototypeTensor *prototype) {
      int prototypeIndex = -1;
      for (int i = 0; i < static_cast<int>(outputs.size()); ++i) {
        PrototypeTensor candidate;
        if (makePrototypeTensor(outputs[static_cast<size_t>(i)], &candidate)) {
          *prototype = candidate;
          prototypeIndex = i;
          break;
        }
      }
      if (prototypeIndex < 0) {
        return false;
      }

      for (int i = 0; i < static_cast<int>(outputs.size()); ++i) {
        if (i == prototypeIndex) {
          continue;
        }
        DetectionTensor candidate;
        if (makeDetectionTensor(outputs[static_cast<size_t>(i)], &candidate) &&
            candidate.cols >= prototype->channels + 5) {
          *detections = candidate;
          return true;
        }
      }
      return false;
    }

    static bool selectBestCandidate(const DetectionTensor &detections, int maskChannels, Candidate *best) {
      int scoreCount = detections.cols - 4 - maskChannels;
      if (scoreCount <= 0) {
        return false;
      }
      int coeffStart = 4 + scoreCount;
      bool nmsOutput = scoreCount == 2;

      Candidate selected;
      for (int row = 0; row < detections.rows; ++row) {
        double score = detections.valueAt(row, 4);
        if (scoreCount > 2) {
          double objectness = detections.valueAt(row, 4);
          double classScore = 0.0;
          for (int col = 5; col < 4 + scoreCount; ++col) {
            classScore = std::max(classScore, static_cast<double>(detections.valueAt(row, col)));
          }
          score = objectness * classScore;
        }

        double x0 = 0.0;
        double y0 = 0.0;
        double x1 = 0.0;
        double y1 = 0.0;
        if (nmsOutput) {
          x0 = detections.valueAt(row, 0);
          y0 = detections.valueAt(row, 1);
          x1 = detections.valueAt(row, 2);
          y1 = detections.valueAt(row, 3);
          if (x0 <= 1.5 && y0 <= 1.5 && x1 <= 1.5 && y1 <= 1.5) {
            x0 *= kYoloInputSize;
            y0 *= kYoloInputSize;
            x1 *= kYoloInputSize;
            y1 *= kYoloInputSize;
          }
          if (x1 < x0) {
            std::swap(x0, x1);
          }
          if (y1 < y0) {
            std::swap(y0, y1);
          }
        } else {
          float cx = detections.valueAt(row, 0);
          float cy = detections.valueAt(row, 1);
          float bw = detections.valueAt(row, 2);
          float bh = detections.valueAt(row, 3);
          if (cx <= 1.5f && cy <= 1.5f && bw <= 1.5f && bh <= 1.5f) {
            cx *= kYoloInputSize;
            cy *= kYoloInputSize;
            bw *= kYoloInputSize;
            bh *= kYoloInputSize;
          }
          x0 = cx - bw * 0.5;
          y0 = cy - bh * 0.5;
          x1 = cx + bw * 0.5;
          y1 = cy + bh * 0.5;
        }

        if (score < kPupilConfThreshold || score <= selected.confidence || x1 - x0 <= 1.0 || y1 - y0 <= 1.0) {
          continue;
        }

        Candidate candidate;
        candidate.confidence = score;
        candidate.x0 = x0;
        candidate.y0 = y0;
        candidate.x1 = x1;
        candidate.y1 = y1;
        candidate.maskCoefficients.resize(static_cast<size_t>(maskChannels));
        for (int i = 0; i < maskChannels; ++i) {
          candidate.maskCoefficients[static_cast<size_t>(i)] = detections.valueAt(row, coeffStart + i);
        }
        selected = std::move(candidate);
      }

      if (selected.maskCoefficients.empty()) {
        return false;
      }
      *best = std::move(selected);
      return true;
    }

    static float sigmoid(float value) {
      if (value >= 0.0f) {
        return 1.0f / (1.0f + std::exp(-value));
      }
      float expValue = std::exp(value);
      return expValue / (1.0f + expValue);
    }

    static cv::Mat largestConnectedComponentMask(const cv::Mat &mask) {
      if (mask.empty()) {
        return {};
      }
      cv::Mat binary;
      cv::threshold(mask, binary, 127, 255, cv::THRESH_BINARY);
      if (cv::countNonZero(binary) == 0) {
        return cv::Mat::zeros(mask.size(), CV_8U);
      }

      cv::Mat labels;
      cv::Mat stats;
      cv::Mat centroids;
      int labelCount = cv::connectedComponentsWithStats(binary, labels, stats, centroids, 8, CV_32S);
      if (labelCount <= 1) {
        return binary;
      }

      int largestLabel = 1;
      int largestArea = stats.at<int>(1, cv::CC_STAT_AREA);
      for (int label = 2; label < labelCount; ++label) {
        int area = stats.at<int>(label, cv::CC_STAT_AREA);
        if (area > largestArea) {
          largestArea = area;
          largestLabel = label;
        }
      }

      cv::Mat component;
      cv::compare(labels, largestLabel, component, cv::CMP_EQ);
      return component;
    }

    static cv::Mat buildOriginalMask(const PrototypeTensor &prototype, const std::vector<float> &coefficients,
                                     const cv::Rect &inputBox, int padX, int padY, int resizedW, int resizedH,
                                     int originalW, int originalH) {
      if (static_cast<int>(coefficients.size()) != prototype.channels || inputBox.empty()) {
        return {};
      }

      cv::Mat maskSmall(prototype.height, prototype.width, CV_32F);
      for (int y = 0; y < prototype.height; ++y) {
        float *line = maskSmall.ptr<float>(y);
        for (int x = 0; x < prototype.width; ++x) {
          float value = 0.0f;
          for (int channel = 0; channel < prototype.channels; ++channel) {
            value += coefficients[static_cast<size_t>(channel)] * prototype.valueAt(channel, y, x);
          }
          line[x] = sigmoid(value);
        }
      }

      cv::Mat maskInputFloat;
      cv::resize(maskSmall, maskInputFloat, cv::Size(kYoloInputSize, kYoloInputSize), 0.0, 0.0, cv::INTER_LINEAR);
      cv::threshold(maskInputFloat, maskInputFloat, kYoloMaskThreshold, 255.0, cv::THRESH_BINARY);

      cv::Mat maskInput;
      maskInputFloat.convertTo(maskInput, CV_8U);
      cv::Mat cropped = cv::Mat::zeros(maskInput.size(), CV_8U);
      cv::Rect clippedInputBox = inputBox & cv::Rect(0, 0, kYoloInputSize, kYoloInputSize);
      if (clippedInputBox.empty()) {
        return {};
      }
      maskInput(clippedInputBox).copyTo(cropped(clippedInputBox));

      cv::Rect contentRect(padX, padY, resizedW, resizedH);
      contentRect &= cv::Rect(0, 0, kYoloInputSize, kYoloInputSize);
      if (contentRect.empty()) {
        return {};
      }

      cv::Mat contentMask = cropped(contentRect).clone();
      cv::Mat originalMask;
      cv::resize(contentMask, originalMask, cv::Size(originalW, originalH), 0.0, 0.0, cv::INTER_NEAREST);
      return largestConnectedComponentMask(originalMask);
    }

    static bool fitEllipseFromMask(const cv::Mat &mask, cv::RotatedRect *ellipse) {
      if (mask.empty() || cv::countNonZero(mask) == 0) {
        return false;
      }

      std::vector<std::vector<cv::Point>> contours;
      cv::findContours(mask, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_NONE);
      if (contours.empty()) {
        return false;
      }
      auto bestContour =
          std::max_element(contours.begin(), contours.end(), [](const auto &a, const auto &b) {
            return cv::contourArea(a) < cv::contourArea(b);
          });
      if (bestContour == contours.end() || bestContour->size() < 5) {
        return false;
      }

      try {
        *ellipse = cv::fitEllipse(*bestContour);
      } catch (const cv::Exception &) {
        return false;
      }
      return true;
    }

    static double normalizedAngle(double theta) {
      theta = std::fmod(theta + kPi * 0.5, kPi);
      if (theta < 0.0) {
        theta += kPi;
      }
      return theta - kPi * 0.5;
    }

    static PupilEllipse canonicalizeEllipse(const cv::RotatedRect &fit) {
      PupilEllipse ellipse;
      double major = fit.size.width * 0.5;
      double minor = fit.size.height * 0.5;
      double theta = fit.angle * kPi / 180.0;
      if (!std::isfinite(major) || !std::isfinite(minor) || major <= 0.0 || minor <= 0.0) {
        return ellipse;
      }
      if (minor > major) {
        std::swap(major, minor);
        theta += kPi * 0.5;
      }
      ellipse.valid = true;
      ellipse.cx = fit.center.x;
      ellipse.cy = fit.center.y;
      ellipse.majorRadius = major;
      ellipse.minorRadius = minor;
      ellipse.thetaRadians = normalizedAngle(theta);
      return ellipse;
    }

    static cv::Rect clippedRect(double x0, double y0, double x1, double y1, int width, int height) {
      int left = std::clamp(static_cast<int>(std::floor(x0)), 0, width - 1);
      int top = std::clamp(static_cast<int>(std::floor(y0)), 0, height - 1);
      int right = std::clamp(static_cast<int>(std::ceil(x1)), left + 1, width);
      int bottom = std::clamp(static_cast<int>(std::ceil(y1)), top + 1, height);
      return cv::Rect(left, top, right - left, bottom - top);
    }

    static cv::Rect ellipseBoundingRect(const PupilEllipse &ellipse, int width, int height) {
      if (!ellipse.valid) {
        return {};
      }
      double cosTheta = std::cos(ellipse.thetaRadians);
      double sinTheta = std::sin(ellipse.thetaRadians);
      double halfWidth = std::sqrt(std::pow(ellipse.majorRadius * cosTheta, 2.0) +
                                   std::pow(ellipse.minorRadius * sinTheta, 2.0));
      double halfHeight = std::sqrt(std::pow(ellipse.majorRadius * sinTheta, 2.0) +
                                    std::pow(ellipse.minorRadius * cosTheta, 2.0));
      return clippedRect(ellipse.cx - halfWidth, ellipse.cy - halfHeight, ellipse.cx + halfWidth,
                         ellipse.cy + halfHeight, width, height);
    }

    static cv::Rect expandedRoi(const cv::Rect &box, int width, int height) {
      double cx = box.x + box.width * 0.5;
      double cy = box.y + box.height * 0.5;
      double roiW = std::max(2.0, box.width * kPupilRoiExpansionFactor);
      double roiH = std::max(2.0, box.height * kPupilRoiExpansionFactor);
      return clippedRect(cx - roiW * 0.5, cy - roiH * 0.5, cx + roiW * 0.5, cy + roiH * 0.5, width, height);
    }

    OnnxInferenceSession inference_;
  };

private:
  struct GrayHistoryFrame {
    QImage gray;
    double timestamp = 0.0;
  };

  static std::vector<float> makeRoiPatch(const QImage &gray, const cv::Rect &roi) {
    QRect roiRect(roi.x, roi.y, roi.width, roi.height);
    roiRect = roiRect.intersected(gray.rect());
    if (roiRect.isEmpty()) {
      return {};
    }

    QImage patchImage =
        gray.copy(roiRect).scaled(kPupilRoiSize, kPupilRoiSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    if (patchImage.isNull()) {
      return {};
    }

    std::vector<float> pixels(static_cast<size_t>(patchImage.width() * patchImage.height()));
    for (int y = 0; y < patchImage.height(); ++y) {
      const uchar *line = patchImage.constScanLine(y);
      for (int x = 0; x < patchImage.width(); ++x) {
        pixels[static_cast<size_t>(y * patchImage.width() + x)] = static_cast<float>(line[x]) / 255.0f;
      }
    }
    return pixels;
  }

  void run() {
    for (;;) {
      WorkItem work;
      {
        std::unique_lock<std::mutex> lock(mutex_);
        cv_.wait(lock, [this] { return stopRequested_ || !queue_.empty(); });
        if (stopRequested_) {
          return;
        }
        work = std::move(queue_.back());
        queue_.clear();
      }

      process(work.currentFrame, work.previousFrames);
    }
  }

  void process(const Snapshot &snapshot, const std::vector<Snapshot> &previousFrames) {
    QImage image = framePreprocessor_ ? framePreprocessor_(snapshot) : QImage{};
    if (image.isNull()) {
      return;
    }

    std::string inferenceError;
    PupilDetection detection = detector_.detect(image, &inferenceError);
    if (!detection.valid) {
      std::lock_guard<std::mutex> lock(mutex_);
      resetStateLocked();
      result_ = Result{};
      result_.error = inferenceError.empty() ? "Pupil not detected." : inferenceError;
      return;
    }

    QImage currentGray = image.convertToFormat(QImage::Format_Grayscale8);
    if (currentGray.isNull()) {
      return;
    }

    std::vector<GrayHistoryFrame> history;
    history.reserve(previousFrames.size());
    for (const Snapshot &previousSnapshot : previousFrames) {
      auto cached = std::find_if(grayHistoryCache_.begin(), grayHistoryCache_.end(), [&](const GrayHistoryFrame &item) {
        return item.timestamp == previousSnapshot.steadySeconds;
      });
      if (cached != grayHistoryCache_.end()) {
        history.push_back(*cached);
        continue;
      }
      QImage previousImage = framePreprocessor_ ? framePreprocessor_(previousSnapshot) : QImage{};
      if (previousImage.isNull()) {
        continue;
      }
      QImage previousGray = previousImage.convertToFormat(QImage::Format_Grayscale8);
      if (previousGray.isNull()) {
        continue;
      }
      GrayHistoryFrame grayFrame{std::move(previousGray), previousSnapshot.steadySeconds};
      history.push_back(grayFrame);
      grayHistoryCache_.push_back(std::move(grayFrame));
      while (grayHistoryCache_.size() > static_cast<size_t>(kPupilBackendHistoryMaxFrames)) {
        grayHistoryCache_.pop_front();
      }
    }

    if (grayHistoryCache_.empty() || grayHistoryCache_.back().timestamp != snapshot.steadySeconds) {
      grayHistoryCache_.push_back(GrayHistoryFrame{currentGray, snapshot.steadySeconds});
    }
    while (grayHistoryCache_.size() > static_cast<size_t>(kPupilBackendHistoryMaxFrames)) {
      grayHistoryCache_.pop_front();
    }

    int usablePreviousFrames = std::min(static_cast<int>(history.size()), kPupilPreviousFrameCount);
    bool dataQualityOk = false;
    double diffMeanNorm = 0.0;
    double diffMaxNorm = 0.0;
    std::string cropError;
    if (usablePreviousFrames >= kPupilPreviousFrameCount) {
      std::vector<float> currentPatch = makeRoiPatch(currentGray, detection.roi);
      if (currentPatch.empty()) {
        return;
      }
      double sum = 0.0;
      double maxDiff = 0.0;
      size_t firstHistoryIndex = history.size() - static_cast<size_t>(kPupilPreviousFrameCount);
      for (size_t i = firstHistoryIndex; i < history.size(); ++i) {
        const GrayHistoryFrame &previous = history[i];
        std::vector<float> previousPatch = makeRoiPatch(previous.gray, detection.roi);
        if (previousPatch.size() != currentPatch.size()) {
          cropError = "Pupil ROI could not be cropped from prior frames.";
          break;
        }
        double diff = trimmedMeanAbsDiff(previousPatch, currentPatch);
        sum += diff;
        maxDiff = std::max(maxDiff, diff);
      }
      if (cropError.empty()) {
        diffMeanNorm = sum / static_cast<double>(kPupilPreviousFrameCount);
        diffMaxNorm = maxDiff;
        dataQualityOk = true;
      }
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (!cropError.empty()) {
      resetStateLocked();
      result_ = Result{};
      result_.error = cropError;
      return;
    }

    Result next;
    next.valid = true;
    next.pupilDetected = true;
    next.confidence = detection.confidence;
    next.windowFrames = usablePreviousFrames + 1;
    next.roiX = detection.roi.x;
    next.roiY = detection.roi.y;
    next.roiWidth = detection.roi.width;
    next.roiHeight = detection.roi.height;
    next.frame = snapshot;
    next.orientedFrame = image;
    next.ellipse = detection.ellipse;

    if (dataQualityOk) {
      next.diffMeanNorm = diffMeanNorm;
      next.diffMaxNorm = diffMaxNorm;
      next.dataQualityOk = true;
      double deltaSeconds = lastResultTimestamp_ > 0.0 ? snapshot.steadySeconds - lastResultTimestamp_ : 0.0;
      bool stableNow = next.diffMaxNorm <= kPupilStableDiffThreshold;
      next.stableSeconds = stableNow ? result_.stableSeconds + std::max(0.0, deltaSeconds) : 0.0;
      next.stable = next.stableSeconds >= kCalibrationStableSeconds;
    }

    lastResultTimestamp_ = snapshot.steadySeconds;
    result_ = next;
  }

  void resetStateLocked() {
    lastResultTimestamp_ = 0.0;
  }

  mutable std::mutex mutex_;
  std::condition_variable cv_;
  std::thread worker_;
  bool running_ = false;
  bool stopRequested_ = false;
  std::deque<WorkItem> queue_;
  double lastResultTimestamp_ = 0.0;
  FramePreprocessor framePreprocessor_;
  std::deque<GrayHistoryFrame> grayHistoryCache_;
  std::string backendName_;
  bool usingGpu_ = false;
  PupilYoloSegDetector detector_;
  Result result_;
};

// All transport resources live on the capture control thread. Only the
// driver callbacks cross into the worker; no transport owns UI state.
class LibUvcBackend final : public etcap::ICameraBackend {
public:
  ~LibUvcBackend() override { stop(); }
  etcap::CaptureBackend backendType() const override { return etcap::CaptureBackend::LibUvc; }
  bool start(const etcap::CameraBackendConfig &cfg, etcap::FrameCallback frame, etcap::ErrorCallback error) override {
    stop();
    onFrame_ = std::move(frame);
    auto ok = [&](uvc_error_t rc, const char *step) {
      if (rc == UVC_SUCCESS) return true;
      error(std::string(step) + ": " + uvc_strerror(rc) + " (" + std::to_string(rc) + ")");
      return false;
    };
    if (!ok(uvc_init(&ctx_, nullptr), "uvc_init")) return false;
    uvc_device_t **list = nullptr;
    if (!ok(uvc_get_device_list(ctx_, &list), "uvc_get_device_list")) return false;
    for (size_t i = 0; list[i] && !device_; ++i) {
      uvc_device_descriptor_t *desc = nullptr;
      if (uvc_get_device_descriptor(list[i], &desc) != UVC_SUCCESS || !desc) continue;
      if ((!cfg.vid || cfg.vid == desc->idVendor) && (!cfg.pid || cfg.pid == desc->idProduct) &&
          (cfg.serial.empty() || cfg.serial == safe(desc->serialNumber)) &&
          (!cfg.bus || cfg.bus == uvc_get_bus_number(list[i])) &&
          (!cfg.address || cfg.address == uvc_get_device_address(list[i]))) {
        device_ = list[i];
        uvc_ref_device(device_);
      }
      uvc_free_device_descriptor(desc);
    }
    uvc_free_device_list(list, 1);
    if (!device_) { error("Camera not found: " + cfg.label); return false; }
    if (!ok(uvc_open_subdevice(device_, &handle_, kDetachKernelDriver, cfg.subdevice), "uvc_open_subdevice")) return false;
    uvc_stream_ctrl_t ctrl{};
    if (!ok(uvc_get_stream_ctrl_format_size(handle_, &ctrl, UVC_FRAME_FORMAT_MJPEG, cfg.width, cfg.height,
                                            cfg.descriptorFps, kDetachKernelDriver), "uvc_get_stream_ctrl_format_size")) return false;
    if (cfg.overrideInterval) {
      ctrl.dwFrameInterval = 10000000u / static_cast<uint32_t>(cfg.actualFps);
      if (!ok(uvc_probe_stream_ctrl(handle_, &ctrl, kDetachKernelDriver), "uvc_probe_stream_ctrl")) return false;
    }
    if (!ok(uvc_stream_open_ctrl(handle_, &stream_, &ctrl, kDetachKernelDriver), "uvc_stream_open_ctrl")) return false;
    return ok(uvc_stream_start(stream_, &callback, this, cfg.bandwidthFactor, 0), "uvc_stream_start");
  }
  void stop() override {
    if (stream_) { uvc_stream_close(stream_); stream_ = nullptr; } // stops and joins callback thread
    if (handle_) { uvc_close(handle_); handle_ = nullptr; }
    if (device_) { uvc_unref_device(device_); device_ = nullptr; }
    if (ctx_) { uvc_exit(ctx_); ctx_ = nullptr; }
    onFrame_ = {};
  }
private:
  static void callback(uvc_frame_t *f, void *user) noexcept {
    if (!f || !f->data || !f->data_bytes) return;
    try {
      static_cast<LibUvcBackend *>(user)->onFrame_({static_cast<const char *>(f->data), f->data_bytes,
          f->width, f->height, f->sequence, true, nowSeconds(), etcap::nowWallUtcSeconds(), timevalToSeconds(f->capture_time)});
    } catch (...) { /* Never unwind through libuvc's C streaming thread. */ }
  }
  etcap::FrameCallback onFrame_;
  uvc_context_t *ctx_ = nullptr;
  uvc_device_t *device_ = nullptr;
  uvc_device_handle_t *handle_ = nullptr;
  uvc_stream_handle_t *stream_ = nullptr;
};

class FfmpegBackend final : public etcap::ICameraBackend {
public:
  ~FfmpegBackend() override { stop(); }
  etcap::CaptureBackend backendType() const override { return etcap::CaptureBackend::DirectShowFfmpeg; }
  bool start(const etcap::CameraBackendConfig &cfg, etcap::FrameCallback frame, etcap::ErrorCallback error) override {
    stop();
    width_ = cfg.width; height_ = cfg.height;
    frame_ = std::move(frame); error_ = std::move(error);
    sequence_ = 0; scan_ = 2; buffer_.clear(); lastError_.clear();
    process_.setProgram(ffmpegExecutablePath());
    process_.setArguments({"-hide_banner", "-loglevel", "error", "-f", "dshow", "-rtbufsize", "128M", "-vcodec", "mjpeg",
        "-video_size", QString("%1x%2").arg(width_).arg(height_), "-framerate", QString::number(cfg.descriptorFps),
        "-i", "video=" + QString::fromStdString(cfg.dshowAltName), "-c:v", "copy", "-flush_packets", "1", "-f", "mjpeg", "pipe:1"});
    process_.start();
    if (process_.waitForStarted(3000)) return true;
    error_("Failed to launch ffmpeg: " + process_.errorString().toStdString());
    return false;
  }
  bool service() override {
    process_.waitForReadyRead(5);
    auto err = process_.readAllStandardError();
    if (!err.isEmpty()) lastError_ = err.right(1024).trimmed();
    buffer_ += process_.readAllStandardOutput();
    while (!buffer_.isEmpty()) {
      qsizetype start = buffer_.indexOf("\xff\xd8");
      if (start < 0) { buffer_ = buffer_.endsWith('\xff') ? buffer_.right(1) : QByteArray(); scan_ = 2; break; }
      if (start > 0) { buffer_.remove(0, start); scan_ = 2; }
      const qsizetype end = buffer_.indexOf("\xff\xd9", scan_);
      if (end < 0) {
        scan_ = std::max<qsizetype>(2, buffer_.size() - 1);
        if (buffer_.size() > 16 * 1024 * 1024) { buffer_.clear(); scan_ = 2; }
        break;
      }
      const size_t bytes = static_cast<size_t>(end + 2);
      frame_({buffer_.constData(), bytes, width_, height_, ++sequence_, false, nowSeconds(), etcap::nowWallUtcSeconds(), 0.0});
      buffer_.remove(0, end + 2); scan_ = 2;
    }
    if (process_.state() != QProcess::NotRunning) return true;
    error_("DirectShow ffmpeg exited: " + lastError_.toStdString());
    return false;
  }
  void stop() override {
    if (process_.state() == QProcess::NotRunning) return;
    process_.closeReadChannel(QProcess::StandardOutput);
    process_.terminate();
    if (!process_.waitForFinished(250)) { process_.kill(); process_.waitForFinished(1000); }
  }
private:
  QProcess process_;
  QByteArray buffer_, lastError_;
  qsizetype scan_ = 2;
  uint32_t width_ = 0, height_ = 0, sequence_ = 0;
  etcap::FrameCallback frame_;
  etcap::ErrorCallback error_;
};

class UvcCameraWorker {
public:
  explicit UvcCameraWorker(CameraSpec spec) : spec_(std::move(spec)) {}

  ~UvcCameraWorker() {
    stop();
  }

  UvcCameraWorker(const UvcCameraWorker &) = delete;
  UvcCameraWorker &operator=(const UvcCameraWorker &) = delete;

  void start() {
    if (!enabled()) {
      resetSnapshot(kDisabledStatusText);
      return;
    }
    if (running_.exchange(true)) {
      return;
    }
    stopRequested_.store(false, std::memory_order_relaxed);
    receivedFrameCount_.store(0, std::memory_order_relaxed);
    lastFrameSteadySeconds_.store(0.0, std::memory_order_relaxed);
    if (thread_.joinable()) {
      thread_.join();
    }
    thread_ = std::thread([this] { run(); });
  }

  void stop() {
    stopRequested_.store(true, std::memory_order_relaxed);
    running_.store(false);
    if (thread_.joinable()) {
      thread_.join();
    }
    stopRecording();
  }

  bool waitForFirstFrame(int timeoutMs) const {
    if (!enabled() || timeoutMs <= 0) {
      return receivedFrameCount_.load(std::memory_order_relaxed) > 0;
    }
    constexpr int kPollMs = 20;
    int elapsedMs = 0;
    while (running_.load(std::memory_order_relaxed) && !stopRequested_.load(std::memory_order_relaxed)) {
      if (receivedFrameCount_.load(std::memory_order_relaxed) > 0) {
        return true;
      }
      if (elapsedMs >= timeoutMs) {
        break;
      }
      const int stepMs = std::min(kPollMs, timeoutMs - elapsedMs);
      std::this_thread::sleep_for(std::chrono::milliseconds(stepMs));
      elapsedMs += stepMs;
    }
    return receivedFrameCount_.load(std::memory_order_relaxed) > 0;
  }

  void resetSnapshot(const std::string &message) {
    std::lock_guard<std::mutex> lock(frameMutex_);
    snapshot_ = Snapshot{};
    snapshot_.error = message;
    fpsCount_.store(0);
    fps_.store(0.0);
    receivedFrameCount_.store(0, std::memory_order_relaxed);
    lastFrameSteadySeconds_.store(0.0, std::memory_order_relaxed);
    fpsStartSeconds_ = nowSeconds();
  }

  Snapshot snapshot() const {
    std::lock_guard<std::mutex> lock(frameMutex_);
    return snapshot_;
  }

  QImage preprocessedPreviewImage(const Snapshot &snapshot) const {
    QImage decoded = decodeSnapshotImage(snapshot);
    if (decoded.isNull()) {
      return {};
    }

    const bool needsUndistort = spec_.fisheye.enabled;
    const bool needsRotate = spec_.rotate180;
    if (!needsUndistort && !needsRotate) {
      return decoded;
    }

    QImage rgb = decoded.convertToFormat(QImage::Format_RGB888);
    if (rgb.isNull()) {
      return {};
    }
    cv::Mat rawRgb(rgb.height(), rgb.width(), CV_8UC3, rgb.bits(), rgb.bytesPerLine());
    cv::Mat transformed = rawRgb;
    cv::Mat undistorted;
    cv::Mat rotated;

    if (needsUndistort) {
      cv::Mat map1;
      cv::Mat map2;
      {
        std::lock_guard<std::mutex> transformLock(previewTransformMutex_);
        if (!ensureFisheyeMaps(rawRgb.size())) {
          return {};
        }
        // Keep shallow references so remap can run without holding the UI/detector map-initialization lock.
        map1 = undistortMap1_;
        map2 = undistortMap2_;
      }
      try {
        cv::remap(rawRgb, undistorted, map1, map2, cv::INTER_LINEAR, cv::BORDER_CONSTANT);
      } catch (const cv::Exception &) {
        return {};
      }
      if (undistorted.empty()) {
        return {};
      }
      transformed = undistorted;
    }

    if (needsRotate) {
      cv::rotate(transformed, rotated, cv::ROTATE_180);
      if (rotated.empty()) {
        return {};
      }
      transformed = rotated;
    }

    return QImage(transformed.data, transformed.cols, transformed.rows, static_cast<qsizetype>(transformed.step),
                  QImage::Format_RGB888)
        .copy();
  }

  bool startRecording(const std::filesystem::path &mjpegPath) {
    return recorder_.start(mjpegPath, spec_.actualFps, spec_.backend == etcap::CaptureBackend::LibUvc);
  }

  void finishRecordingInput() { recorder_.finishInput(); }
  void stopRecording() { recorder_.stop(); }
  const etcap::ChannelQualityStats &lastRecorderStats() const { return recorder_.lastStats(); }
  etcap::CaptureBackend activeBackend() const { return activeBackend_.load(); }

  const CameraSpec &spec() const {
    return spec_;
  }

  bool enabled() const {
    return cameraSpecEnabled(spec_);
  }

  void setFrameObserver(std::function<void(const Snapshot &)> observer) {
    std::lock_guard<std::mutex> lock(observerMutex_);
    frameObserver_ = std::move(observer);
  }

  void setSpec(CameraSpec spec) {
    // Always join a previous attempt before mutating the spec. A failed stream can have running_ == false while its
    // thread is still unwinding and releasing the WinUSB interface.
    stop();
    spec_ = std::move(spec);
    activeBackend_.store(spec_.backend);
    {
      std::lock_guard<std::mutex> transformLock(previewTransformMutex_);
      undistortMapProfile_.clear();
      undistortMapSize_ = cv::Size();
      undistortMap1_.release();
      undistortMap2_.release();
    }
    resetSnapshot(enabled() ? "Detecting " + spec_.label + " camera..." : kDisabledStatusText);
  }

private:
  void setError(const std::string &error) {
    std::lock_guard<std::mutex> lock(frameMutex_);
    snapshot_.error = error;
  }

  bool ensureFisheyeMaps(const cv::Size &frameSize) const {
    const FisheyeCalibration &fisheye = spec_.fisheye;
    if (!fisheye.enabled || frameSize.width <= 0 || frameSize.height <= 0 ||
        frameSize.width != fisheye.imageWidth || frameSize.height != fisheye.imageHeight) {
      return false;
    }
    if (!undistortMap1_.empty() && !undistortMap2_.empty() && undistortMapSize_ == frameSize &&
        undistortMapProfile_ == fisheye.profile) {
      return true;
    }

    cv::Mat cameraMatrix;
    cv::Mat distortionCoefficients;
    cv::Mat newCameraMatrix;
    fisheye.cameraMatrix.convertTo(cameraMatrix, CV_64F);
    fisheye.distortionCoefficients.reshape(1, 1).convertTo(distortionCoefficients, CV_64F);
    fisheye.newCameraMatrix.convertTo(newCameraMatrix, CV_64F);
    if (cameraMatrix.rows != 3 || cameraMatrix.cols != 3 || distortionCoefficients.total() < 4 ||
        newCameraMatrix.rows != 3 || newCameraMatrix.cols != 3) {
      return false;
    }

    const double fx = cameraMatrix.at<double>(0, 0);
    const double skew = cameraMatrix.at<double>(0, 1);
    const double fy = cameraMatrix.at<double>(1, 1);
    const double cx = cameraMatrix.at<double>(0, 2);
    const double cy = cameraMatrix.at<double>(1, 2);
    double newFx = newCameraMatrix.at<double>(0, 0);
    double newFy = newCameraMatrix.at<double>(1, 1);
    double newCx = newCameraMatrix.at<double>(0, 2);
    double newCy = newCameraMatrix.at<double>(1, 2);
    const double k1 = distortionCoefficients.at<double>(0, 0);
    const double k2 = distortionCoefficients.at<double>(0, 1);
    const double k3 = distortionCoefficients.at<double>(0, 2);
    const double k4 = distortionCoefficients.at<double>(0, 3);
    if (fx == 0.0 || fy == 0.0 || newFx == 0.0 || newFy == 0.0) {
      return false;
    }
    if (eyePreviewUsesFullFrameTransform(spec_)) {
      newFx = fx * kEyePreviewUndistortFocalScale;
      newFy = fy * kEyePreviewUndistortFocalScale;
      newCx = cx;
      newCy = cy;
    }

    undistortMap1_.create(frameSize, CV_32FC1);
    undistortMap2_.create(frameSize, CV_32FC1);
    for (int y = 0; y < frameSize.height; ++y) {
      float *mapX = undistortMap1_.ptr<float>(y);
      float *mapY = undistortMap2_.ptr<float>(y);
      for (int x = 0; x < frameSize.width; ++x) {
        double xu = (static_cast<double>(x) - newCx) / newFx;
        double yu = (static_cast<double>(y) - newCy) / newFy;
        double r = std::sqrt(xu * xu + yu * yu);
        double scale = 1.0;
        if (r > 1e-12) {
          double theta = std::atan(r);
          double theta2 = theta * theta;
          double theta4 = theta2 * theta2;
          double theta6 = theta4 * theta2;
          double theta8 = theta4 * theta4;
          double thetaD = theta * (1.0 + k1 * theta2 + k2 * theta4 + k3 * theta6 + k4 * theta8);
          scale = thetaD / r;
        }
        double xd = xu * scale;
        double yd = yu * scale;
        mapX[x] = static_cast<float>(fx * xd + skew * yd + cx);
        mapY[x] = static_cast<float>(fy * yd + cy);
      }
    }

    undistortMapSize_ = frameSize;
    undistortMapProfile_ = fisheye.profile;
    return !undistortMap1_.empty() && !undistortMap2_.empty();
  }

  bool runCaptureAttempt(etcap::CaptureBackend type, const std::string &path) {
    std::unique_ptr<etcap::ICameraBackend> backend;
    switch (type) {
    case etcap::CaptureBackend::LibUvc: backend = std::make_unique<LibUvcBackend>(); break;
    case etcap::CaptureBackend::DirectShowNative: backend = std::make_unique<etcap::NativeDirectShowBackend>(); break;
    case etcap::CaptureBackend::DirectShowFfmpeg: backend = std::make_unique<FfmpegBackend>(); break;
    }
    etcap::CameraBackendConfig cfg{spec_.vid, spec_.pid, spec_.serial, spec_.bus, spec_.address, spec_.subdevice,
        path, spec_.width, spec_.height, spec_.descriptorFps, spec_.actualFps, spec_.overrideInterval,
        spec_.bandwidthFactor, spec_.label};
    activeBackend_.store(backend->backendType());
    receivedFrameCount_.store(0);
    lastFrameSteadySeconds_.store(0);
    const bool started = backend->start(cfg, [this](const etcap::RawFrameView &f) { onRawJpegFrame(f); },
                                        [this](const std::string &e) { setError(e); });
    const double start = nowSeconds();
    const bool uvc = type == etcap::CaptureBackend::LibUvc;
    while (started && running_.load() && backend->service()) {
      const double last = lastFrameSteadySeconds_.load();
      const double elapsedMs = (nowSeconds() - (last > 0 ? last : start)) * 1000;
      const int timeout = last > 0 ? (uvc ? kUvcFrameStallTimeoutMs : kDshowFrameStallTimeoutMs)
                                   : (uvc ? kUvcFirstFrameTimeoutMs : kDshowFirstFrameTimeoutMs);
      if (elapsedMs >= timeout) { setError("Camera frame delivery timed out: " + spec_.label); break; }
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    backend->stop();
    return running_.load();
  }

  bool waitForRestartDelay() const {
    constexpr int kPollMs = 25;
    for (int elapsedMs = 0; elapsedMs < kUvcRestartDelayMs; elapsedMs += kPollMs) {
      if (!running_.load() || stopRequested_.load(std::memory_order_relaxed)) {
        return false;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(kPollMs));
    }
    return running_.load() && !stopRequested_.load(std::memory_order_relaxed);
  }

  void run() {
    auto type = spec_.backend;
    auto path = spec_.dshowAltName;
    const auto mode = trimAndLowerAscii(readEnvString("ETCAP_CAPTURE_BACKEND"));
    const bool autoMode = mode.empty() || mode == "auto";
    for (int attempt = 1;
         attempt <= kUvcMaxStartAttempts && running_.load() && !stopRequested_.load(std::memory_order_relaxed);
         ++attempt) {
      if (attempt > 1) {
        resetSnapshot("Retrying " + spec_.label + " camera (attempt " + std::to_string(attempt) + "/" +
                      std::to_string(kUvcMaxStartAttempts) + ")...");
      }
      const bool retryRequested = runCaptureAttempt(type, path);
      if (retryRequested && autoMode && type == etcap::CaptureBackend::DirectShowNative && !receivedFrameCount_.load()) {
        // FFmpeg exposes the same Windows moniker with @device:pnp: rewritten
        // to @device_pnp_. Never retry by friendly name (identical Lite eyes).
        const auto rawPath = trimAndLowerAscii(spec_.dshowAltName);
        for (const auto &device : enumerateFfmpegDevices()) {
          auto alt = trimAndLowerAscii(device.dshowAltName);
          if (alt == rawPath || (alt.rfind("@device_pnp_", 0) == 0 && alt.substr(12) == rawPath)) {
            type = etcap::CaptureBackend::DirectShowFfmpeg;
            path = device.dshowAltName;
            break;
          }
        }
      }
      if (!retryRequested || !running_.load() || stopRequested_.load(std::memory_order_relaxed)) {
        break;
      }
      if (attempt == kUvcMaxStartAttempts) {
        Snapshot failure = snapshot();
        std::string reason = failure.error.empty() ? "no frames were delivered" : failure.error;
        setError("Camera failed after " + std::to_string(kUvcMaxStartAttempts) + " start attempts: " + reason);
        break;
      }
      if (!waitForRestartDelay()) {
        break;
      }
    }
    running_.store(false);
  }

  void onRawJpegFrame(const etcap::RawFrameView &f) {
    const auto *data = f.data;
    const auto dataBytes = f.bytes;
    const auto width = f.width, height = f.height, sequence = f.sequence;
    const double captureSeconds = f.captureSeconds;
    if (data == nullptr || dataBytes == 0 ||
        dataBytes > static_cast<size_t>(std::numeric_limits<int>::max())) {
      return;
    }
    const double ts = f.steadySeconds;
    recorder_.enqueue(data, dataBytes, width, height, sequence, f.sequenceAuthoritative, ts, f.wallUtcSeconds, captureSeconds);
    lastFrameSteadySeconds_.store(ts, std::memory_order_relaxed);
    receivedFrameCount_.fetch_add(1, std::memory_order_relaxed);
    int count = ++fpsCount_;
    double elapsed = ts - fpsStartSeconds_;
    if (elapsed >= 1.0) {
      fps_.store(count / elapsed);
      fpsCount_.store(0);
      fpsStartSeconds_ = ts;
    }

    Snapshot current;
    current.jpeg = QByteArray(data, static_cast<qsizetype>(dataBytes));
    current.fps = fps_.load();
    current.steadySeconds = ts;
    current.captureSeconds = captureSeconds;
    current.sequence = sequence;
    current.width = width;
    current.height = height;
    current.bytes = static_cast<size_t>(current.jpeg.size());
    current.hasFrame = true;
    current.hasCaptureTime = current.captureSeconds > 0.0;

    {
      std::lock_guard<std::mutex> lock(frameMutex_);
      snapshot_ = current;
      snapshot_.error.clear();
    }

    std::function<void(const Snapshot &)> observer;
    {
      std::lock_guard<std::mutex> lock(observerMutex_);
      observer = frameObserver_;
    }
    if (observer) {
      observer(current);
    }

  }

  CameraSpec spec_;
  std::atomic<bool> running_{false};
  std::atomic<bool> stopRequested_{false};
  std::thread thread_;

  mutable std::mutex frameMutex_;
  Snapshot snapshot_;
  mutable std::mutex observerMutex_;
  std::function<void(const Snapshot &)> frameObserver_;

  mutable std::mutex previewTransformMutex_;
  mutable std::string undistortMapProfile_;
  mutable cv::Size undistortMapSize_;
  mutable cv::Mat undistortMap1_;
  mutable cv::Mat undistortMap2_;

  std::atomic<int> fpsCount_{0};
  std::atomic<double> fps_{0.0};
  std::atomic<uint64_t> receivedFrameCount_{0};
  std::atomic<double> lastFrameSteadySeconds_{0.0};
  std::atomic<double> fpsStartSeconds_{nowSeconds()};

  etcap::AsyncChannelRecorder recorder_;
  std::atomic<etcap::CaptureBackend> activeBackend_{etcap::CaptureBackend::LibUvc};
};

class CameraPanel final : public QWidget {
public:
  struct MappedOverlayPoint {
    QPointF point;
    QColor color;
    QString label;
  };

  CameraPanel(QString label, QSize fixedSize, bool rotate180, QWidget *parent = nullptr)
      : QWidget(parent), label_(std::move(label)), rotate180_(rotate180) {
    setAccessibleName(label_ + " | initializing");
    setMinimumSize(QSize(1, 1));
    resize(fixedSize);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
  }

  void setRotate180(bool rotate180) {
    rotate180_ = rotate180;
  }

  void setSnapshot(const Snapshot &snapshot) {
    applySnapshot(snapshot);
    overlayStatus_.clear();
    overlayPoints_.clear();
    update();
  }

  void setSnapshotAndOverlay(const Snapshot &snapshot, const QRect &roi, const PupilEllipse &ellipse,
                             const QString &status = {}, const QColor &statusColor = QColor("#37ff73")) {
    applySnapshot(snapshot);
    overlayRoi_ = roi;
    overlayEllipse_ = ellipse;
    overlayStatus_ = status;
    overlayStatusColor_ = statusColor;
    overlayPoints_.clear();
    update();
  }

  void setSnapshotAndMappedPoint(const Snapshot &snapshot, const QPointF &point) {
    applySnapshot(snapshot);
    overlayRoi_ = QRect();
    overlayEllipse_ = PupilEllipse{};
    overlayStatus_.clear();
    overlayPoints_ = {MappedOverlayPoint{point, QColor("#37ff73"), ""}};
    update();
  }

  void setSnapshotAndMappedPoints(const Snapshot &snapshot, const std::vector<MappedOverlayPoint> &points) {
    applySnapshot(snapshot);
    overlayRoi_ = QRect();
    overlayEllipse_ = PupilEllipse{};
    overlayStatus_.clear();
    overlayPoints_ = points;
    update();
  }

  void setOrientedImageAndOverlay(const Snapshot &snapshot, const QImage &image, const QRect &roi,
                                  const PupilEllipse &ellipse, const QString &status = {},
                                  const QColor &statusColor = QColor("#37ff73")) {
    applyOrientedImage(snapshot, image);
    overlayRoi_ = roi;
    overlayEllipse_ = ellipse;
    overlayStatus_ = status;
    overlayStatusColor_ = statusColor;
    overlayPoints_.clear();
    update();
  }

  void setOverlayRoi(const QRect &roi) {
    overlayRoi_ = roi;
    overlayEllipse_ = PupilEllipse{};
    overlayStatus_.clear();
    overlayPoints_.clear();
    update();
  }

  void setOverlayPupil(const QRect &roi, const PupilEllipse &ellipse) {
    overlayRoi_ = roi;
    overlayEllipse_ = ellipse;
    overlayStatus_.clear();
    overlayPoints_.clear();
    update();
  }

  void setUiScale(double scale) {
    uiScale_ = std::max(kMinUiScale, scale);
    update();
  }

protected:
  void paintEvent(QPaintEvent *) override {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    QPainterPath panelPath;
    panelPath.addRoundedRect(QRectF(rect().adjusted(0, 0, -1, -1)), scaled(8), scaled(8));
    painter.fillPath(panelPath, QColor("#262626"));
    painter.setClipPath(panelPath);

    if (!image_.isNull()) {
      QImage scaled = image_.scaled(size(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
      QPoint topLeft((width() - scaled.width()) / 2, (height() - scaled.height()) / 2);
      painter.drawImage(topLeft, scaled);
      double sx = imageSourceWidth_ > 0 ? scaled.width() / static_cast<double>(imageSourceWidth_) : 0.0;
      double sy = imageSourceHeight_ > 0 ? scaled.height() / static_cast<double>(imageSourceHeight_) : 0.0;
      auto mapPoint = [&](const QPointF &point) {
        return QPointF(topLeft.x() + point.x() * sx, topLeft.y() + point.y() * sy);
      };
      QRect roi = overlayRoi_;
      if (!roi.isNull() && imageSourceWidth_ > 0 && imageSourceHeight_ > 0) {
        auto drawEllipseOverlay = [&](const PupilEllipse &ellipse, const QPen &pen) {
          if (!ellipse.valid) {
            return;
          }
          QPointF center(topLeft.x() + ellipse.cx * sx, topLeft.y() + ellipse.cy * sy);
          painter.save();
          painter.translate(center);
          painter.rotate(ellipse.thetaRadians * 180.0 / kPi);
          painter.setPen(pen);
          painter.setBrush(Qt::NoBrush);
          painter.drawEllipse(QPointF(0.0, 0.0), ellipse.majorRadius * sx, ellipse.minorRadius * sy);
          painter.restore();
        };

        QRectF drawRoi(topLeft.x() + roi.x() * sx, topLeft.y() + roi.y() * sy, roi.width() * sx, roi.height() * sy);
        painter.setPen(QPen(QColor("#00ff00"), 1));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(drawRoi);

        drawEllipseOverlay(overlayEllipse_, QPen(QColor("#00ff00"), 1));
      }

      if (!overlayPoints_.empty() && sx > 0.0 && sy > 0.0) {
        painter.setBrush(Qt::NoBrush);
        painter.setFont(scaledFont(12, true));
        for (const MappedOverlayPoint &overlay : overlayPoints_) {
          QPointF mapped = mapPoint(overlay.point);
          QColor color = overlay.color.isValid() ? overlay.color : QColor("#37ff73");
          painter.setPen(QPen(QColor("#101010"), 5));
          painter.drawEllipse(mapped, 16.0, 16.0);
          painter.drawLine(QPointF(mapped.x() - 26.0, mapped.y()), QPointF(mapped.x() + 26.0, mapped.y()));
          painter.drawLine(QPointF(mapped.x(), mapped.y() - 26.0), QPointF(mapped.x(), mapped.y() + 26.0));
          painter.setPen(QPen(color, 3));
          painter.drawEllipse(mapped, 16.0, 16.0);
          painter.drawLine(QPointF(mapped.x() - 26.0, mapped.y()), QPointF(mapped.x() + 26.0, mapped.y()));
          painter.drawLine(QPointF(mapped.x(), mapped.y() - 26.0), QPointF(mapped.x(), mapped.y() + 26.0));
          if (!overlay.label.isEmpty()) {
            QPointF textPos(mapped.x() + 22.0, mapped.y() - 18.0);
            painter.setPen(QPen(QColor("#101010"), 4));
            painter.drawText(textPos, overlay.label);
            painter.setPen(color);
            painter.drawText(textPos, overlay.label);
          }
        }
      }

      if (!overlayStatus_.isEmpty()) {
        painter.setFont(scaledFont(10, true));
        const int margin = std::max(1, static_cast<int>(std::round(10.0 * uiScale_)));
        const int statusHeight = std::max(1, static_cast<int>(std::round(22.0 * uiScale_)));
        QRect statusRect(margin, margin, std::max(1, width() - margin * 2), statusHeight);
        painter.setPen(QPen(QColor("#101010"), 4));
        painter.drawText(statusRect, Qt::AlignRight | Qt::AlignVCenter, overlayStatus_);
        painter.setPen(overlayStatusColor_);
        painter.drawText(statusRect, Qt::AlignRight | Qt::AlignVCenter, overlayStatus_);
      }
    }

    painter.setPen(QColor("#f5f5f5"));
    painter.setFont(scaledFont(10, true));
    painter.drawText(scaled(10), scaled(22), label_);

    if (image_.isNull()) {
      painter.setFont(scaledFont(16, true));
      painter.setPen(error_.isEmpty() ? QColor("#ff6b6b") : QColor("#ffcc44"));
      painter.drawText(rect(), Qt::AlignCenter, error_.isEmpty() ? "Camera not found" : error_);
    }

    painter.setClipping(false);
    painter.setPen(QPen(QColor("#f0f0f0"), std::max(1, scaled(1))));
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(rect().adjusted(1, 1, -2, -2), scaled(8), scaled(8));
  }

private:
  void applySnapshot(const Snapshot &snapshot) {
    fps_ = snapshot.fps;
    imageSourceWidth_ = static_cast<int>(snapshot.width);
    imageSourceHeight_ = static_cast<int>(snapshot.height);
    error_ = QString::fromStdString(snapshot.error);
    updateAccessibleState(snapshot);
    if (snapshot.hasFrame && !snapshot.jpeg.isEmpty()) {
      image_ = QImage::fromData(snapshot.jpeg, "JPG");
      if (!image_.isNull() && rotate180_) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
        image_ = image_.flipped(Qt::Horizontal | Qt::Vertical);
#else
        image_ = image_.mirrored(true, true);
#endif
      }
    } else if (!snapshot.hasFrame) {
      image_ = QImage();
    }
  }

  void applyOrientedImage(const Snapshot &snapshot, const QImage &image) {
    fps_ = snapshot.fps;
    error_ = QString::fromStdString(snapshot.error);
    updateAccessibleState(snapshot);
    if (!image.isNull()) {
      image_ = image;
      imageSourceWidth_ = image.width();
      imageSourceHeight_ = image.height();
    } else {
      image_ = QImage();
      imageSourceWidth_ = static_cast<int>(snapshot.width);
      imageSourceHeight_ = static_cast<int>(snapshot.height);
    }
  }

  void updateAccessibleState(const Snapshot &snapshot) {
    QString state = snapshot.hasFrame
                        ? QString("frame %1x%2, %3 fps")
                              .arg(snapshot.width)
                              .arg(snapshot.height)
                              .arg(snapshot.fps, 0, 'f', 1)
                        : (error_.isEmpty() ? QString("Camera not found") : error_);
    setAccessibleName(label_ + " | " + state);
    setAccessibleDescription(state);
  }

  int scaled(int value) const {
    return std::max(1, static_cast<int>(std::round(value * uiScale_)));
  }

  QFont scaledFont(int pixelSize, bool bold) const {
    QFont font("JetBrains Mono");
    font.setPixelSize(std::max(6, static_cast<int>(std::round(pixelSize * uiScale_))));
    font.setBold(bold);
    return font;
  }

  QString label_;
  bool rotate180_ = false;
  QImage image_;
  QRect overlayRoi_;
  PupilEllipse overlayEllipse_;
  QString overlayStatus_;
  QColor overlayStatusColor_{"#37ff73"};
  std::vector<MappedOverlayPoint> overlayPoints_;
  int imageSourceWidth_ = 0;
  int imageSourceHeight_ = 0;
  double fps_ = 0.0;
  double uiScale_ = 1.0;
  QString error_;
};

class CalibrationMarkerPreview final : public QWidget {
public:
  enum class PreviewMode {
    PointGrid,
    TrueSizeMarker
  };

  explicit CalibrationMarkerPreview(QWidget *parent = nullptr) : QWidget(parent) {
    setMinimumSize(420, 260);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  }

  void setPreviewMode(PreviewMode mode) {
    previewMode_ = mode;
    update();
  }

  void setMarkerScale(double scale) {
    markerScale_ = clampedCalibrationMarkerScale(scale);
    update();
  }

  void setSurfaceSize(const QSize &surfaceSize) {
    if (surfaceSize.isValid()) {
      surfaceSize_ = surfaceSize;
      update();
    }
  }

  void setPointCount(int pointCount) {
    pointCount_ = pointCount == kSixteenCalibrationPointCount ? kSixteenCalibrationPointCount
                  : pointCount == kFiveCalibrationPointCount ? kFiveCalibrationPointCount
                                                             : kNineCalibrationPointCount;
    update();
  }

protected:
  void paintEvent(QPaintEvent *) override {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    QColor surfaceColor("#262626");
    painter.fillRect(rect(), surfaceColor);

    double baseRadius =
        calibrationMarkerBaseRadiusForSize(surfaceSize_.width(), surfaceSize_.height(), markerScale_);
    double margin = std::clamp(std::min(width(), height()) * 0.055, 12.0, 36.0);
    QRectF bounds = QRectF(rect()).adjusted(margin, margin, -margin, -margin);
    if (bounds.width() <= 1.0 || bounds.height() <= 1.0) {
      return;
    }
    double surfaceW = std::max(1.0, static_cast<double>(surfaceSize_.width()));
    double surfaceH = std::max(1.0, static_cast<double>(surfaceSize_.height()));
    double scale = std::min(bounds.width() / surfaceW, bounds.height() / surfaceH);
    QSizeF previewSize(surfaceW * scale, surfaceH * scale);
    QRectF surfaceRect(QPointF(bounds.center().x() - previewSize.width() * 0.5,
                               bounds.center().y() - previewSize.height() * 0.5),
                       previewSize);

    painter.setPen(QPen(QColor(240, 240, 240, 90), 1));
    painter.setBrush(surfaceColor);
    painter.drawRect(surfaceRect);

    if (previewMode_ == PreviewMode::PointGrid) {
      double previewBaseRadius = baseRadius * scale;
      for (const QPointF &normalized : normalizedPointGrid()) {
        QPointF center(surfaceRect.left() + normalized.x() * surfaceRect.width(),
                       surfaceRect.top() + normalized.y() * surfaceRect.height());
        drawMarker(painter, center, previewBaseRadius, surfaceColor);
      }
    } else {
      drawMarker(painter, surfaceRect.center(), baseRadius, surfaceColor);
    }
  }

private:
  std::vector<QPointF> normalizedPointGrid() const {
    std::vector<QPointF> points;
    if (pointCount_ == kFiveCalibrationPointCount) {
      points.reserve(fivePointTargets().size());
      for (const FivePointTarget &target : fivePointTargets()) {
        points.push_back(target.normalized);
      }
      return points;
    }

    int columns = pointCount_ == kSixteenCalibrationPointCount ? 4 : 3;
    int rows = columns;
    double surfaceW = std::max(1.0, static_cast<double>(surfaceSize_.width()));
    double surfaceH = std::max(1.0, static_cast<double>(surfaceSize_.height()));
    double outerRadius = calibrationMarkerOuterRadiusForSize(surfaceW, surfaceH, markerScale_);
    double edgeX = std::clamp(kCalibrationOuterEdgeGap + outerRadius / surfaceW, 0.0, 0.5);
    double edgeY = std::clamp(kCalibrationOuterEdgeGap + outerRadius / surfaceH, 0.0, 0.5);
    points.reserve(static_cast<size_t>(pointCount_));
    for (int row = 0; row < rows; ++row) {
      for (int column = 0; column < columns; ++column) {
        double x = columns == 1 ? 0.5 : edgeX + column * (1.0 - 2.0 * edgeX) / (columns - 1);
        double y = rows == 1 ? 0.5 : edgeY + row * (1.0 - 2.0 * edgeY) / (rows - 1);
        points.push_back(QPointF(x, y));
      }
    }
    return points;
  }

  static void drawMarker(QPainter &painter, const QPointF &center, double baseRadius, const QColor &surfaceColor) {
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor("#f0f0f0"));
    painter.drawEllipse(center, std::max(1.0, baseRadius * kCalibrationMarkerOuterRadiusScale),
                        std::max(1.0, baseRadius * kCalibrationMarkerOuterRadiusScale));
    painter.setBrush(surfaceColor);
    painter.drawEllipse(center, std::max(1.0, baseRadius * kCalibrationMarkerCutoutRadiusScale),
                        std::max(1.0, baseRadius * kCalibrationMarkerCutoutRadiusScale));
    painter.setBrush(QColor(kCalibrationMarkerCenterColor));
    painter.drawEllipse(center, std::max(1.0, baseRadius * kCalibrationMarkerInnerBaseScale),
                        std::max(1.0, baseRadius * kCalibrationMarkerInnerBaseScale));
  }

  QSize surfaceSize_{1920, 1080};
  double markerScale_ = 1.0;
  int pointCount_ = kNineCalibrationPointCount;
  PreviewMode previewMode_ = PreviewMode::PointGrid;
};

class CalibrationWindow final : public QWidget {
public:
  explicit CalibrationWindow(QWidget *parent = nullptr) : QWidget(parent) {
    setWindowTitle("XDCLAB CAP Calibration");
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    animationTimer_.setInterval(100);
    QObject::connect(&animationTimer_, &QTimer::timeout, this, [this] { update(); });
  }

  void setExitCallback(std::function<void()> callback) {
    exitCallback_ = std::move(callback);
  }

  void setManualConfirmCallback(std::function<void()> callback) {
    manualConfirmCallback_ = std::move(callback);
  }

  void suppressExitCallback(bool suppress) {
    suppressExitCallback_ = suppress;
  }

  void setMarkerScale(double scale) {
    markerScale_ = clampedCalibrationMarkerScale(scale);
  }

  void beginCalibration(QScreen *screen) {
    state_ = State::Gap;
    normalizedPointMode_ = false;
    pointVisible_ = false;
    animationTimer_.stop();
    if (screen != nullptr) {
      setGeometry(screen->geometry());
    }
    showFullScreen();
    raise();
    activateWindow();
    update();
  }

  void showCalibrationPoint(int region) {
    state_ = State::Point;
    normalizedPointMode_ = false;
    currentRegion_ = region;
    pointVisible_ = true;
    markerColor_ = QColor("#f0f0f0");
    animationTimer_.stop();
    update();
  }

  void showFivePointCalibrationPoint(int region, const QPointF &normalized) {
    state_ = State::Point;
    normalizedPointMode_ = true;
    currentRegion_ = region;
    currentNormalizedPoint_ = normalized;
    pointVisible_ = true;
    markerColor_ = QColor("#f0f0f0");
    animationTimer_.stop();
    update();
  }

  void showGap(int nextRegion) {
    state_ = State::Gap;
    normalizedPointMode_ = false;
    currentRegion_ = nextRegion;
    pointVisible_ = false;
    animationTimer_.stop();
    update();
  }

  void showFivePointGap(int nextRegion, const QPointF &normalized) {
    state_ = State::Gap;
    normalizedPointMode_ = true;
    currentRegion_ = nextRegion;
    currentNormalizedPoint_ = normalized;
    pointVisible_ = false;
    animationTimer_.stop();
    update();
  }

  bool pointVisible() const {
    return state_ == State::Point && pointVisible_;
  }

  int currentRegion() const {
    return currentRegion_;
  }

  QPointF calibrationPointCenterForRegion(int region) const {
    return regionCenter(region);
  }

  QPointF currentPointCenter() const {
    if (normalizedPointMode_) {
      return normalizedPoint(currentNormalizedPoint_);
    }
    return regionCenter(currentRegion_);
  }

protected:
  void keyPressEvent(QKeyEvent *event) override {
    if (event->key() == Qt::Key_Escape) {
      close();
      return;
    }
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
      if (manualConfirmCallback_) {
        manualConfirmCallback_();
      }
      event->accept();
      return;
    }
    QWidget::keyPressEvent(event);
  }

  void closeEvent(QCloseEvent *event) override {
    animationTimer_.stop();
    QWidget::closeEvent(event);
    if (!suppressExitCallback_ && exitCallback_) {
      exitCallback_();
    }
  }

  void paintEvent(QPaintEvent *) override {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    if (state_ == State::Point) {
      painter.fillRect(rect(), QColor("#262626"));
      if (normalizedPointMode_) {
        drawMarker(painter, normalizedPoint(currentNormalizedPoint_));
      } else {
        drawMarker(painter, regionCenter(currentRegion_));
      }
    } else if (state_ == State::Gap) {
      painter.fillRect(rect(), QColor("#262626"));
    }
  }

private:
  enum class State {
    Gap,
    Point
  };

  struct Geometry {
    double w = 0.0;
    double h = 0.0;
    double markerD = 0.0;
  };

  Geometry geometry() const {
    Geometry g;
    g.w = width();
    g.h = height();
    g.markerD = calibrationMarkerBaseRadiusForSize(g.w, g.h, markerScale_);
    return g;
  }

  QPointF regionCenter(int region) const {
    static const std::array<QPointF, kNineCalibrationPointCount + 1> map = {
        QPointF(-1.0, -1.0), QPointF(0.2, 0.2), QPointF(0.5, 0.2), QPointF(0.8, 0.2),
        QPointF(0.2, 0.5),  QPointF(0.5, 0.5), QPointF(0.8, 0.5), QPointF(0.2, 0.8),
        QPointF(0.5, 0.8),  QPointF(0.8, 0.8)};
    Geometry g = geometry();
    if (region < 1 || region >= static_cast<int>(map.size())) {
      return QPointF(g.w / 2.0, g.h / 2.0);
    }
    return QPointF(map[static_cast<size_t>(region)].x() * g.w, map[static_cast<size_t>(region)].y() * g.h);
  }

  QPointF normalizedPoint(const QPointF &normalized) const {
    return QPointF(std::clamp(normalized.x(), 0.0, 1.0) * width(), std::clamp(normalized.y(), 0.0, 1.0) * height());
  }

  void drawMarker(QPainter &painter, const QPointF &center) {
    drawMarker(painter, center, markerColor_);
  }

  void drawMarker(QPainter &painter, const QPointF &center, const QColor &color) {
    Geometry g = geometry();

    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawEllipse(center, g.markerD * kCalibrationMarkerOuterRadiusScale,
                        g.markerD * kCalibrationMarkerOuterRadiusScale);
    painter.setBrush(QColor("#262626"));
    painter.drawEllipse(center, g.markerD * kCalibrationMarkerCutoutRadiusScale,
                        g.markerD * kCalibrationMarkerCutoutRadiusScale);
    painter.setBrush(QColor(kCalibrationMarkerCenterColor));
    double innerRadius = g.markerD * kCalibrationMarkerInnerBaseScale;
    painter.drawEllipse(center, innerRadius, innerRadius);
  }

  State state_ = State::Gap;
  int currentRegion_ = 1;
  bool pointVisible_ = false;
  bool normalizedPointMode_ = false;
  bool suppressExitCallback_ = false;
  QPointF currentNormalizedPoint_{0.5, 0.5};
  double markerScale_ = 1.0;
  QColor markerColor_{"#f0f0f0"};
  QTimer animationTimer_;
  std::function<void()> exitCallback_;
  std::function<void()> manualConfirmCallback_;
};

class MainWindow final : public QMainWindow {
public:
  explicit MainWindow(bool demoMode, QWidget *parent = nullptr)
      : QMainWindow(parent),
        scene_(scene1080pSpec()),
        leftEye_(liteEyeCameraSpec("Left Eye")),
        rightEye_(liteEyeCameraSpec("Right Eye")),
        scenePanel_("Scene", QSize(1280, 720), false),
        leftEyePanel_("Left Eye", QSize(480, 360), false),
        rightEyePanel_("Right Eye", QSize(480, 360), false),
        demoMode_(demoMode) {
    setWindowTitle("XDCLAB CAP");
    calibrationWindow_.setExitCallback([this] { stopCalibration(false); });
    calibrationWindow_.setManualConfirmCallback([this] { handleManualCalibrationConfirm(); });
    QObject::connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this, [this] { shutdown(); });
    buildUi();
    if (!demoMode_) {
      connectDevices();
    }

    // The capture workers overwrite a single latest-frame slot; the UI never queues all 240 Pro frames for display.
    timer_.setInterval(1000 / kDisplayFps);
    QObject::connect(&timer_, &QTimer::timeout, this, [this] { refresh(); });
    timer_.start();
  }

  ~MainWindow() override {
    shutdown();
  }

protected:
  bool eventFilter(QObject *watched, QEvent *event) override {
    if (watched == &recordButton_) {
      if (event->type() == QEvent::Enter) {
        recordButtonHover_ = true;
        updateRecordButtonText();
      } else if (event->type() == QEvent::Leave) {
        recordButtonHover_ = false;
        updateRecordButtonText();
      }
    }
    return QMainWindow::eventFilter(watched, event);
  }

  void resizeEvent(QResizeEvent *event) override {
    QMainWindow::resizeEvent(event);
    applyResponsiveLayout();
  }

  void closeEvent(QCloseEvent *event) override {
    shutdown();
    event->accept();
  }

private:
  void shutdown() {
    if (shutdownStarted_) {
      return;
    }
    shutdownStarted_ = true;

    // Stop every producer before member destruction: no more UI polling or calibration callbacks, then close files,
    // join DNN workers, and finally stop UVC streams and wait for their frame callbacks to return.
    previewActive_ = false;
    timer_.stop();
    calibrationWindow_.setExitCallback(nullptr);
    calibrationWindow_.setManualConfirmCallback(nullptr);
    clearStabilityFrameObserver();
    stopCalibration(true);
    stopRecording();
    stopPupilDetector();
    stopCaptureChannelsOrdered();
  }

  enum class DominantEye {
    None,
    Left,
    Right
  };

  void buildUi() {
    auto *rootWidget = new QWidget(this);
    rootWidget_ = rootWidget;

    scenePanel_.setParent(rootWidget);
    leftEyePanel_.setParent(rootWidget);
    rightEyePanel_.setParent(rootWidget);
    subjectLabel_.setParent(rootWidget);
    saveDirLabel_.setParent(rootWidget);
    subjectEdit_.setParent(rootWidget);
    saveDirButton_.setParent(rootWidget);
    hardwareKitLabel_.setParent(rootWidget);
    hardwareKitCombo_.setParent(rootWidget);
    reconnectButton_.setParent(rootWidget);
    calibrateButton_.setParent(rootWidget);
    recordButton_.setParent(rootWidget);
    sceneModeCombo_.setParent(rootWidget);
    leftEyeDeviceCombo_.setParent(rootWidget);
    rightEyeDeviceCombo_.setParent(rootWidget);
    dominantEyeCombo_.setParent(rootWidget);
    swapDevicesButton_.setParent(rootWidget);

    subjectLabel_.setText("Subject ID:");
    saveDirLabel_.setText("Save Dir:");
    hardwareKitLabel_.setText("Kit:");
    subjectLabel_.setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    saveDirLabel_.setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    hardwareKitLabel_.setAlignment(Qt::AlignLeft | Qt::AlignVCenter);

    hardwareKitCombo_.addItem("Auto", "auto");
    QObject::connect(&hardwareKitCombo_, &QComboBox::currentIndexChanged, this,
                     [this] { handleHardwareKitChanged(); });

    reconnectButton_.setText("Refresh");
    reconnectButton_.setEnabled(true);
    QObject::connect(&reconnectButton_, &QPushButton::clicked, this, [this] { reconnectDevices(); });

    swapDevicesButton_.setText("Switch");
    QObject::connect(&swapDevicesButton_, &QPushButton::clicked, this, [this] { swapEyeDevices(); });

    calibrateButton_.setText("Calibrate");
    calibrateButton_.setEnabled(true);
    QObject::connect(&calibrateButton_, &QPushButton::clicked, this, [this] { openCalibrationSetupDialog(); });

    recordButton_.setText("Record");
    recordButton_.installEventFilter(this);
    QObject::connect(&recordButton_, &QPushButton::clicked, this, [this] { toggleRecording(); });

    sceneModeCombo_.addItem("1920x1080 @ 30", "scene_1080p");
    sceneModeCombo_.addItem(kDisabledStatusText, "disabled");
    sceneModeCombo_.hide();
    QObject::connect(&sceneModeCombo_, &QComboBox::currentIndexChanged, this, [this] { applySelectedCameras(); });

    subjectEdit_.setPlaceholderText("optional");
    saveDirPath_ = QDir::toNativeSeparators(defaultSaveDirectory());
    saveDirButton_.setObjectName("saveDirButton");
    QObject::connect(&saveDirButton_, &QPushButton::clicked, this, [this] { browseDir(); });

    QObject::connect(&leftEyeDeviceCombo_, &QComboBox::currentIndexChanged, this,
                     [this] { applySelectedCameras(); });
    leftEyeDeviceCombo_.hide();
    QObject::connect(&rightEyeDeviceCombo_, &QComboBox::currentIndexChanged, this,
                     [this] { applySelectedCameras(); });
    rightEyeDeviceCombo_.hide();
    dominantEyeCombo_.addItem("Left Eye", "left_eye");
    dominantEyeCombo_.addItem("Right Eye", "right_eye");
    dominantEyeCombo_.hide();
    QObject::connect(&dominantEyeCombo_, &QComboBox::currentIndexChanged, this,
                     [this] { applySelectedDominantEye(); });

    populateEyeDeviceCombos();
    applySelectedCameras();
    setCentralWidget(rootWidget);
    statusBar()->showMessage(demoMode_ ? "Demo mode" : "Previewing...");
    setMinimumSize(kMainWindowMinWidth, kMainWindowMinHeight);
    applyResponsiveLayout();
  }

  double responsiveScale() const {
    if (rootWidget_ == nullptr) {
      return 1.0;
    }
    double widthScale = std::max(1, rootWidget_->width()) / kUiDesignWidth;
    double heightScale = std::max(1, rootWidget_->height()) / kUiDesignContentHeight;
    return std::max(kMinUiScale, std::min(widthScale, heightScale));
  }

  void applyResponsiveStyle(double scale) {
    if (std::abs(scale - appliedStyleScale_) < 0.01) {
      return;
    }
    qApp->setStyleSheet(responsiveApplicationStyleSheet(scale));
    appliedStyleScale_ = scale;
  }

  void applyResponsiveLayout() {
    if (rootWidget_ == nullptr) {
      return;
    }
    double scale = responsiveScale();
    applyResponsiveStyle(scale);
    auto s = [scale](int value) { return std::max(1, static_cast<int>(std::round(value * scale))); };

    scenePanel_.setUiScale(scale);
    leftEyePanel_.setUiScale(scale);
    rightEyePanel_.setUiScale(scale);

    scenePanel_.setGeometry(s(60), s(60), s(1280), s(720));
    leftEyePanel_.setGeometry(s(1380), s(60), s(480), s(360));
    rightEyePanel_.setGeometry(s(1380), s(420), s(480), s(360));

    subjectLabel_.setGeometry(s(60), s(800), s(150), s(64));
    subjectEdit_.setGeometry(s(240), s(800), s(480), s(64));
    saveDirLabel_.setGeometry(s(60), s(884), s(150), s(64));
    saveDirButton_.setGeometry(s(240), s(884), s(480), s(64));
    hardwareKitLabel_.setGeometry(s(760), s(800), s(110), s(64));
    hardwareKitCombo_.setGeometry(s(880), s(800), s(460), s(64));
    reconnectButton_.setGeometry(s(1380), s(800), s(230), s(64));
    swapDevicesButton_.setGeometry(s(1630), s(800), s(230), s(64));
    calibrateButton_.setGeometry(s(1380), s(884), s(230), s(64));
    recordButton_.setGeometry(s(1630), s(884), s(230), s(64));
    updateSaveDirButtonText();
  }

  void updateSaveDirButtonText() {
    QFontMetrics metrics(saveDirButton_.font());
    int horizontalInset = std::max(8, static_cast<int>(std::round(24 * responsiveScale())));
    saveDirButton_.setText(
        metrics.elidedText(saveDirPath_, Qt::ElideMiddle, std::max(20, saveDirButton_.width() - horizontalInset)));
  }

  void updateRecordButtonText() {
    if (recording_) {
      recordButton_.setText(recordButtonHover_ ? "Stop" : formatDuration(nowSeconds() - recordStart_));
    } else {
      recordButton_.setText("Record");
    }
  }

  QString previewStatusMessage() const {
    auto eyeStatus = [](const UvcCameraWorker &worker, const char *shortName) {
      if (!worker.enabled()) {
        return QString("%1:disabled").arg(shortName);
      }
      QString transform = worker.spec().fisheye.enabled ? "undistort" : "raw";
      if (worker.spec().rotate180) {
        transform += "+rotate180";
      }
      return QString("%1:%2").arg(shortName, transform);
    };
    QString inferenceStatus;
    if (!kLivePupilDetectionEnabled) {
      inferenceStatus = "pupil:off";
    } else if (!pupilDetectorError_.isEmpty()) {
      inferenceStatus = "GPU pupil:error";
    } else if (pupilDetectorRunning_) {
      const bool allActiveDetectorsUseGpu =
          (!leftPupilDetectorRunning_ || leftPupilDetector_.usingGpu()) &&
          (!rightPupilDetectorRunning_ || rightPupilDetector_.usingGpu());
      inferenceStatus = allActiveDetectorsUseGpu ? "GPU pupil:on" : "CPU pupil:fallback";
    } else {
      inferenceStatus = "GPU pupil:starting";
    }
    const auto *active = scene_.enabled() ? &scene_ : leftEye_.enabled() ? &leftEye_ : rightEye_.enabled() ? &rightEye_ : nullptr;
    QString kitInfo;
    if (active != nullptr) {
      kitInfo = QString(" [%1 | %2]")
                    .arg(QString::fromUtf8(etcap::hardwareKitDisplayName(active->spec().kit)),
                         QString::fromUtf8(etcap::captureBackendName(active->activeBackend())));
    }
    return QString("Previewing latest frames at %1 FPS%2... Eye %3 %4 | %5")
        .arg(kDisplayFps)
        .arg(kitInfo, eyeStatus(leftEye_, "L"), eyeStatus(rightEye_, "R"), inferenceStatus);
  }

  bool ensurePupilDetectorRunning(bool showError) {
    if (!kLivePupilDetectionEnabled) {
      pupilDetectorError_.clear();
      return false;
    }
    bool leftNeeded = leftEye_.enabled();
    bool rightNeeded = rightEye_.enabled();
    if (!leftNeeded && !rightNeeded) {
      pupilDetectorError_ = "No active eye camera selected.";
      if (showError) {
        QMessageBox::critical(this, "Pupil detector", "Pupil detection needs at least one active eye camera.");
      } else {
        statusBar()->showMessage("Pupil detector unavailable: " + pupilDetectorError_);
      }
      return false;
    }

    if (pupilDetectorRunning_ && leftPupilDetectorRunning_ == leftNeeded &&
        rightPupilDetectorRunning_ == rightNeeded) {
      return true;
    }
    if (pupilDetectorRunning_) {
      stopPupilDetector();
    }

    std::string modelError;
    const CameraSpec &leftSpec = leftEye_.spec();
    const CameraSpec &rightSpec = rightEye_.spec();
    if (leftNeeded &&
        !leftPupilDetector_.start(findPupilDetectorModel(leftSpec),
                                  [this](const Snapshot &snapshot) {
                                    return leftEye_.preprocessedPreviewImage(snapshot);
                                  },
                                  &modelError)) {
      pupilDetectorError_ = QString::fromStdString(
          modelError.empty() ? "Could not load " + leftSpec.pupilDetectorOnnxFileName + "." : modelError);
      if (showError) {
        QMessageBox::critical(this, "Pupil detector", "Could not load pupil detection model:\n" + pupilDetectorError_);
      } else {
        statusBar()->showMessage("Pupil detector unavailable: " + pupilDetectorError_);
      }
      stopPupilDetector();
      return false;
    }
    leftPupilDetectorRunning_ = leftNeeded;

    if (rightNeeded &&
        !rightPupilDetector_.start(findPupilDetectorModel(rightSpec),
                                   [this](const Snapshot &snapshot) {
                                     return rightEye_.preprocessedPreviewImage(snapshot);
                                   },
                                   &modelError)) {
      pupilDetectorError_ = QString::fromStdString(
          modelError.empty() ? "Could not load " + rightSpec.pupilDetectorOnnxFileName + "." : modelError);
      if (showError) {
        QMessageBox::critical(this, "Pupil detector", "Could not load pupil detection model:\n" + pupilDetectorError_);
      } else {
        statusBar()->showMessage("Pupil detector unavailable: " + pupilDetectorError_);
      }
      stopPupilDetector();
      return false;
    }
    rightPupilDetectorRunning_ = rightNeeded;

    pupilDetectorRunning_ = leftPupilDetectorRunning_ || rightPupilDetectorRunning_;
    pupilDetectorError_.clear();
    return pupilDetectorRunning_;
  }

  void stopPupilDetector() {
    leftPupilDetector_.stop();
    rightPupilDetector_.stop();
    eyeStability_.stop();
    pupilDetectorRunning_ = false;
    leftPupilDetectorRunning_ = false;
    rightPupilDetectorRunning_ = false;
  }

  void submitPupilFrameFromRefresh(const Snapshot &leftEyeSnap, const Snapshot &rightEyeSnap) {
    if (!pupilDetectorRunning_) {
      return;
    }
    if (leftPupilDetectorRunning_ && leftEyeSnap.hasFrame) {
      leftPupilDetector_.submit(leftEyeSnap, stabilityHistoryBefore(DominantEye::Left, leftEyeSnap));
    }
    if (rightPupilDetectorRunning_ && rightEyeSnap.hasFrame) {
      rightPupilDetector_.submit(rightEyeSnap, stabilityHistoryBefore(DominantEye::Right, rightEyeSnap));
    }
  }

  void updateEyePanelPreview(CameraPanel &panel, const UvcCameraWorker &worker, const Snapshot &snapshot,
                             DominantEye eye, const EyeStabilityDetector::Result &result) {
    QImage preview = worker.preprocessedPreviewImage(snapshot);
    bool detectorMatchesEye = (eye == DominantEye::Left && leftPupilDetectorRunning_) ||
                              (eye == DominantEye::Right && rightPupilDetectorRunning_);
    const bool detectorUsesGpu = eye == DominantEye::Left ? leftPupilDetector_.usingGpu()
                                                          : rightPupilDetector_.usingGpu();
    const QString backendLabel = detectorUsesGpu ? "GPU" : "CPU";
    if (detectorMatchesEye && result.pupilDetected && result.frame.hasFrame && result.roiWidth > 0 &&
        result.roiHeight > 0) {
      QRect roi(result.roiX, result.roiY, result.roiWidth, result.roiHeight);
      QString status = QString("%1 pupil %2%3")
                           .arg(backendLabel)
                           .arg(result.confidence, 0, 'f', 2)
                           .arg(result.stable ? " | stable" : "");
      panel.setToolTip(QString{});
      if (!preview.isNull()) {
        panel.setOrientedImageAndOverlay(snapshot, preview, roi, result.ellipse, status);
      } else {
        panel.setSnapshotAndOverlay(snapshot, roi, result.ellipse, status);
      }
      return;
    }
    const bool runtimeError = detectorMatchesEye && !result.error.empty() && result.error != "Pupil not detected.";
    const QString status = detectorMatchesEye
                               ? QString("%1 pupil: %2").arg(backendLabel, runtimeError ? "error" : "searching")
                               : QString{};
    const QColor statusColor = runtimeError ? QColor("#ff6b6b")
                                            : (detectorMatchesEye ? QColor("#ffcc44") : QColor("#37ff73"));
    panel.setToolTip(runtimeError ? QString::fromStdString(result.error) : QString{});
    if (!preview.isNull()) {
      panel.setOrientedImageAndOverlay(snapshot, preview, QRect(), PupilEllipse{}, status, statusColor);
    } else {
      panel.setSnapshotAndOverlay(snapshot, QRect(), PupilEllipse{}, status, statusColor);
    }
  }

  void updateEyePreviews(const Snapshot &leftEyeSnap, const Snapshot &rightEyeSnap) {
    EyeStabilityDetector::Result leftResult =
        leftPupilDetectorRunning_ ? leftPupilDetector_.result() : EyeStabilityDetector::Result{};
    EyeStabilityDetector::Result rightResult =
        rightPupilDetectorRunning_ ? rightPupilDetector_.result() : EyeStabilityDetector::Result{};
    updateEyePanelPreview(leftEyePanel_, leftEye_, leftEyeSnap, DominantEye::Left, leftResult);
    updateEyePanelPreview(rightEyePanel_, rightEye_, rightEyeSnap, DominantEye::Right, rightResult);
  }

  void refresh() {
    Snapshot sceneSnap = scene_.snapshot();
    Snapshot leftEyeSnap = leftEye_.snapshot();
    Snapshot rightEyeSnap = rightEye_.snapshot();
    if (demoMode_) {
      sceneSnap.error = "DEMO MODE";
      leftEyeSnap.error = "DEMO MODE";
      rightEyeSnap.error = "DEMO MODE";
    }

    if (!demoMode_ && kLivePupilDetectionEnabled && !pupilDetectorRunning_ && pupilDetectorError_.isEmpty() &&
        (leftEye_.enabled() || rightEye_.enabled())) {
      ensurePupilDetectorRunning(false);
    }
    submitPupilFrameFromRefresh(leftEyeSnap, rightEyeSnap);
    refreshCalibration(sceneSnap, leftEyeSnap, rightEyeSnap);
    std::vector<CameraPanel::MappedOverlayPoint> calibrationPreviewPoints;
    if (!calibrationActive_ && currentCalibrationPreviewPoints(&calibrationPreviewPoints)) {
      scenePanel_.setSnapshotAndMappedPoints(sceneSnap, calibrationPreviewPoints);
    } else {
      scenePanel_.setSnapshot(sceneSnap);
    }
    updateEyePreviews(leftEyeSnap, rightEyeSnap);
    updateRecordButtonText();

    if (calibrationActive_) {
      statusBar()->showMessage(calibrationStatus_);
    } else if (recording_) {
      double elapsed = nowSeconds() - recordStart_;
      statusBar()->showMessage(QString("Recording... %1s").arg(elapsed, 0, 'f', 1));
    } else {
      std::string error;
      if (scene_.enabled() && !sceneSnap.error.empty()) {
        error = sceneSnap.error;
      } else if (leftEye_.enabled() && !leftEyeSnap.error.empty()) {
        error = leftEyeSnap.error;
      } else if (rightEye_.enabled() && !rightEyeSnap.error.empty()) {
        error = rightEyeSnap.error;
      }
      if (!error.empty()) {
        statusBar()->showMessage(QString::fromStdString(error));
      } else {
        statusBar()->showMessage(previewStatusMessage());
      }
    }
  }

  void browseDir() {
    QString startDir = saveDirPath_.isEmpty() ? defaultSaveDirectory() : saveDirPath_;
    QString dir = QFileDialog::getExistingDirectory(this, "Select Save Directory", startDir);
    if (!dir.isEmpty()) {
      saveDirPath_ = QDir::toNativeSeparators(dir);
      updateSaveDirButtonText();
    }
  }

  CameraSpec selectedSceneSpec() const {
    QString key = sceneModeCombo_.currentData().toString();
    if (key == "disabled" || sceneDevice_.model != etcap::CameraModel::Scene) {
      return disabledCameraSpec("Scene");
    }
    CameraSpec spec = scene1080pSpec();
    spec.product = sceneDevice_.product;
    spec.serial = sceneDevice_.serial;
    spec.vid = sceneDevice_.vid;
    spec.pid = sceneDevice_.pid;
    spec.bus = sceneDevice_.bus;
    spec.address = sceneDevice_.address;
    spec.subdevice = sceneDevice_.subdevice;
    spec.kit = sceneDevice_.kit;
    spec.backend = sceneDevice_.backend;
    spec.dshowAltName = sceneDevice_.dshowAltName;
    spec.pnpInstanceId = sceneDevice_.pnpInstanceId;
    return spec;
  }

  static QString makeDeviceKey(etcap::CaptureBackend backend, int vid, int pid, const std::string &serial, int bus,
                               int address, int subdevice, const std::string &pnpInstanceId,
                               const std::string &dshowAltName) {
    return QString("%1|%2|%3|%4|%5|%6|%7|%8|%9")
        .arg(static_cast<int>(backend))
        .arg(vid)
        .arg(pid)
        .arg(QString::fromStdString(serial))
        .arg(bus)
        .arg(address)
        .arg(subdevice)
        .arg(QString::fromStdString(pnpInstanceId))
        .arg(QString::fromStdString(dshowAltName));
  }

  static QString eyeDeviceKey(const UvcDeviceInfo &device) {
    return makeDeviceKey(device.backend, device.vid, device.pid, device.serial, device.bus, device.address,
                         device.subdevice, device.pnpInstanceId, device.dshowAltName);
  }

  static bool isSupportedEyeDevice(const UvcDeviceInfo &device) {
    return device.model == etcap::CameraModel::LiteEye30 || device.model == etcap::CameraModel::ProEye240;
  }

  static bool isUsableDetectedDevice(const UvcDeviceInfo &device) {
    if (device.model == etcap::CameraModel::Unknown) {
      return false;
    }
    if (device.backend != etcap::CaptureBackend::LibUvc) {
      return !device.dshowAltName.empty();
    }
    return device.capabilities.opened && device.subdevice >= 0;
  }

  static QString eyeDeviceLabel(const UvcDeviceInfo &device) {
    QString product = device.product.empty() ? "(no product string)" : QString::fromStdString(device.product);
    QString mode = QString::fromUtf8(etcap::cameraModelDisplayName(device.model));
    QString serial = device.serial.empty() ? "no serial" : QString::fromStdString(device.serial);
    QString location = device.backend != etcap::CaptureBackend::LibUvc
                           ? QString("DSHOW %1").arg(QString::fromStdString(device.pnpInstanceId))
                           : QString("USB %1:%2 subdevice %3").arg(device.bus).arg(device.address).arg(device.subdevice);
    return QString("%1  %2  %3  %4").arg(product, serial, location, mode);
  }

  static CameraSpec specForEyeDevice(const UvcDeviceInfo &device, const std::string &label) {
    if (!isSupportedEyeDevice(device) || device.vid == 0 || device.pid == 0) {
      return disabledCameraSpec(label);
    }
    CameraSpec spec = device.model == etcap::CameraModel::ProEye240 ? proEyeCameraSpec(label)
                                                                    : liteEyeCameraSpec(label);
    spec.rotate180 = label != "Right Eye";
    spec.product = device.product;
    spec.serial = device.serial;
    spec.vid = device.vid;
    spec.pid = device.pid;
    spec.bus = device.bus;
    spec.address = device.address;
    spec.subdevice = device.subdevice;
    spec.kit = device.kit;
    spec.backend = device.backend;
    spec.dshowAltName = device.dshowAltName;
    spec.pnpInstanceId = device.pnpInstanceId;
    spec.fisheye = eyeFisheyeCalibrationForLabel(device.model, label);
    if (spec.fisheye.enabled &&
        (spec.fisheye.imageWidth != spec.width || spec.fisheye.imageHeight != spec.height)) {
      spec.fisheye = {};
    }
    return spec;
  }

  static etcap::HardwareKit hardwareKitFromComboKey(const QString &key) {
    if (key == "one-to-three-pro") {
      return etcap::HardwareKit::OneToThreePro;
    }
    if (key == "three-usb-lite") {
      return etcap::HardwareKit::ThreeUsbLite;
    }
    if (key == "generic") {
      return etcap::HardwareKit::Generic;
    }
    return etcap::HardwareKit::Unknown;
  }

  etcap::HardwareKit resolveAutoHardwareKit() const {
    auto scoreKit = [this](etcap::HardwareKit candidate) {
      int scenes = 0;
      int eyes = 0;
      for (const auto &device : allDetectedDevices_) {
        if (!isUsableDetectedDevice(device) || device.kit != candidate) {
          continue;
        }
        if (device.model == etcap::CameraModel::Scene) {
          ++scenes;
        } else if (isSupportedEyeDevice(device)) {
          ++eyes;
        }
      }
      if (scenes == 0 && eyes == 0) {
        return -1;
      }
      int score = (scenes > 0 ? 100 : 0) + std::min(eyes, 2) * 40 + eyes;
      if (candidate == etcap::HardwareKit::OneToThreePro) {
        score += 2;
      } else if (candidate == etcap::HardwareKit::ThreeUsbLite) {
        score += 1;
      }
      return score;
    };

    etcap::HardwareKit bestKit = etcap::HardwareKit::Unknown;
    int bestScore = -1;
    for (etcap::HardwareKit kit :
         {etcap::HardwareKit::OneToThreePro, etcap::HardwareKit::ThreeUsbLite, etcap::HardwareKit::Generic}) {
      const int score = scoreKit(kit);
      if (score > bestScore) {
        bestScore = score;
        bestKit = kit;
      }
    }
    return bestKit;
  }

  void handleHardwareKitChanged() {
    if (updatingModeControls_) {
      return;
    }
    if (recording_ || calibrationActive_) {
      QMessageBox::information(this, "Camera", "Stop recording or calibration before changing hardware kit.");
      syncControlsToSpecs();
      return;
    }
    populateEyeDeviceCombos(false);
    applySelectedCameras();
    if (previewActive_ && !demoMode_ && kLivePupilDetectionEnabled && (leftEye_.enabled() || rightEye_.enabled())) {
      if (ensurePupilDetectorRunning(false)) {
        resetPupilStability();
      }
    }
  }

  void populateEyeDeviceCombos(bool reenumerate = true) {
    bool hadPreviousSelections = leftEyeDeviceCombo_.count() > 0 || rightEyeDeviceCombo_.count() > 0;
    QString previousLeftKey = leftEyeDeviceCombo_.currentData().toString();
    QString previousRightKey = rightEyeDeviceCombo_.currentData().toString();
    QString requestedKitKey = hardwareKitCombo_.currentData().toString();
    if (requestedKitKey.isEmpty()) {
      requestedKitKey = "auto";
    }

    if (reenumerate) {
      allDetectedDevices_ = enumerateUvcDevices();
    }

    bool hasProKit = false;
    bool hasLiteKit = false;
    bool hasGenericKit = false;
    for (const auto &device : allDetectedDevices_) {
      if (!isUsableDetectedDevice(device)) {
        continue;
      }
      if (device.kit == etcap::HardwareKit::OneToThreePro) {
        hasProKit = true;
      } else if (device.kit == etcap::HardwareKit::ThreeUsbLite) {
        hasLiteKit = true;
      } else if (device.kit == etcap::HardwareKit::Generic) {
        hasGenericKit = true;
      }
    }

    updatingModeControls_ = true;
    {
      QSignalBlocker kitBlocker(&hardwareKitCombo_);
      hardwareKitCombo_.clear();
      hardwareKitCombo_.addItem("Auto", "auto");
      if (hasProKit) {
        hardwareKitCombo_.addItem(
            QString::fromUtf8(etcap::hardwareKitDisplayName(etcap::HardwareKit::OneToThreePro)),
            QString::fromUtf8(etcap::hardwareKitName(etcap::HardwareKit::OneToThreePro)));
      }
      if (hasLiteKit) {
        hardwareKitCombo_.addItem(
            QString::fromUtf8(etcap::hardwareKitDisplayName(etcap::HardwareKit::ThreeUsbLite)),
            QString::fromUtf8(etcap::hardwareKitName(etcap::HardwareKit::ThreeUsbLite)));
      }
      if (hasGenericKit) {
        hardwareKitCombo_.addItem(QString::fromUtf8(etcap::hardwareKitDisplayName(etcap::HardwareKit::Generic)),
                                  QString::fromUtf8(etcap::hardwareKitName(etcap::HardwareKit::Generic)));
      }
      int kitIndex = hardwareKitCombo_.findData(requestedKitKey);
      hardwareKitCombo_.setCurrentIndex(kitIndex >= 0 ? kitIndex : 0);
      selectedKitKey_ = hardwareKitCombo_.currentData().toString();
    }

    activeKit_ = selectedKitKey_ == "auto" ? resolveAutoHardwareKit() : hardwareKitFromComboKey(selectedKitKey_);

    sceneDevice_ = {};
    eyeDevices_.clear();
    if (activeKit_ != etcap::HardwareKit::Unknown) {
      for (const auto &device : allDetectedDevices_) {
        if (!isUsableDetectedDevice(device) || device.kit != activeKit_) {
          continue;
        }
        if (device.model == etcap::CameraModel::Scene && sceneDevice_.model == etcap::CameraModel::Unknown) {
          sceneDevice_ = device;
        } else if (isSupportedEyeDevice(device)) {
          eyeDevices_.push_back(device);
        }
      }
      // Allow Generic external USB scene fallback only when no kit scene exists and eyes are present (never cross-pair
      // OneToThreePro with ThreeUsbLite).
      if (sceneDevice_.model == etcap::CameraModel::Unknown && !eyeDevices_.empty() &&
          activeKit_ == etcap::HardwareKit::ThreeUsbLite) {
        for (const auto &device : allDetectedDevices_) {
          if (isUsableDetectedDevice(device) && device.kit == etcap::HardwareKit::Generic &&
              device.model == etcap::CameraModel::Scene) {
            sceneDevice_ = device;
            break;
          }
        }
      }
    }

    std::sort(eyeDevices_.begin(), eyeDevices_.end(), [](const UvcDeviceInfo &a, const UvcDeviceInfo &b) {
      auto proEyeRank = [](const UvcDeviceInfo &d) {
        if (d.vid == etcap::kProEyeCameraVid && d.pid == etcap::kProIr1CameraPid) {
          return 0; // Prefer 0BDE:C0A1 as Left Eye by default
        }
        if (d.vid == etcap::kProEyeCameraVid && d.pid == etcap::kProIr2CameraPid) {
          return 1; // Prefer 0BDE:C0A2 as Right Eye by default
        }
        return 2;
      };
      const int rankA = proEyeRank(a);
      const int rankB = proEyeRank(b);
      if (rankA != rankB) {
        return rankA < rankB;
      }
      if (a.bus != b.bus) {
        return a.bus < b.bus;
      }
      if (a.address != b.address) {
        return a.address < b.address;
      }
      if (a.pnpInstanceId != b.pnpInstanceId) {
        return a.pnpInstanceId < b.pnpInstanceId;
      }
      return a.dshowAltName < b.dshowAltName;
    });

    QSignalBlocker leftBlocker(&leftEyeDeviceCombo_);
    QSignalBlocker rightBlocker(&rightEyeDeviceCombo_);
    leftEyeDeviceCombo_.clear();
    rightEyeDeviceCombo_.clear();
    leftEyeDeviceCombo_.addItem(kDisabledStatusText, QVariant());
    rightEyeDeviceCombo_.addItem(kDisabledStatusText, QVariant());
    for (const auto &device : eyeDevices_) {
      QVariant itemData(eyeDeviceKey(device));
      QString label = eyeDeviceLabel(device);
      leftEyeDeviceCombo_.addItem(label, itemData);
      rightEyeDeviceCombo_.addItem(label, itemData);
    }

    int leftIndex = 0;
    int rightIndex = 0;
    if (hadPreviousSelections && !previousLeftKey.isEmpty()) {
      leftIndex = leftEyeDeviceCombo_.findData(previousLeftKey);
      if (leftIndex < 0) {
        leftIndex = 0;
      }
    }
    if (hadPreviousSelections && !previousRightKey.isEmpty()) {
      rightIndex = rightEyeDeviceCombo_.findData(previousRightKey);
      if (rightIndex < 0) {
        rightIndex = 0;
      }
    }

    QString leftKey = leftIndex > 0 ? leftEyeDeviceCombo_.itemData(leftIndex).toString() : QString();
    QString rightKey = rightIndex > 0 ? rightEyeDeviceCombo_.itemData(rightIndex).toString() : QString();
    if (!leftKey.isEmpty() && leftKey == rightKey) {
      rightIndex = 0;
      rightKey.clear();
    }

    bool restoredAnyEye = leftIndex > 0 || rightIndex > 0;
    if (!restoredAnyEye && !eyeDevices_.empty()) {
      leftIndex = 1;
      leftKey = leftEyeDeviceCombo_.itemData(leftIndex).toString();
    }

    auto firstEyeIndexExcept = [](const QComboBox &combo, const QString &excludedKey) {
      for (int i = 1; i < combo.count(); ++i) {
        QString key = combo.itemData(i).toString();
        if (!key.isEmpty() && key != excludedKey) {
          return i;
        }
      }
      return 0;
    };

    if (eyeDevices_.size() >= 2) {
      if (leftIndex > 0 && rightIndex <= 0) {
        rightIndex = firstEyeIndexExcept(rightEyeDeviceCombo_, leftKey);
      } else if (rightIndex > 0 && leftIndex <= 0) {
        leftIndex = firstEyeIndexExcept(leftEyeDeviceCombo_, rightKey);
      }
    }

    leftEyeDeviceCombo_.setCurrentIndex(leftIndex);
    rightEyeDeviceCombo_.setCurrentIndex(rightIndex);
    updatingModeControls_ = false;

    updateEyeDeviceComboAvailability();
    updateActionButtons();
  }

  static bool sameMode(const CameraSpec &a, const CameraSpec &b) {
    return a.width == b.width && a.height == b.height && a.descriptorFps == b.descriptorFps &&
           a.actualFps == b.actualFps && a.overrideInterval == b.overrideInterval && a.serial == b.serial &&
           a.vid == b.vid && a.pid == b.pid && a.rotate180 == b.rotate180 && a.bus == b.bus &&
           a.address == b.address && a.subdevice == b.subdevice && a.fisheye.enabled == b.fisheye.enabled &&
           a.fisheye.profile == b.fisheye.profile &&
           a.pupilDetectorOnnxFileName == b.pupilDetectorOnnxFileName && a.model == b.model &&
           a.kit == b.kit && a.backend == b.backend && a.dshowAltName == b.dshowAltName &&
           a.pnpInstanceId == b.pnpInstanceId;
  }

  UvcDeviceInfo selectedEyeDevice(const QComboBox &combo) const {
    QString key = combo.currentData().toString();
    for (const auto &device : eyeDevices_) {
      if (eyeDeviceKey(device) == key) {
        return device;
      }
    }
    return {};
  }

  void updateEyeDeviceComboAvailability() {
    QString leftKey = leftEyeDeviceCombo_.currentData().toString();
    QString rightKey = rightEyeDeviceCombo_.currentData().toString();
    for (int i = 0; i < leftEyeDeviceCombo_.count(); ++i) {
      QString key = leftEyeDeviceCombo_.itemData(i).toString();
      bool selectable = key.isEmpty() || key != rightKey || i == leftEyeDeviceCombo_.currentIndex();
      leftEyeDeviceCombo_.setItemData(i, selectable ? QVariant() : QVariant(0), Qt::UserRole - 1);
    }
    for (int i = 0; i < rightEyeDeviceCombo_.count(); ++i) {
      QString key = rightEyeDeviceCombo_.itemData(i).toString();
      bool selectable = key.isEmpty() || key != leftKey || i == rightEyeDeviceCombo_.currentIndex();
      rightEyeDeviceCombo_.setItemData(i, selectable ? QVariant() : QVariant(0), Qt::UserRole - 1);
    }
  }

  static DominantEye dominantEyeFromKey(const QString &key) {
    if (key == "left_eye") {
      return DominantEye::Left;
    }
    if (key == "right_eye") {
      return DominantEye::Right;
    }
    return DominantEye::None;
  }

  static const char *dominantEyeMetaValue(DominantEye eye) {
    switch (eye) {
    case DominantEye::Left:
      return "left_eye";
    case DominantEye::Right:
      return "right_eye";
    case DominantEye::None:
      return "none";
    }
    return "none";
  }

  bool dominantEyeChannelEnabled(DominantEye eye) const {
    switch (eye) {
    case DominantEye::Left:
      return leftEyeDeviceCombo_.currentIndex() > 0;
    case DominantEye::Right:
      return rightEyeDeviceCombo_.currentIndex() > 0;
    case DominantEye::None:
      return false;
    }
    return false;
  }

  void updateDominantEyeAvailability() {
    bool leftEnabled = dominantEyeChannelEnabled(DominantEye::Left);
    bool rightEnabled = dominantEyeChannelEnabled(DominantEye::Right);
    DominantEye selected = leftEnabled ? DominantEye::Left : (rightEnabled ? DominantEye::Right : DominantEye::None);

    QSignalBlocker blocker(&dominantEyeCombo_);
    dominantEyeCombo_.setItemData(0, leftEnabled ? QVariant() : QVariant(0), Qt::UserRole - 1);
    dominantEyeCombo_.setItemData(1, rightEnabled ? QVariant() : QVariant(0), Qt::UserRole - 1);
    dominantEyeCombo_.setCurrentIndex(selected == DominantEye::Left ? 0 : (selected == DominantEye::Right ? 1 : -1));
    dominantEyeCombo_.setEnabled(modeControlsEnabled_ && (leftEnabled || rightEnabled));
    dominantEye_.store(selected);
  }

  void applySelectedDominantEye() {
    DominantEye selected = dominantEyeFromKey(dominantEyeCombo_.currentData().toString());
    if (!dominantEyeChannelEnabled(selected)) {
      updateDominantEyeAvailability();
      return;
    }
    dominantEye_.store(selected);
    refreshStabilityFrameObserver();
    resetPupilStability();
    updateActionButtons();
  }

  bool canCalibrate() const {
    const UvcCameraWorker *worker = stabilityEyeWorker();
    return scene_.enabled() && worker != nullptr && worker->enabled();
  }

  bool anyChannelEnabled() const {
    return scene_.enabled() || leftEye_.enabled() || rightEye_.enabled();
  }

  const UvcCameraWorker *stabilityEyeWorker() const {
    switch (dominantEye_.load()) {
    case DominantEye::Left:
      return &leftEye_;
    case DominantEye::Right:
      return &rightEye_;
    case DominantEye::None:
      return nullptr;
    }
    return nullptr;
  }

  UvcCameraWorker *stabilityEyeWorker() {
    switch (dominantEye_.load()) {
    case DominantEye::Left:
      return &leftEye_;
    case DominantEye::Right:
      return &rightEye_;
    case DominantEye::None:
      return nullptr;
    }
    return nullptr;
  }

  std::deque<Snapshot> *stabilityHistoryForEye(DominantEye eye) {
    switch (eye) {
    case DominantEye::Left:
      return &leftStabilityBackendHistory_;
    case DominantEye::Right:
      return &rightStabilityBackendHistory_;
    case DominantEye::None:
      return nullptr;
    }
    return nullptr;
  }

  const std::deque<Snapshot> *stabilityHistoryForEye(DominantEye eye) const {
    switch (eye) {
    case DominantEye::Left:
      return &leftStabilityBackendHistory_;
    case DominantEye::Right:
      return &rightStabilityBackendHistory_;
    case DominantEye::None:
      return nullptr;
    }
    return nullptr;
  }

  double *lastStabilityHistorySecondsForEye(DominantEye eye) {
    switch (eye) {
    case DominantEye::Left:
      return &lastLeftStabilityHistorySeconds_;
    case DominantEye::Right:
      return &lastRightStabilityHistorySeconds_;
    case DominantEye::None:
      return nullptr;
    }
    return nullptr;
  }

  void appendStabilityBackendFrame(DominantEye eye, const Snapshot &snapshot) {
    if (!snapshot.hasFrame || snapshot.jpeg.isEmpty()) {
      return;
    }
    std::lock_guard<std::mutex> lock(stabilityHistoryMutex_);
    std::deque<Snapshot> *history = stabilityHistoryForEye(eye);
    double *lastSeconds = lastStabilityHistorySecondsForEye(eye);
    if (history == nullptr || lastSeconds == nullptr) {
      return;
    }
    if (*lastSeconds > 0.0 && snapshot.steadySeconds - *lastSeconds < kPupilBackendHistoryMinIntervalSeconds) {
      return;
    }
    history->push_back(snapshot);
    *lastSeconds = snapshot.steadySeconds;
    while (history->size() > kPupilBackendHistoryMaxFrames) {
      history->pop_front();
    }
  }

  void clearStabilityBackendHistory() {
    std::lock_guard<std::mutex> lock(stabilityHistoryMutex_);
    leftStabilityBackendHistory_.clear();
    rightStabilityBackendHistory_.clear();
    lastLeftStabilityHistorySeconds_ = 0.0;
    lastRightStabilityHistorySeconds_ = 0.0;
  }

  std::vector<Snapshot> stabilityHistoryBefore(DominantEye eye, const Snapshot &currentFrame) const {
    std::vector<Snapshot> frames;
    std::lock_guard<std::mutex> lock(stabilityHistoryMutex_);
    const std::deque<Snapshot> *history = stabilityHistoryForEye(eye);
    if (history == nullptr) {
      return frames;
    }
    frames.reserve(kPupilPreviousFrameCount);
    for (auto it = history->rbegin(); it != history->rend(); ++it) {
      if (!it->hasFrame || it->jpeg.isEmpty() || it->steadySeconds >= currentFrame.steadySeconds) {
        continue;
      }
      frames.push_back(*it);
      if (static_cast<int>(frames.size()) >= kPupilPreviousFrameCount) {
        break;
      }
    }
    std::reverse(frames.begin(), frames.end());
    return frames;
  }

  void clearStabilityFrameObserver() {
    leftEye_.setFrameObserver(nullptr);
    rightEye_.setFrameObserver(nullptr);
    std::lock_guard<std::mutex> lock(stabilityHistoryMutex_);
    leftStabilityBackendHistory_.clear();
    rightStabilityBackendHistory_.clear();
    lastLeftStabilityHistorySeconds_ = 0.0;
    lastRightStabilityHistorySeconds_ = 0.0;
  }

  void refreshStabilityFrameObserver() {
    clearStabilityFrameObserver();
    if (!kLivePupilDetectionEnabled) {
      return;
    }
    if (leftEye_.enabled()) {
      leftEye_.setFrameObserver([this](const Snapshot &snapshot) {
        appendStabilityBackendFrame(DominantEye::Left, snapshot);
      });
    }
    if (rightEye_.enabled()) {
      rightEye_.setFrameObserver([this](const Snapshot &snapshot) {
        appendStabilityBackendFrame(DominantEye::Right, snapshot);
      });
    }
  }

  void resetPupilStability() {
    eyeStability_.reset();
    leftPupilDetector_.reset();
    rightPupilDetector_.reset();
    clearStabilityBackendHistory();
  }

  const Snapshot *snapshotForDominantEye(DominantEye eye, const Snapshot &leftEyeSnap,
                                         const Snapshot &rightEyeSnap) const {
    switch (eye) {
    case DominantEye::Left:
      return &leftEyeSnap;
    case DominantEye::Right:
      return &rightEyeSnap;
    case DominantEye::None:
      return nullptr;
    }
    return nullptr;
  }

  bool makeManualStabilityResult(const Snapshot &eyeSnap, EyeStabilityDetector::Result *result,
                                 QString *error) const {
    if (result == nullptr) {
      return false;
    }

    const UvcCameraWorker *worker = stabilityEyeWorker();
    if (worker == nullptr || !worker->enabled()) {
      if (error != nullptr) {
        *error = "No active eye camera is available for manual calibration sampling.";
      }
      return false;
    }

    QImage eyeImage = worker->preprocessedPreviewImage(eyeSnap);
    if (eyeImage.isNull()) {
      if (error != nullptr) {
        *error = "No eye camera frame is available for manual calibration sampling.";
      }
      return false;
    }
    EyeStabilityDetector::Result manual;
    manual.valid = true;
    manual.stable = true;
    manual.pupilDetected = false;
    manual.frame = eyeSnap;
    manual.orientedFrame = eyeImage;
    manual.stableSeconds = 0.0;
    manual.windowFrames = 1;
    *result = std::move(manual);
    return true;
  }

  void handleManualCalibrationConfirm() {
    if (!calibrationActive_ || calibrationState_ != CalibrationState::Point || !calibrationWindow_.pointVisible()) {
      return;
    }

    Snapshot sceneSnap = scene_.snapshot();
    Snapshot leftEyeSnap = leftEye_.snapshot();
    Snapshot rightEyeSnap = rightEye_.snapshot();
    DominantEye manualEye = dominantEye_.load();
    const Snapshot *manualEyeSnap = snapshotForDominantEye(manualEye, leftEyeSnap, rightEyeSnap);
    if (manualEyeSnap == nullptr) {
      calibrationStatus_ = "Manual sample failed: no active stability eye is selected.";
      QMessageBox::warning(this, "Manual calibration sample", calibrationStatus_);
      return;
    }
    EyeStabilityDetector::Result manualStability;
    QString error;
    if (!makeManualStabilityResult(*manualEyeSnap, &manualStability, &error)) {
      calibrationStatus_ = "Manual sample failed: " + error;
      QMessageBox::warning(this, "Manual calibration sample", calibrationStatus_);
      return;
    }
    EyeStabilityDetector::Result leftResult =
        leftPupilDetectorRunning_ ? leftPupilDetector_.result() : EyeStabilityDetector::Result{};
    EyeStabilityDetector::Result rightResult =
        rightPupilDetectorRunning_ ? rightPupilDetector_.result() : EyeStabilityDetector::Result{};
    if (manualEye == DominantEye::Left) {
      leftResult = manualStability;
    } else if (manualEye == DominantEye::Right) {
      rightResult = manualStability;
    }
    completeCalibrationPoint(manualEye, manualStability, leftResult, rightResult, sceneSnap, leftEyeSnap, rightEyeSnap);
  }

  void updateActionButtons() {
    bool idle = !recording_ && !calibrationActive_;
    bool leftActive = leftEyeDeviceCombo_.currentIndex() > 0;
    bool rightActive = rightEyeDeviceCombo_.currentIndex() > 0;
    hardwareKitCombo_.setEnabled(idle && modeControlsEnabled_);
    reconnectButton_.setEnabled(idle);
    swapDevicesButton_.setEnabled(idle && (leftActive || rightActive) &&
                                  leftEyeDeviceCombo_.currentIndex() != rightEyeDeviceCombo_.currentIndex());
    calibrateButton_.setEnabled(idle && canCalibrate());
    recordButton_.setEnabled(!calibrationActive_ && (recording_ || anyChannelEnabled()));
  }

  bool requiresProSceneMasterWarmup() const {
    if (!scene_.enabled()) {
      return false;
    }
    if (activeKit_ == etcap::HardwareKit::OneToThreePro || scene_.spec().kit == etcap::HardwareKit::OneToThreePro) {
      return leftEye_.enabled() || rightEye_.enabled();
    }
    return (leftEye_.enabled() && leftEye_.spec().model == etcap::CameraModel::ProEye240) ||
           (rightEye_.enabled() && rightEye_.spec().model == etcap::CameraModel::ProEye240);
  }

  void stopCaptureChannelsOrdered() {
    // Always stop IR eye streams BEFORE stopping the RGB scene stream (hardware master sync trigger on 1-to-3 Pro).
    leftEye_.stop();
    rightEye_.stop();
    scene_.stop();
  }

  void startCaptureChannelsOrdered(bool startScene, bool startEyes) {
    if (shutdownStarted_) {
      return;
    }
    if (startScene) {
      resetAndStartChannel(scene_);
    }
    if (startEyes && !shutdownStarted_) {
      if (requiresProSceneMasterWarmup()) {
        if (leftEye_.enabled()) {
          leftEye_.resetSnapshot("Waiting for master RGB scene sync...");
        }
        if (rightEye_.enabled()) {
          rightEye_.resetSnapshot("Waiting for master RGB scene sync...");
        }
        statusBar()->showMessage("Waiting for master RGB scene camera before starting Pro IR eyes...");
        QApplication::processEvents();
        if (!shutdownStarted_) {
          scene_.waitForFirstFrame(kProSceneMasterWarmupTimeoutMs);
          std::this_thread::sleep_for(std::chrono::milliseconds(kProSceneMasterSettleMs));
        }
      }
      if (!shutdownStarted_) {
        resetAndStartChannel(leftEye_);
        if (requiresProSceneMasterWarmup() && leftEye_.enabled() && rightEye_.enabled()) {
          leftEye_.waitForFirstFrame(1200);
        }
        if (!shutdownStarted_) {
          resetAndStartChannel(rightEye_);
        }
      }
    }
  }

  void applySelectedCameras() {
    if (updatingModeControls_) {
      return;
    }
    if (recording_ || calibrationActive_) {
      QMessageBox::information(this, "Camera", "Stop recording or calibration before changing cameras.");
      syncControlsToSpecs();
      return;
    }

    QString leftKey = leftEyeDeviceCombo_.currentData().toString();
    QString rightKey = rightEyeDeviceCombo_.currentData().toString();
    if (!leftKey.isEmpty() && leftKey == rightKey) {
      QMessageBox::warning(this, "Camera", "Left eye and right eye cannot use the same device.");
      syncControlsToSpecs();
      return;
    }

    CameraSpec sceneSpec = selectedSceneSpec();
    UvcDeviceInfo leftDevice = selectedEyeDevice(leftEyeDeviceCombo_);
    UvcDeviceInfo rightDevice = selectedEyeDevice(rightEyeDeviceCombo_);
    CameraSpec leftEyeSpec = specForEyeDevice(leftDevice, "Left Eye");
    CameraSpec rightEyeSpec = specForEyeDevice(rightDevice, "Right Eye");
    // Orientation is applied exactly once by the 30 fps latest-frame consumer.
    leftEyePanel_.setRotate180(false);
    rightEyePanel_.setRotate180(false);
    bool sceneChanged = !sameMode(scene_.spec(), sceneSpec);
    bool leftEyeChanged = !sameMode(leftEye_.spec(), leftEyeSpec);
    bool rightEyeChanged = !sameMode(rightEye_.spec(), rightEyeSpec);
    bool eyeSelectionChanged = leftEyeChanged || rightEyeChanged;
    if (!sceneChanged && !leftEyeChanged && !rightEyeChanged) {
      updateEyeDeviceComboAvailability();
      updateDominantEyeAvailability();
      updateActionButtons();
      return;
    }

    const bool anyEyesInvolved =
        leftEye_.enabled() || rightEye_.enabled() || cameraSpecEnabled(leftEyeSpec) || cameraSpecEnabled(rightEyeSpec);
    const bool fullOrderedRestart = eyeSelectionChanged || (sceneChanged && anyEyesInvolved);

    // Stop eyes BEFORE stopping scene so 1-to-3 Pro IR slaves never run without their RGB master trigger.
    if (fullOrderedRestart) {
      stopPupilDetector();
      stopCaptureChannelsOrdered();
    } else if (sceneChanged) {
      scene_.stop();
    }

    if (sceneChanged) {
      scene_.setSpec(sceneSpec);
    }
    if (leftEyeChanged) {
      leftEye_.setSpec(leftEyeSpec);
    }
    if (rightEyeChanged) {
      rightEye_.setSpec(rightEyeSpec);
    }

    if (previewActive_ && !demoMode_) {
      startCaptureChannelsOrdered(sceneChanged || fullOrderedRestart, eyeSelectionChanged || fullOrderedRestart);
    }

    updateEyeDeviceComboAvailability();
    updateDominantEyeAvailability();
    refreshStabilityFrameObserver();
    pupilDetectorError_.clear();
    updateActionButtons();
    statusBar()->showMessage("Camera selection updated.");
  }

  void syncControlsToSpecs() {
    updatingModeControls_ = true;
    {
      QSignalBlocker kitBlocker(&hardwareKitCombo_);
      QSignalBlocker sceneBlocker(&sceneModeCombo_);
      QSignalBlocker leftBlocker(&leftEyeDeviceCombo_);
      QSignalBlocker rightBlocker(&rightEyeDeviceCombo_);
      if (!selectedKitKey_.isEmpty()) {
        int kitIndex = hardwareKitCombo_.findData(selectedKitKey_);
        if (kitIndex >= 0) {
          hardwareKitCombo_.setCurrentIndex(kitIndex);
        }
      }
      if (!scene_.enabled()) {
        sceneModeCombo_.setCurrentIndex(sceneModeCombo_.findData("disabled"));
      } else {
        sceneModeCombo_.setCurrentIndex(sceneModeCombo_.findData("scene_1080p"));
      }
      setEyeComboToSpec(leftEyeDeviceCombo_, leftEye_.spec());
      setEyeComboToSpec(rightEyeDeviceCombo_, rightEye_.spec());
    }
    updatingModeControls_ = false;
    updateEyeDeviceComboAvailability();
    updateDominantEyeAvailability();
    updateActionButtons();
  }

  static void setEyeComboToSpec(QComboBox &combo, const CameraSpec &spec) {
    if (!cameraSpecEnabled(spec)) {
      combo.setCurrentIndex(0);
      return;
    }
    QString key = makeDeviceKey(spec.backend, spec.vid, spec.pid, spec.serial, spec.bus, spec.address, spec.subdevice,
                                spec.pnpInstanceId, spec.dshowAltName);
    int index = combo.findData(key);
    if (index >= 0) {
      combo.setCurrentIndex(index);
    }
  }

  void setModeControlsEnabled(bool enabled) {
    modeControlsEnabled_ = enabled;
    hardwareKitCombo_.setEnabled(enabled && !recording_ && !calibrationActive_);
    sceneModeCombo_.setEnabled(enabled);
    leftEyeDeviceCombo_.setEnabled(enabled);
    rightEyeDeviceCombo_.setEnabled(enabled);
    updateDominantEyeAvailability();
  }

  void connectDevices() {
    applySelectedCameras();
    previewActive_ = true;
    startCaptureChannelsOrdered(true, true);
    refreshStabilityFrameObserver();
    if (!demoMode_ && kLivePupilDetectionEnabled) {
      bool detectorReady = ensurePupilDetectorRunning(false);
      if (detectorReady) {
        resetPupilStability();
      }
    }
    updateActionButtons();
    if (pupilDetectorError_.isEmpty()) {
      statusBar()->showMessage("Detecting and connecting cameras...");
    }
  }

  static void resetAndStartChannel(UvcCameraWorker &worker) {
    if (worker.enabled()) {
      worker.resetSnapshot("Detecting " + worker.spec().label + " camera...");
      worker.start();
    } else {
      worker.stop();
      worker.resetSnapshot(kDisabledStatusText);
    }
  }

  void reconnectDevices() {
    if (recording_) {
      QMessageBox::information(this, "Recording", "Stop recording before reconnecting cameras.");
      return;
    }
    if (calibrationActive_) {
      QMessageBox::information(this, "Calibration", "Stop calibration before reconnecting cameras.");
      return;
    }
    demoMode_ = false;
    reconnectButton_.setEnabled(false);
    statusBar()->showMessage("Reconnecting cameras...");
    QApplication::processEvents();
    previewActive_ = false;
    clearStabilityFrameObserver();
    stopPupilDetector();
    stopCaptureChannelsOrdered();
    populateEyeDeviceCombos(true);
    applySelectedCameras();
    connectDevices();
    updateActionButtons();
  }

  void swapEyeDevices() {
    if (recording_ || calibrationActive_) {
      QMessageBox::information(this, "Camera", "Stop recording or calibration before swapping cameras.");
      return;
    }
    int leftIndex = leftEyeDeviceCombo_.currentIndex();
    int rightIndex = rightEyeDeviceCombo_.currentIndex();
    if ((leftIndex <= 0 && rightIndex <= 0) || leftIndex == rightIndex) {
      return;
    }
    updatingModeControls_ = true;
    {
      QSignalBlocker leftBlocker(&leftEyeDeviceCombo_);
      QSignalBlocker rightBlocker(&rightEyeDeviceCombo_);
      leftEyeDeviceCombo_.setCurrentIndex(rightIndex);
      rightEyeDeviceCombo_.setCurrentIndex(leftIndex);
    }
    updatingModeControls_ = false;
    applySelectedCameras();
  }

  void toggleRecording() {
    if (calibrationActive_) {
      calibrationWindow_.raise();
      calibrationWindow_.activateWindow();
      statusBar()->showMessage("Calibration is running.");
      return;
    }
    if (recording_) {
      stopRecording();
    } else {
      startRecording();
    }
  }

  void startRecording() {
    if (demoMode_) {
      QMessageBox::information(this, "Demo mode", "Recording is disabled in demo mode.");
      return;
    }
    if (!anyChannelEnabled()) {
      QMessageBox::information(this, "Recording", "Select at least one capture channel before recording.");
      return;
    }

    std::filesystem::path base;
    if (!validateBaseOutputDirectory(&base)) {
      return;
    }

    std::filesystem::path outDir = base / outputFolderName(false);
    if (!startRecordingToDirectory(outDir)) {
      QMessageBox::critical(this, "Recording error", "Could not open output files.");
      return;
    }

    recording_ = true;
    recordStart_ = nowSeconds();
    setModeControlsEnabled(false);
    updateRecordButtonText();
    updateActionButtons();
  }

  std::string outputModelPrefix() const {
    bool hasLiteEye = false;
    bool hasProEye = false;
    for (const CameraSpec *spec : {&leftEye_.spec(), &rightEye_.spec()}) {
      if (!cameraSpecEnabled(*spec)) {
        continue;
      }
      hasLiteEye = hasLiteEye || spec->model == etcap::CameraModel::LiteEye30;
      hasProEye = hasProEye || spec->model == etcap::CameraModel::ProEye240;
    }
    if (hasLiteEye && hasProEye) {
      return "lite-pro";
    }
    if (hasLiteEye) {
      return etcap::cameraModelOutputPrefix(etcap::CameraModel::LiteEye30);
    }
    if (hasProEye) {
      return etcap::cameraModelOutputPrefix(etcap::CameraModel::ProEye240);
    }
    return etcap::cameraModelOutputPrefix(scene_.spec().model);
  }

  std::string outputFolderName(bool calibration) const {
    std::string folder = outputModelPrefix() + "-" + timestampFolder();
    std::string subject = subjectEdit_.text().trimmed().toStdString();
    if (!subject.empty()) {
      folder += "-" + subject;
    }
    folder += calibration ? "-c" : "-r";
    return folder;
  }

  bool validateBaseOutputDirectory(std::filesystem::path *base) {
    *base = saveDirPath_.toStdWString();
    if (!std::filesystem::exists(*base)) {
      QMessageBox::warning(this, "Invalid path", "Directory does not exist:\n" + saveDirPath_);
      return false;
    }
    return true;
  }

  bool startRecordingToDirectory(const std::filesystem::path &outDir) {
    bool sceneOk = !scene_.enabled() || scene_.startRecording(outDir / "Scene.mjpeg");
    bool leftEyeOk = !leftEye_.enabled() || leftEye_.startRecording(outDir / "Left Eye.mjpeg");
    bool rightEyeOk = !rightEye_.enabled() || rightEye_.startRecording(outDir / "Right Eye.mjpeg");
    bool undistortMetaOk = sceneOk && leftEyeOk && rightEyeOk && writeUndistortArtifacts(outDir);
    if (!sceneOk || !leftEyeOk || !rightEyeOk || !undistortMetaOk) {
      scene_.stopRecording();
      leftEye_.stopRecording();
      rightEye_.stopRecording();
      return false;
    }
    sessionDir_ = outDir;
    return true;
  }

  void finishSession() {
    if (sessionDir_.empty()) return;
    const std::array<UvcCameraWorker *, 3> workers{&leftEye_, &rightEye_, &scene_};
    for (auto *w : workers) w->finishRecordingInput();
    std::vector<etcap::ChannelQualityStats> channels;
    std::string backend;
    for (auto *w : workers) {
      if (!w->enabled()) continue;
      w->stopRecording();
      auto stats = w->lastRecorderStats();
      stats.backend = etcap::captureBackendName(w->activeBackend());
      if (backend.empty()) backend = stats.backend;
      else if (backend != stats.backend) backend = "mixed";
      channels.push_back(std::move(stats));
    }
    if (!etcap::writeSessionQualityReportJson(sessionDir_, etcap::hardwareKitName(activeKit_), backend, channels)) {
      statusBar()->showMessage("Could not write session quality_report.json");
    }
    sessionDir_.clear();
  }

  void stopRecording() {
    finishSession();
    recording_ = false;
    setModeControlsEnabled(!calibrationActive_);
    updateRecordButtonText();
    updateActionButtons();
  }

  void stopCalibrationRecording() {
    finishSession();
  }

  bool startCalibrationRecording() {
    if (!startRecordingToDirectory(calibrationOutputDir_)) {
      QMessageBox::critical(this, "Calibration error", "Could not open calibration output files.");
      return false;
    }
    return true;
  }

  static void writeFisheyeMeta(std::ostream &out, const char *prefix, const CameraSpec &spec) {
    const FisheyeCalibration &fisheye = spec.fisheye;
    out << prefix << ".fisheye_undistort.enabled=" << (fisheye.enabled ? "true" : "false") << '\n';
    out << prefix << ".fisheye_undistort.profile=" << fisheye.profile << '\n';
    out << prefix << ".fisheye_undistort.model=" << (fisheye.enabled ? "opencv_fisheye" : "none") << '\n';
    out << prefix << ".fisheye_undistort.preview_frame_applied="
        << (fisheye.enabled ? "true" : "false") << '\n';
    std::string previewTransform = "none";
    if (eyePreviewUsesFullFrameTransform(spec)) {
      previewTransform = fisheye.enabled ? "undistort_original_focal" : "raw";
      if (spec.rotate180) {
        previewTransform += "_rotate_180";
      }
      previewTransform += "_full_frame";
    }
    out << prefix << ".preview_transform=" << previewTransform << '\n';
    out << prefix << ".preview_center_crop.enabled=false\n";
    out << prefix << ".preview_output_width=" << (eyePreviewUsesFullFrameTransform(spec) ? spec.width : 0) << '\n';
    out << prefix << ".preview_output_height=" << (eyePreviewUsesFullFrameTransform(spec) ? spec.height : 0) << '\n';
    out << prefix << ".preview_undistort_projection="
        << (fisheye.enabled ? kEyePreviewUndistortProjection : "none") << '\n';
    out << prefix << ".preview_undistort_focal_scale="
        << (fisheye.enabled ? kEyePreviewUndistortFocalScale : 0.0) << '\n';
    out << prefix << ".fisheye_undistort.recorded_mjpeg_applied=false\n";
    out << prefix << ".fisheye_undistort.recorded_mjpeg_frames="
        << (fisheye.enabled ? "raw_fisheye" : "raw_camera_mjpeg") << '\n';
    out << prefix << ".fisheye_undistort.apply_order="
        << (fisheye.enabled ? (spec.rotate180 ? "undistort_then_rotate_180" : "undistort") : "none") << '\n';
    out << prefix << ".fisheye_undistort.rotate_180_after_undistort="
        << (fisheye.enabled && spec.rotate180 ? "true" : "false") << '\n';
    if (!fisheye.enabled) {
      return;
    }
    out << prefix << ".fisheye_undistort.asset=" << etcap::distortionCalibrationFileName(spec.model) << '\n';
    out << prefix << ".fisheye_undistort.source_record=" << fisheye.sourceRecord << '\n';
    out << prefix << ".fisheye_undistort.image_width=" << fisheye.imageWidth << '\n';
    out << prefix << ".fisheye_undistort.image_height=" << fisheye.imageHeight << '\n';
    out << prefix << ".fisheye_undistort.rms_reprojection_error_px=" << fisheye.rmsReprojectionErrorPx << '\n';
    out << prefix << ".fisheye_undistort.mean_view_error_px=" << fisheye.meanViewErrorPx << '\n';
    out << prefix << ".fisheye_undistort.max_view_error_px=" << fisheye.maxViewErrorPx << '\n';
    out << prefix << ".fisheye_undistort.camera_matrix=" << flattenedMatrixCsv(fisheye.cameraMatrix) << '\n';
    out << prefix << ".fisheye_undistort.distortion_coefficients="
        << flattenedMatrixCsv(fisheye.distortionCoefficients) << '\n';
    out << prefix << ".fisheye_undistort.new_camera_matrix_balance_0="
        << flattenedMatrixCsv(fisheye.newCameraMatrix) << '\n';
  }

  bool writeUndistortArtifacts(const std::filesystem::path &outDir) const {
    std::error_code ec;
    std::filesystem::create_directories(outDir, ec);
    if (ec) {
      return false;
    }

    std::string calibrationFileName;
    for (const CameraSpec *spec : {&leftEye_.spec(), &rightEye_.spec()}) {
      if (!spec->fisheye.enabled) {
        continue;
      }
      const std::string candidate = etcap::distortionCalibrationFileName(spec->model);
      if (!candidate.empty()) {
        calibrationFileName = candidate;
        break;
      }
    }

    if (!calibrationFileName.empty()) {
      std::filesystem::path sourceAsset = findRuntimeAsset(calibrationFileName);
      if (sourceAsset.empty()) {
        return false;
      }
      std::filesystem::copy_file(sourceAsset, outDir / calibrationFileName,
                                 std::filesystem::copy_options::overwrite_existing, ec);
      if (ec) {
        return false;
      }
    }

    std::ofstream meta(outDir / "undistort_meta.txt");
    if (!meta.is_open()) {
      return false;
    }
    meta << "calibration_asset=" << (calibrationFileName.empty() ? "none" : calibrationFileName) << '\n';
    meta << "preview_eye_frames=camera_specific_latest_frame_transform\n";
    meta << "preview_eye_transform_order=optional_undistort_then_rotate_180_when_configured_then_panel_scale\n";
    meta << "preview_eye_undistort_projection="
         << (calibrationFileName.empty() ? "none" : kEyePreviewUndistortProjection) << '\n';
    meta << "preview_eye_undistort_focal_scale="
         << (calibrationFileName.empty() ? 0.0 : kEyePreviewUndistortFocalScale) << '\n';
    meta << "preview_eye_crop_source=none\n";
    meta << "preview_eye_output=640x480_full_frame\n";
    meta << "recorded_mjpeg_frames=raw_camera_mjpeg\n";
    meta << "recorded_mjpeg_undistort_applied=false\n";
    meta << "manual_calibration_eye_snapshots=left_and_right_preview_transform_output_when_active\n";
    writeFisheyeMeta(meta, "left_eye", leftEye_.spec());
    writeFisheyeMeta(meta, "right_eye", rightEye_.spec());
    return true;
  }

  static void writeCameraMeta(std::ostream &out, const char *prefix, const UvcCameraWorker &worker) {
    const auto &spec = worker.spec();
    out << prefix << ".enabled=" << (cameraSpecEnabled(spec) ? "true" : "false") << '\n';
    out << prefix << ".hardware_kit=" << etcap::hardwareKitName(spec.kit) << '\n';
    out << prefix << ".capture_backend=" << etcap::captureBackendName(worker.activeBackend()) << '\n';
    out << prefix << ".detected_model=" << etcap::cameraModelName(spec.model) << '\n';
    out << prefix << ".detection_basis="
        << (spec.backend != etcap::CaptureBackend::LibUvc ? "dshow_pnp_vid_pid" : "enumerated_uvc_mjpg_modes")
        << '\n';
    out << prefix << ".product=" << spec.product << '\n';
    out << prefix << ".serial=" << spec.serial << '\n';
    out << prefix << ".vid=" << spec.vid << '\n';
    out << prefix << ".pid=" << spec.pid << '\n';
    out << prefix << ".usb_bus=" << spec.bus << '\n';
    out << prefix << ".usb_address=" << spec.address << '\n';
    out << prefix << ".uvc_subdevice=" << spec.subdevice << '\n';
    out << prefix << ".pnp_instance_id=" << spec.pnpInstanceId << '\n';
    out << prefix << ".dshow_alt_name=" << spec.dshowAltName << '\n';
    out << prefix << ".width=" << spec.width << '\n';
    out << prefix << ".height=" << spec.height << '\n';
    out << prefix << ".descriptor_fps=" << spec.descriptorFps << '\n';
    out << prefix << ".actual_fps=" << spec.actualFps << '\n';
    out << prefix << ".override_interval=" << (spec.overrideInterval ? "true" : "false") << '\n';
    out << prefix << ".preview_poll_fps=" << kDisplayFps << '\n';
    out << prefix << ".preview_source=latest_captured_frame\n";
    out << prefix << ".rotate_180=" << (spec.rotate180 ? "true" : "false") << '\n';
    out << prefix << ".bandwidth_factor=" << spec.bandwidthFactor << '\n';
    out << prefix << ".pupil_detector=" << spec.pupilDetectorOnnxFileName << '\n';
    writeFisheyeMeta(out, prefix, spec);
  }

  enum class CalibrationMode {
    FivePointCxCyToUv,
    NinePoint,
    SixteenPoint
  };

  static const char *calibrationModeMetaValue(CalibrationMode mode) {
    switch (mode) {
    case CalibrationMode::FivePointCxCyToUv:
      return "5_point_circle_marker";
    case CalibrationMode::NinePoint:
      return "9_point_circle_marker";
    case CalibrationMode::SixteenPoint:
      return "16_point_circle_marker";
    }
    return "9_point_circle_marker";
  }

  int calibrationPointCount() const {
    switch (calibrationMode_) {
    case CalibrationMode::FivePointCxCyToUv:
      return kFiveCalibrationPointCount;
    case CalibrationMode::NinePoint:
      return kNineCalibrationPointCount;
    case CalibrationMode::SixteenPoint:
      return kSixteenCalibrationPointCount;
    }
    return kNineCalibrationPointCount;
  }

  QString calibrationModeLabel() const {
    return QString("%1-point").arg(calibrationPointCount());
  }

  QPointF gridCoordinate(int column, int row, int columns, int rows) const {
    QSize windowSize = calibrationWindow_.size();
    double w = std::max(1.0, static_cast<double>(windowSize.width()));
    double h = std::max(1.0, static_cast<double>(windowSize.height()));
    double outerRadius = calibrationMarkerOuterRadiusForSize(w, h, calibrationMarkerScale_);
    double edgeX = std::clamp(kCalibrationOuterEdgeGap + outerRadius / w, 0.0, 0.5);
    double edgeY = std::clamp(kCalibrationOuterEdgeGap + outerRadius / h, 0.0, 0.5);
    double x = columns <= 1 ? 0.5 : edgeX + (1.0 - 2.0 * edgeX) * column / static_cast<double>(columns - 1);
    double y = rows <= 1 ? 0.5 : edgeY + (1.0 - 2.0 * edgeY) * row / static_cast<double>(rows - 1);
    return QPointF(x, y);
  }

  QPointF calibrationPointNormalized(int region) const {
    if (calibrationMode_ == CalibrationMode::FivePointCxCyToUv) {
      const std::array<QPointF, kFiveCalibrationPointCount + 1> points = {
          QPointF(-1.0, -1.0),
          gridCoordinate(0, 0, 2, 2),
          gridCoordinate(1, 0, 2, 2),
          QPointF(0.5, 0.5),
          gridCoordinate(0, 1, 2, 2),
          gridCoordinate(1, 1, 2, 2)};
      if (region >= 1 && region < static_cast<int>(points.size())) {
        return points[static_cast<size_t>(region)];
      }
      return QPointF(0.5, 0.5);
    }

    int columns = calibrationMode_ == CalibrationMode::SixteenPoint ? 4 : 3;
    int rows = columns;
    int index = std::clamp(region - 1, 0, columns * rows - 1);
    return gridCoordinate(index % columns, index / columns, columns, rows);
  }

  std::vector<int> orderedCalibrationRegions() const {
    std::vector<int> regions;
    int count = calibrationPointCount();
    regions.reserve(static_cast<size_t>(count));
    for (int region = 1; region <= count; ++region) {
      regions.push_back(region);
    }
    return regions;
  }

  std::vector<int> shuffledCalibrationOrder() {
    std::vector<int> order = orderedCalibrationRegions();
    std::shuffle(order.begin(), order.end(), random_);
    return order;
  }

  std::vector<int> fivePointCalibrationOrder() const {
    std::vector<int> order;
    order.reserve(fivePointTargets().size());
    for (const FivePointTarget &target : fivePointTargets()) {
      order.push_back(target.region);
    }
    return order;
  }

  const FivePointTarget &currentFivePointTarget() const {
    const auto &targets = fivePointTargets();
    int index = std::clamp(calibrationIndex_, 0, static_cast<int>(targets.size()) - 1);
    return targets[static_cast<size_t>(index)];
  }

  const FivePointTarget &fivePointTargetAt(int index) const {
    const auto &targets = fivePointTargets();
    int clamped = std::clamp(index, 0, static_cast<int>(targets.size()) - 1);
    return targets[static_cast<size_t>(clamped)];
  }

  std::filesystem::path ninePointSamplesCsvPath() const {
    return calibrationOutputDir_ / "cxcy2uv_samples.csv";
  }

  std::filesystem::path ninePointMappingJsonPath() const {
    return calibrationOutputDir_ / "cxcy2uv_mapping.json";
  }

  std::filesystem::path calibrationFramesDir() const {
    return calibrationOutputDir_ / "calibration_frames";
  }

  std::string calibrationFrameBaseName(int pointIndex, int region) const {
    std::ostringstream name;
    name << "point_" << std::setw(2) << std::setfill('0') << pointIndex << "_region_" << std::setw(2) << region;
    return name.str();
  }

  static std::string ninePointSamplesCsvHeader() {
    return "point_index,region,sample_trigger,pupil_detected,target_resolved,target_u,target_v,display_x,display_y,"
           "eye_cx,eye_cy,confidence,stable_seconds,diff_mean_norm,diff_max_norm,ellipse_major_radius,"
           "ellipse_minor_radius,ellipse_theta_radians,roi_x,roi_y,roi_width,roi_height,scene_width,scene_height,"
           "eye_sequence,scene_sequence,eye_steady_seconds,scene_steady_seconds,marker_u,marker_v,marker_radius,"
           "marker_inner_radius,marker_score,frames_directory,stability_eye,eye_image_file,left_eye_image_file,"
           "right_eye_image_file,scene_image_file,eye_annotated_image_file,left_eye_annotated_image_file,"
           "right_eye_annotated_image_file,scene_annotated_image_file,left_pupil_active,left_pupil_detected,"
           "left_eye_cx,left_eye_cy,left_eye_confidence,left_ellipse_major_radius,left_ellipse_minor_radius,"
           "left_ellipse_theta_radians,left_roi_x,left_roi_y,left_roi_width,left_roi_height,left_eye_width,"
           "left_eye_height,left_eye_sequence,left_eye_steady_seconds,right_pupil_active,right_pupil_detected,"
           "right_eye_cx,right_eye_cy,right_eye_confidence,right_ellipse_major_radius,right_ellipse_minor_radius,"
           "right_ellipse_theta_radians,right_roi_x,right_roi_y,right_roi_width,right_roi_height,right_eye_width,"
           "right_eye_height,right_eye_sequence,right_eye_steady_seconds\n";
  }

  static void writePupilObservationCsv(std::ostream &csv, const PupilObservation &observation) {
    bool detected = observation.active && observation.detected;
    csv << ',' << (observation.active ? "true" : "false") << ',' << (detected ? "true" : "false") << ','
        << (detected ? observation.cx : missingNumber()) << ',' << (detected ? observation.cy : missingNumber())
        << ',' << (detected ? observation.confidence : missingNumber()) << ','
        << (detected ? observation.ellipseMajorRadius : missingNumber()) << ','
        << (detected ? observation.ellipseMinorRadius : missingNumber()) << ','
        << (detected ? observation.ellipseThetaRadians : missingNumber()) << ','
        << (detected ? observation.roiX : 0) << ',' << (detected ? observation.roiY : 0) << ','
        << (detected ? observation.roiWidth : 0) << ',' << (detected ? observation.roiHeight : 0) << ','
        << observation.imageWidth << ',' << observation.imageHeight << ',' << observation.sequence << ','
        << observation.steadySeconds;
  }

  bool prepareNinePointOutputs() {
    ninePointSamples_.clear();
    ninePointMapping_ = CxCyToUvQuadraticMapping{};
    leftEyeMapping_ = CxCyToUvQuadraticMapping{};
    rightEyeMapping_ = CxCyToUvQuadraticMapping{};
    ninePointPreviewEnabled_ = false;
    leftEyePreviewEnabled_ = false;
    rightEyePreviewEnabled_ = false;
    fivePointPreviewEnabled_ = false;
    calibrationFramesDir_ = calibrationFramesDir();
    std::filesystem::create_directories(calibrationFramesDir_);

    std::ofstream csv(ninePointSamplesCsvPath());
    if (!csv.is_open()) {
      QMessageBox::critical(this, "Calibration error", "Could not open cxcy2uv_samples.csv.");
      return false;
    }
    csv << ninePointSamplesCsvHeader();
    return true;
  }

  void writeNinePointSamplesCsv() {
    std::ofstream csv(ninePointSamplesCsvPath());
    if (!csv.is_open()) {
      return;
    }
    csv << ninePointSamplesCsvHeader();
    csv << std::fixed << std::setprecision(9);
    for (const NinePointSample &sample : ninePointSamples_) {
      csv << sample.pointIndex << ',' << sample.region << ',' << sample.sampleTrigger << ','
          << (sample.pupilDetected ? "true" : "false") << ',' << (sample.targetResolved ? "true" : "false")
          << ',' << sample.targetU << ',' << sample.targetV << ',' << sample.displayX << ',' << sample.displayY
          << ',' << sample.eyeCx << ',' << sample.eyeCy << ',' << sample.confidence << ',' << sample.stableSeconds
          << ',' << sample.diffMeanNorm << ',' << sample.diffMaxNorm << ',' << sample.ellipseMajorRadius << ','
          << sample.ellipseMinorRadius << ',' << sample.ellipseThetaRadians << ',' << sample.roiX << ','
          << sample.roiY << ',' << sample.roiWidth << ',' << sample.roiHeight << ',' << sample.sceneWidth << ','
          << sample.sceneHeight << ',' << sample.eyeSequence << ',' << sample.sceneSequence << ','
          << sample.eyeSteadySeconds << ',' << sample.sceneSteadySeconds << ',' << sample.markerU << ','
          << sample.markerV << ',' << sample.markerRadius << ',' << sample.markerInnerRadius << ','
          << sample.markerScore << ',' << sample.frameDirectory << ',' << sample.stabilityEye << ','
          << sample.eyeImageFile << ',' << sample.leftEyeImageFile << ',' << sample.rightEyeImageFile << ','
          << sample.sceneImageFile << ',' << sample.eyeAnnotatedImageFile << ',' << sample.leftEyeAnnotatedImageFile
          << ',' << sample.rightEyeAnnotatedImageFile << ',' << sample.sceneAnnotatedImageFile;
      writePupilObservationCsv(csv, sample.leftPupil);
      writePupilObservationCsv(csv, sample.rightPupil);
      csv << '\n';
    }
  }

  struct EyePreviewCapture {
    bool active = false;
    Snapshot snapshot;
    QImage image;
  };

  bool loadEyePreviewCapture(const UvcCameraWorker &worker, const Snapshot &snapshot, const char *label,
                             EyePreviewCapture *capture, QString *error) const {
    if (capture == nullptr) {
      return false;
    }
    *capture = EyePreviewCapture{};
    if (!worker.enabled()) {
      return true;
    }

    capture->active = true;
    capture->snapshot = snapshot;
    capture->image = worker.preprocessedPreviewImage(snapshot);
    if (capture->image.isNull()) {
      if (error != nullptr) {
        *error = QString("No %1 frame was available at the calibration point.").arg(label);
      }
      return false;
    }
    return true;
  }

  bool saveEyePreviewCaptureImage(const EyePreviewCapture &capture, const std::filesystem::path &path,
                                  std::string *fileName, QString *error, const char *description) const {
    if (fileName != nullptr) {
      fileName->clear();
    }
    if (!capture.active) {
      return true;
    }
    if (!saveJpegImage(capture.image, path, error, description)) {
      return false;
    }
    if (fileName != nullptr) {
      *fileName = path.filename().string();
    }
    return true;
  }

  bool saveEyePreviewCaptureAnnotatedImage(const EyePreviewCapture &capture, const std::filesystem::path &path,
                                           std::string *fileName, const QRect &roi, const PupilEllipse &ellipse,
                                           QString *error, const char *description) const {
    if (fileName != nullptr) {
      fileName->clear();
    }
    if (!capture.active) {
      return true;
    }
    if (!saveJpegImage(annotatedEyeImage(capture.image, ellipse, roi), path, error, description)) {
      return false;
    }
    if (fileName != nullptr) {
      *fileName = path.filename().string();
    }
    return true;
  }

  static bool stabilityPreviewAvailable(const EyeStabilityDetector::Result &stability) {
    return stability.valid && !stability.orientedFrame.isNull();
  }

  static bool stabilityPupilDetected(const EyeStabilityDetector::Result &stability) {
    return stability.valid && stability.pupilDetected && stability.ellipse.valid;
  }

  static QRect stabilityRoi(const EyeStabilityDetector::Result &stability) {
    if (!stabilityPupilDetected(stability)) {
      return {};
    }
    return QRect(stability.roiX, stability.roiY, stability.roiWidth, stability.roiHeight);
  }

  static void applyStabilityPreviewToCapture(EyePreviewCapture *capture,
                                             const EyeStabilityDetector::Result &stability) {
    if (capture == nullptr || !capture->active || !stabilityPreviewAvailable(stability)) {
      return;
    }
    capture->snapshot = stability.frame;
    capture->image = stability.orientedFrame;
  }

  bool saveNinePointStableSample(DominantEye acceptedEye, const EyeStabilityDetector::Result &stability,
                                 const EyeStabilityDetector::Result &leftStability,
                                 const EyeStabilityDetector::Result &rightStability,
                                 const Snapshot &sceneSnap, const Snapshot &leftEyeSnap, const Snapshot &rightEyeSnap,
                                 QString *error) {
    if (!stabilityPreviewAvailable(stability)) {
      if (error != nullptr) {
        *error = "No eye image was available at the calibration point.";
      }
      return false;
    }
    if (!sceneSnap.hasFrame || sceneSnap.jpeg.isEmpty()) {
      if (error != nullptr) {
        *error = "No scene frame was available at the stable point.";
      }
      return false;
    }
    int region = calibrationOrder_[static_cast<size_t>(std::clamp(calibrationIndex_, 0,
                                                                  static_cast<int>(calibrationOrder_.size()) - 1))];
    std::string frameBase = calibrationFrameBaseName(calibrationIndex_ + 1, region);
    std::filesystem::path leftEyePath = calibrationFramesDir_ / (frameBase + "_left_eye.jpg");
    std::filesystem::path rightEyePath = calibrationFramesDir_ / (frameBase + "_right_eye.jpg");
    std::filesystem::path scenePath = calibrationFramesDir_ / (frameBase + "_scene.jpg");
    std::filesystem::path leftEyeAnnotatedPath = calibrationFramesDir_ / (frameBase + "_left_eye_annotated.jpg");
    std::filesystem::path rightEyeAnnotatedPath = calibrationFramesDir_ / (frameBase + "_right_eye_annotated.jpg");
    bool hasPupil = stabilityPupilDetected(stability);

    EyePreviewCapture leftCapture;
    EyePreviewCapture rightCapture;
    if (!loadEyePreviewCapture(leftEye_, leftEyeSnap, "Left Eye", &leftCapture, error) ||
        !loadEyePreviewCapture(rightEye_, rightEyeSnap, "Right Eye", &rightCapture, error)) {
      return false;
    }
    auto observationFromCapture = [](const EyePreviewCapture &capture) {
      PupilObservation observation;
      observation.active = capture.active;
      observation.imageWidth = capture.image.isNull() ? static_cast<int>(capture.snapshot.width) : capture.image.width();
      observation.imageHeight =
          capture.image.isNull() ? static_cast<int>(capture.snapshot.height) : capture.image.height();
      observation.sequence = capture.snapshot.sequence;
      observation.steadySeconds = capture.snapshot.steadySeconds;
      return observation;
    };
    auto observationFromStability = [](const EyeStabilityDetector::Result &result) {
      PupilObservation observation;
      observation.active = true;
      observation.detected = result.pupilDetected && result.ellipse.valid;
      observation.cx = observation.detected ? result.ellipse.cx : 0.0;
      observation.cy = observation.detected ? result.ellipse.cy : 0.0;
      observation.confidence = observation.detected ? result.confidence : 0.0;
      observation.ellipseMajorRadius = observation.detected ? result.ellipse.majorRadius : 0.0;
      observation.ellipseMinorRadius = observation.detected ? result.ellipse.minorRadius : 0.0;
      observation.ellipseThetaRadians = observation.detected ? result.ellipse.thetaRadians : 0.0;
      observation.roiX = observation.detected ? result.roiX : 0;
      observation.roiY = observation.detected ? result.roiY : 0;
      observation.roiWidth = observation.detected ? result.roiWidth : 0;
      observation.roiHeight = observation.detected ? result.roiHeight : 0;
      observation.imageWidth =
          result.orientedFrame.isNull() ? static_cast<int>(result.frame.width) : result.orientedFrame.width();
      observation.imageHeight =
          result.orientedFrame.isNull() ? static_cast<int>(result.frame.height) : result.orientedFrame.height();
      observation.sequence = result.frame.sequence;
      observation.steadySeconds = result.frame.steadySeconds;
      observation.ellipse = observation.detected ? result.ellipse : PupilEllipse{};
      return observation;
    };
    DominantEye stabilityEye = acceptedEye == DominantEye::None ? dominantEye_.load() : acceptedEye;
    applyStabilityPreviewToCapture(&leftCapture, leftStability);
    applyStabilityPreviewToCapture(&rightCapture, rightStability);
    if (stabilityEye == DominantEye::Left && leftCapture.active) {
      applyStabilityPreviewToCapture(&leftCapture, stability);
    } else if (stabilityEye == DominantEye::Right && rightCapture.active) {
      applyStabilityPreviewToCapture(&rightCapture, stability);
    }

    std::string leftEyeImageFile;
    std::string rightEyeImageFile;
    std::string leftEyeAnnotatedImageFile;
    std::string rightEyeAnnotatedImageFile;
    if (!saveEyePreviewCaptureImage(leftCapture, leftEyePath, &leftEyeImageFile, error, "the left eye preview frame") ||
        !saveEyePreviewCaptureImage(rightCapture, rightEyePath, &rightEyeImageFile, error,
                                    "the right eye preview frame")) {
      return false;
    }
    if (!saveSnapshotJpeg(sceneSnap, scenePath, error, "the scene camera frame")) {
      return false;
    }
    const EyeStabilityDetector::Result *leftAnnotationStability = &leftStability;
    const EyeStabilityDetector::Result *rightAnnotationStability = &rightStability;
    if (stabilityEye == DominantEye::Left) {
      leftAnnotationStability = &stability;
    } else if (stabilityEye == DominantEye::Right) {
      rightAnnotationStability = &stability;
    }
    QRect leftRoi = stabilityRoi(*leftAnnotationStability);
    QRect rightRoi = stabilityRoi(*rightAnnotationStability);
    PupilEllipse leftEllipse = stabilityPupilDetected(*leftAnnotationStability) ? leftAnnotationStability->ellipse
                                                                                : PupilEllipse{};
    PupilEllipse rightEllipse = stabilityPupilDetected(*rightAnnotationStability) ? rightAnnotationStability->ellipse
                                                                                  : PupilEllipse{};
    if (!saveEyePreviewCaptureAnnotatedImage(leftCapture, leftEyeAnnotatedPath, &leftEyeAnnotatedImageFile, leftRoi,
                                             leftEllipse, error, "the annotated left eye preview frame") ||
        !saveEyePreviewCaptureAnnotatedImage(rightCapture, rightEyeAnnotatedPath, &rightEyeAnnotatedImageFile,
                                             rightRoi, rightEllipse, error,
                                             "the annotated right eye preview frame")) {
      return false;
    }

    QPointF displayPoint = calibrationWindow_.currentPointCenter();
    NinePointSample sample;
    sample.pointIndex = calibrationIndex_ + 1;
    sample.region = region;
    sample.sampleTrigger = hasPupil ? "yolo_stability" : "manual_enter";
    sample.pupilDetected = hasPupil;
    sample.displayX = displayPoint.x();
    sample.displayY = displayPoint.y();
    sample.eyeCx = hasPupil ? stability.ellipse.cx : missingNumber();
    sample.eyeCy = hasPupil ? stability.ellipse.cy : missingNumber();
    sample.confidence = hasPupil ? stability.confidence : missingNumber();
    sample.stableSeconds = stability.stableSeconds;
    sample.diffMeanNorm = stability.diffMeanNorm;
    sample.diffMaxNorm = stability.diffMaxNorm;
    sample.ellipseMajorRadius = hasPupil ? stability.ellipse.majorRadius : missingNumber();
    sample.ellipseMinorRadius = hasPupil ? stability.ellipse.minorRadius : missingNumber();
    sample.ellipseThetaRadians = hasPupil ? stability.ellipse.thetaRadians : missingNumber();
    sample.roiX = hasPupil ? stability.roiX : 0;
    sample.roiY = hasPupil ? stability.roiY : 0;
    sample.roiWidth = hasPupil ? stability.roiWidth : 0;
    sample.roiHeight = hasPupil ? stability.roiHeight : 0;
    sample.sceneWidth = static_cast<int>(sceneSnap.width > 0 ? sceneSnap.width : scene_.spec().width);
    sample.sceneHeight = static_cast<int>(sceneSnap.height > 0 ? sceneSnap.height : scene_.spec().height);
    sample.eyeSequence = stability.frame.sequence;
    sample.sceneSequence = sceneSnap.sequence;
    sample.eyeSteadySeconds = stability.frame.steadySeconds;
    sample.sceneSteadySeconds = sceneSnap.steadySeconds;
    sample.sceneFrame = sceneSnap;
    sample.frameDirectory = calibrationFramesDir_.filename().string();
    sample.stabilityEye = dominantEyeMetaValue(stabilityEye);
    sample.leftEyeImageFile = leftEyeImageFile;
    sample.rightEyeImageFile = rightEyeImageFile;
    sample.eyeImageFile = stabilityEye == DominantEye::Right ? rightEyeImageFile : leftEyeImageFile;
    sample.sceneImageFile = scenePath.filename().string();
    sample.leftEyeAnnotatedImageFile = leftEyeAnnotatedImageFile;
    sample.rightEyeAnnotatedImageFile = rightEyeAnnotatedImageFile;
    sample.eyeAnnotatedImageFile =
        stabilityEye == DominantEye::Right ? rightEyeAnnotatedImageFile : leftEyeAnnotatedImageFile;
    sample.leftPupil = observationFromCapture(leftCapture);
    sample.rightPupil = observationFromCapture(rightCapture);
    auto applyObservationFromStability = [&](DominantEye eye, const EyeStabilityDetector::Result &result) {
      if (!stabilityPupilDetected(result)) {
        return;
      }
      if (PupilObservation *pupil = pupilObservationForEye(sample, eye)) {
        *pupil = observationFromStability(result);
      }
    };
    applyObservationFromStability(DominantEye::Left, leftStability);
    applyObservationFromStability(DominantEye::Right, rightStability);
    if (hasPupil) {
      applyObservationFromStability(stabilityEye, stability);
    }
    ninePointSamples_.push_back(std::move(sample));
    return true;
  }

  bool saveNinePointSceneAnnotatedFrame(NinePointSample &sample, QString *error) {
    if (!sample.targetResolved) {
      if (error != nullptr) {
        *error = QString("Point %1 region %2 target has not been resolved.")
                     .arg(sample.pointIndex)
                     .arg(sample.region);
      }
      return false;
    }
    std::filesystem::create_directories(calibrationFramesDir_);
    std::filesystem::path sceneAnnotatedPath =
        calibrationFramesDir_ / (calibrationFrameBaseName(sample.pointIndex, sample.region) + "_scene_annotated.jpg");
    if (!saveJpegImage(annotatedSceneImage(sample.sceneFrame, QPointF(sample.targetU, sample.targetV)),
                       sceneAnnotatedPath, error, "the annotated scene camera frame")) {
      return false;
    }
    sample.sceneAnnotatedImageFile = sceneAnnotatedPath.filename().string();
    return true;
  }

  static QRect observationRoi(const PupilObservation &observation) {
    if (!observation.detected || observation.roiWidth <= 0 || observation.roiHeight <= 0) {
      return {};
    }
    return QRect(observation.roiX, observation.roiY, observation.roiWidth, observation.roiHeight);
  }

  static const PupilObservation *pupilObservationForEye(const NinePointSample &sample, DominantEye eye) {
    switch (eye) {
    case DominantEye::Left:
      return &sample.leftPupil;
    case DominantEye::Right:
      return &sample.rightPupil;
    case DominantEye::None:
      return nullptr;
    }
    return nullptr;
  }

  static PupilObservation *pupilObservationForEye(NinePointSample &sample, DominantEye eye) {
    switch (eye) {
    case DominantEye::Left:
      return &sample.leftPupil;
    case DominantEye::Right:
      return &sample.rightPupil;
    case DominantEye::None:
      return nullptr;
    }
    return nullptr;
  }

  static DominantEye dominantEyeFromMetaValue(const std::string &value) {
    if (value == "left_eye") {
      return DominantEye::Left;
    }
    if (value == "right_eye") {
      return DominantEye::Right;
    }
    return DominantEye::None;
  }

  const PupilObservation *referencePupilObservation(const NinePointSample &sample) const {
    const PupilObservation *reference =
        pupilObservationForEye(sample, dominantEyeFromMetaValue(sample.stabilityEye));
    if (reference != nullptr && reference->detected) {
      return reference;
    }
    if (sample.leftPupil.detected) {
      return &sample.leftPupil;
    }
    if (sample.rightPupil.detected) {
      return &sample.rightPupil;
    }
    return reference;
  }

  void updateReferencePupilFields(NinePointSample &sample) const {
    bool autoAccepted = sample.sampleTrigger == "yolo_stability";
    const PupilObservation *reference = referencePupilObservation(sample);
    bool detected = reference != nullptr && reference->detected;
    sample.pupilDetected = detected;
    sample.sampleTrigger = autoAccepted ? "yolo_stability" : (detected ? "manual_enter_yolo_postprocess" : "manual_enter");
    sample.eyeCx = detected ? reference->cx : missingNumber();
    sample.eyeCy = detected ? reference->cy : missingNumber();
    sample.confidence = detected ? reference->confidence : missingNumber();
    sample.ellipseMajorRadius = detected ? reference->ellipseMajorRadius : missingNumber();
    sample.ellipseMinorRadius = detected ? reference->ellipseMinorRadius : missingNumber();
    sample.ellipseThetaRadians = detected ? reference->ellipseThetaRadians : missingNumber();
    sample.roiX = detected ? reference->roiX : 0;
    sample.roiY = detected ? reference->roiY : 0;
    sample.roiWidth = detected ? reference->roiWidth : 0;
    sample.roiHeight = detected ? reference->roiHeight : 0;
    sample.eyeSequence = detected ? reference->sequence : 0;
    sample.eyeSteadySeconds = detected ? reference->steadySeconds : 0.0;
  }

  bool detectPupilForSavedEyeImage(EyeStabilityDetector::PupilYoloSegDetector &detector, NinePointSample &sample,
                                   DominantEye eye, QString *error) {
    PupilObservation *observation = pupilObservationForEye(sample, eye);
    if (observation == nullptr) {
      return true;
    }

    std::string imageFile;
    std::string *annotatedFile = nullptr;
    const char *eyeLabel = "";
    const char *suffix = "";
    if (eye == DominantEye::Left) {
      imageFile = sample.leftEyeImageFile;
      annotatedFile = &sample.leftEyeAnnotatedImageFile;
      eyeLabel = "Left Eye";
      suffix = "_left_eye_annotated.jpg";
    } else if (eye == DominantEye::Right) {
      imageFile = sample.rightEyeImageFile;
      annotatedFile = &sample.rightEyeAnnotatedImageFile;
      eyeLabel = "Right Eye";
      suffix = "_right_eye_annotated.jpg";
    }

    if (imageFile.empty()) {
      *observation = PupilObservation{};
      return true;
    }

    std::filesystem::path imagePath = calibrationFramesDir_ / imageFile;
    QImage image(QString::fromStdWString(imagePath.wstring()));
    if (image.isNull()) {
      if (error != nullptr) {
        *error = QString("%1 calibration image could not be read: %2")
                     .arg(QString::fromUtf8(eyeLabel), QString::fromStdWString(imagePath.wstring()));
      }
      return false;
    }

    observation->active = true;
    observation->imageWidth = image.width();
    observation->imageHeight = image.height();
    std::string inferenceError;
    EyeStabilityDetector::PupilDetection detection = detector.detect(image, &inferenceError);
    if (!inferenceError.empty()) {
      if (error != nullptr) {
        *error = QString("%1 pupil inference failed: %2")
                     .arg(QString::fromUtf8(eyeLabel), QString::fromStdString(inferenceError));
      }
      return false;
    }
    observation->detected = detection.valid && detection.ellipse.valid;
    if (observation->detected) {
      observation->cx = detection.ellipse.cx;
      observation->cy = detection.ellipse.cy;
      observation->confidence = detection.confidence;
      observation->ellipse = detection.ellipse;
      observation->ellipseMajorRadius = detection.ellipse.majorRadius;
      observation->ellipseMinorRadius = detection.ellipse.minorRadius;
      observation->ellipseThetaRadians = detection.ellipse.thetaRadians;
      observation->roiX = detection.roi.x;
      observation->roiY = detection.roi.y;
      observation->roiWidth = detection.roi.width;
      observation->roiHeight = detection.roi.height;
    }

    if (annotatedFile != nullptr) {
      if (annotatedFile->empty()) {
        *annotatedFile = calibrationFrameBaseName(sample.pointIndex, sample.region) + suffix;
      }
      std::filesystem::path annotatedPath = calibrationFramesDir_ / *annotatedFile;
      if (!saveJpegImage(annotatedEyeImage(image, observation->ellipse, observationRoi(*observation)), annotatedPath,
                         error, eyeLabel)) {
        return false;
      }
      if (eye == DominantEye::Left && sample.stabilityEye == "left_eye") {
        sample.eyeAnnotatedImageFile = *annotatedFile;
      } else if (eye == DominantEye::Right && sample.stabilityEye == "right_eye") {
        sample.eyeAnnotatedImageFile = *annotatedFile;
      }
    }
    return true;
  }

  bool postprocessNinePointPupils(QString *error) {
    EyeStabilityDetector::PupilYoloSegDetector leftDetector;
    EyeStabilityDetector::PupilYoloSegDetector rightDetector;
    std::string modelError;
    if (leftEye_.enabled() && !leftDetector.load(findPupilDetectorModel(leftEye_.spec()), &modelError)) {
      if (error != nullptr) {
        *error = QString::fromStdString(modelError.empty()
                                             ? "Could not load " + leftEye_.spec().pupilDetectorOnnxFileName + "."
                                             : modelError);
      }
      return false;
    }
    if (rightEye_.enabled() && !rightDetector.load(findPupilDetectorModel(rightEye_.spec()), &modelError)) {
      if (error != nullptr) {
        *error = QString::fromStdString(modelError.empty()
                                             ? "Could not load " + rightEye_.spec().pupilDetectorOnnxFileName + "."
                                             : modelError);
      }
      return false;
    }

    int activeImages = 0;
    int detectedPupils = 0;
    for (NinePointSample &sample : ninePointSamples_) {
      if (!sample.leftEyeImageFile.empty()) {
        ++activeImages;
      }
      if (!sample.rightEyeImageFile.empty()) {
        ++activeImages;
      }
      if (!detectPupilForSavedEyeImage(leftDetector, sample, DominantEye::Left, error) ||
          !detectPupilForSavedEyeImage(rightDetector, sample, DominantEye::Right, error)) {
        writeNinePointSamplesCsv();
        return false;
      }
      if (sample.leftPupil.detected) {
        ++detectedPupils;
      }
      if (sample.rightPupil.detected) {
        ++detectedPupils;
      }
      updateReferencePupilFields(sample);
    }

    writeNinePointSamplesCsv();
    if (activeImages <= 0) {
      if (error != nullptr) {
        *error = "No saved eye calibration images were available for pupil detection.";
      }
      return false;
    }
    if (detectedPupils <= 0) {
      if (error != nullptr) {
        *error = "No pupils were detected in the saved eye calibration images.";
      }
      return false;
    }
    return true;
  }

  bool resolveNinePointTargetsFromSceneFrames(QString *error) {
    if (ninePointSamples_.size() < static_cast<size_t>(calibrationPointCount())) {
      if (error != nullptr) {
        *error = QString("Need %1 stable samples, got %2.")
                     .arg(calibrationPointCount())
                     .arg(ninePointSamples_.size());
      }
      return false;
    }

    for (NinePointSample &sample : ninePointSamples_) {
      QString markerError;
      CircleMarkerDetection marker = circleMarkerDetector_.detect(sample.sceneFrame, &markerError);
      if (!marker.valid || !std::isfinite(marker.center.x()) || !std::isfinite(marker.center.y())) {
        writeNinePointSamplesCsv();
        if (error != nullptr) {
          *error = QString("Point %1 region %2 scene frame is missing a detectable circle marker.")
                       .arg(sample.pointIndex)
                       .arg(sample.region);
          if (!markerError.isEmpty()) {
            *error += "\n" + markerError;
          }
        }
        return false;
      }
      sample.markerU = marker.center.x();
      sample.markerV = marker.center.y();
      sample.markerRadius = marker.radius;
      sample.markerInnerRadius = marker.innerRadius;
      sample.markerScore = marker.score;
      sample.targetU = marker.center.x();
      sample.targetV = marker.center.y();
      sample.targetResolved = true;
      if (!saveNinePointSceneAnnotatedFrame(sample, error)) {
        writeNinePointSamplesCsv();
        return false;
      }
    }

    writeNinePointSamplesCsv();
    return true;
  }

  bool fitCxCyToUvMappingForEye(DominantEye eye, CxCyToUvQuadraticMapping *mapping, QString *error) const {
    if (mapping == nullptr) {
      return false;
    }
    *mapping = CxCyToUvQuadraticMapping{};

    std::vector<const NinePointSample *> usableSamples;
    usableSamples.reserve(ninePointSamples_.size());
    for (const NinePointSample &sample : ninePointSamples_) {
      const PupilObservation *observation = pupilObservationForEye(sample, eye);
      if (sample.targetResolved && observation != nullptr && observation->active && observation->detected) {
        usableSamples.push_back(&sample);
      }
    }

    if (usableSamples.size() < 5) {
      if (error != nullptr) {
        *error = QString("%1 mapping needs at least 5 detected samples, got %2.")
                     .arg(eye == DominantEye::Left ? "Left Eye" : "Right Eye")
                     .arg(usableSamples.size());
      }
      return false;
    }

    cv::Mat design(static_cast<int>(usableSamples.size()), 5, CV_64F);
    cv::Mat targetU(static_cast<int>(usableSamples.size()), 1, CV_64F);
    cv::Mat targetV(static_cast<int>(usableSamples.size()), 1, CV_64F);
    for (int row = 0; row < static_cast<int>(usableSamples.size()); ++row) {
      const NinePointSample &sample = *usableSamples[static_cast<size_t>(row)];
      const PupilObservation *observation = pupilObservationForEye(sample, eye);
      std::array<double, 5> f = CxCyToUvQuadraticMapping::features(observation->cx, observation->cy);
      for (int col = 0; col < 5; ++col) {
        design.at<double>(row, col) = f[static_cast<size_t>(col)];
      }
      targetU.at<double>(row, 0) = sample.targetU;
      targetV.at<double>(row, 0) = sample.targetV;
    }

    cv::Mat coeffU;
    cv::Mat coeffV;
    if (!cv::solve(design, targetU, coeffU, cv::DECOMP_SVD) ||
        !cv::solve(design, targetV, coeffV, cv::DECOMP_SVD)) {
      if (error != nullptr) {
        *error = QString("%1 quadratic cxcy2uv solve failed.")
                     .arg(eye == DominantEye::Left ? "Left Eye" : "Right Eye");
      }
      return false;
    }

    CxCyToUvQuadraticMapping fitted;
    fitted.valid = true;
    fitted.sampleCount = static_cast<int>(usableSamples.size());
    fitted.sceneWidth = usableSamples.empty() ? scene_.spec().width : usableSamples.front()->sceneWidth;
    fitted.sceneHeight = usableSamples.empty() ? scene_.spec().height : usableSamples.front()->sceneHeight;
    for (int i = 0; i < 5; ++i) {
      fitted.uCoefficients[static_cast<size_t>(i)] = coeffU.at<double>(i, 0);
      fitted.vCoefficients[static_cast<size_t>(i)] = coeffV.at<double>(i, 0);
    }

    double sumError = 0.0;
    double maxError = 0.0;
    for (const NinePointSample *sample : usableSamples) {
      const PupilObservation *observation = pupilObservationForEye(*sample, eye);
      QPointF predicted = fitted.predict(observation->cx, observation->cy);
      double errorPx = std::hypot(predicted.x() - sample->targetU, predicted.y() - sample->targetV);
      sumError += errorPx;
      maxError = std::max(maxError, errorPx);
    }
    fitted.meanErrorPx = sumError / static_cast<double>(usableSamples.size());
    fitted.maxErrorPx = maxError;
    *mapping = fitted;
    return true;
  }

  static bool anySamplesForEye(const std::vector<NinePointSample> &samples, DominantEye eye) {
    for (const NinePointSample &sample : samples) {
      const PupilObservation *observation = pupilObservationForEye(sample, eye);
      if (observation != nullptr && observation->active) {
        return true;
      }
    }
    return false;
  }

  static void writeMappingJsonObject(std::ostream &json, const CxCyToUvQuadraticMapping &mapping) {
    if (!mapping.valid) {
      json << "null";
      return;
    }
    json << "{\n";
    json << "      \"sample_count\": " << mapping.sampleCount << ",\n";
    json << "      \"scene_image_width\": " << mapping.sceneWidth << ",\n";
    json << "      \"scene_image_height\": " << mapping.sceneHeight << ",\n";
    json << "      \"mean_train_error_px\": " << mapping.meanErrorPx << ",\n";
    json << "      \"max_train_error_px\": " << mapping.maxErrorPx << ",\n";
    json << "      \"u_coefficients\": [" << mapping.uCoefficients[0] << ", " << mapping.uCoefficients[1] << ", "
         << mapping.uCoefficients[2] << ", " << mapping.uCoefficients[3] << ", " << mapping.uCoefficients[4]
         << "],\n";
    json << "      \"v_coefficients\": [" << mapping.vCoefficients[0] << ", " << mapping.vCoefficients[1] << ", "
         << mapping.vCoefficients[2] << ", " << mapping.vCoefficients[3] << ", " << mapping.vCoefficients[4]
         << "]\n";
    json << "    }";
  }

  bool writeNinePointMappingsJson(QString *error) const {
    std::ofstream json(ninePointMappingJsonPath());
    if (!json.is_open()) {
      if (error != nullptr) {
        *error = "Could not write cxcy2uv_mapping.json.";
      }
      return false;
    }
    json << std::fixed << std::setprecision(9);
    json << "{\n";
    json << "  \"version\": 2,\n";
    json << "  \"model\": \"cxcy2uv_quadratic\",\n";
    json << "  \"features\": [\"1\", \"cx\", \"cy\", \"cx2\", \"cy2\"],\n";
    json << "  \"source\": \"qt_circle_marker_manual_samples_yolo_postprocess\",\n";
    json << "  \"pupil_detector_by_eye\": {\"left_eye\": \""
         << jsonEscape(leftEye_.spec().pupilDetectorOnnxFileName) << "\", \"right_eye\": \""
         << jsonEscape(rightEye_.spec().pupilDetectorOnnxFileName) << "\"},\n";
    json << "  \"calibration_point_count\": " << calibrationPointCount() << ",\n";
    json << "  \"scene_marker_type\": \"concentric_circle\",\n";
    json << "  \"scene_marker_detection_phase\": \"after_all_calibration_points\",\n";
    json << "  \"pupil_detection_phase\": \"after_all_calibration_points\",\n";
    json << "  \"samples_csv\": \"" << jsonEscape(ninePointSamplesCsvPath().filename().string()) << "\",\n";
    json << "  \"frames_dir\": \"" << jsonEscape(calibrationFramesDir_.filename().string()) << "\",\n";
    json << "  \"mappings\": {\n";
    json << "    \"left_eye\": ";
    writeMappingJsonObject(json, leftEyeMapping_);
    json << ",\n";
    json << "    \"right_eye\": ";
    writeMappingJsonObject(json, rightEyeMapping_);
    json << "\n";
    json << "  }\n";
    json << "}\n";
    return true;
  }

  bool fitNinePointCxCyToUvMappings(QString *error) {
    leftEyeMapping_ = CxCyToUvQuadraticMapping{};
    rightEyeMapping_ = CxCyToUvQuadraticMapping{};
    leftEyePreviewEnabled_ = false;
    rightEyePreviewEnabled_ = false;
    ninePointMapping_ = CxCyToUvQuadraticMapping{};
    ninePointPreviewEnabled_ = false;

    if (!resolveNinePointTargetsFromSceneFrames(error)) {
      return false;
    }
    if (!postprocessNinePointPupils(error)) {
      return false;
    }

    bool leftActive = anySamplesForEye(ninePointSamples_, DominantEye::Left);
    bool rightActive = anySamplesForEye(ninePointSamples_, DominantEye::Right);
    QString leftError;
    QString rightError;
    bool leftReady = leftActive && fitCxCyToUvMappingForEye(DominantEye::Left, &leftEyeMapping_, &leftError);
    bool rightReady = rightActive && fitCxCyToUvMappingForEye(DominantEye::Right, &rightEyeMapping_, &rightError);
    leftEyePreviewEnabled_ = leftReady;
    rightEyePreviewEnabled_ = rightReady;
    ninePointPreviewEnabled_ = leftReady || rightReady;
    ninePointMapping_ = leftReady ? leftEyeMapping_ : (rightReady ? rightEyeMapping_ : CxCyToUvQuadraticMapping{});

    if (!ninePointPreviewEnabled_) {
      if (error != nullptr) {
        QStringList issues;
        if (leftActive) {
          issues.push_back(leftError.isEmpty() ? "Left Eye mapping failed." : leftError);
        }
        if (rightActive) {
          issues.push_back(rightError.isEmpty() ? "Right Eye mapping failed." : rightError);
        }
        *error = issues.isEmpty() ? "No active eye mapping could be fitted." : issues.join("\n");
      }
      return false;
    }

    QString writeError;
    if (!writeNinePointMappingsJson(&writeError)) {
      if (error != nullptr) {
        *error = writeError;
      }
      leftEyePreviewEnabled_ = false;
      rightEyePreviewEnabled_ = false;
      ninePointPreviewEnabled_ = false;
      return false;
    }

    if (error != nullptr) {
      QStringList warnings;
      if (leftActive && !leftReady && !leftError.isEmpty()) {
        warnings.push_back(leftError);
      }
      if (rightActive && !rightReady && !rightError.isEmpty()) {
        warnings.push_back(rightError);
      }
      *error = warnings.join("\n");
    }
    return true;
  }

  std::filesystem::path fivePointSamplesCsvPath() const {
    return calibrationOutputDir_ / "five_point_cxcy2uv_samples.csv";
  }

  std::filesystem::path fivePointMappingJsonPath() const {
    return calibrationOutputDir_ / "five_point_cxcy2uv_mapping.json";
  }

  std::filesystem::path fivePointPairsDir() const {
    return calibrationOutputDir_ / "five_point_pairs";
  }

  bool prepareFivePointOutputs() {
    fivePointSamples_.clear();
    fivePointMapping_ = CxCyToUvQuadraticMapping{};
    fivePointPreviewEnabled_ = false;
    ninePointSamples_.clear();
    ninePointMapping_ = CxCyToUvQuadraticMapping{};
    ninePointPreviewEnabled_ = false;
    fivePointPairsDir_ = fivePointPairsDir();
    std::filesystem::create_directories(fivePointPairsDir_);

    std::ofstream csv(fivePointSamplesCsvPath());
    if (!csv.is_open()) {
      QMessageBox::critical(this, "Calibration error", "Could not open five_point_cxcy2uv_samples.csv.");
      return false;
    }
    csv << "point_index,region,region_name,sample_trigger,pupil_detected,target_u,target_v,eye_cx,eye_cy,confidence,stable_seconds,"
           "diff_mean_norm,diff_max_norm,ellipse_major_radius,ellipse_minor_radius,ellipse_theta_radians,"
           "roi_x,roi_y,roi_width,roi_height,eye_width,eye_height,scene_width,scene_height,eye_sequence,"
           "scene_sequence,eye_steady_seconds,scene_steady_seconds,pair_directory,stability_eye,eye_image_file,"
           "left_eye_image_file,right_eye_image_file,scene_image_file,eye_annotated_image_file,"
           "left_eye_annotated_image_file,right_eye_annotated_image_file,scene_annotated_image_file,data_file\n";
    return true;
  }

  void appendFivePointSampleCsv(const FivePointSample &sample) {
    std::ofstream csv(fivePointSamplesCsvPath(), std::ios::app);
    if (!csv.is_open()) {
      return;
    }
    csv << std::fixed << std::setprecision(9) << sample.pointIndex << ',' << sample.region << ',' << sample.name << ','
        << sample.sampleTrigger << ',' << (sample.pupilDetected ? "true" : "false") << ',' << sample.targetU << ','
        << sample.targetV << ',' << sample.eyeCx << ',' << sample.eyeCy << ',' << sample.confidence << ','
        << sample.stableSeconds << ',' << sample.diffMeanNorm << ','
        << sample.diffMaxNorm << ',' << sample.ellipseMajorRadius << ',' << sample.ellipseMinorRadius << ','
        << sample.ellipseThetaRadians << ',' << sample.roiX << ',' << sample.roiY << ',' << sample.roiWidth << ','
        << sample.roiHeight << ',' << sample.eyeWidth << ',' << sample.eyeHeight << ',' << sample.sceneWidth << ','
        << sample.sceneHeight << ',' << sample.eyeSequence << ',' << sample.sceneSequence << ','
        << sample.eyeSteadySeconds << ',' << sample.sceneSteadySeconds << ',' << sample.pairDirectory << ','
        << sample.stabilityEye << ',' << sample.eyeImageFile << ',' << sample.leftEyeImageFile << ','
        << sample.rightEyeImageFile << ',' << sample.sceneImageFile << ',' << sample.eyeAnnotatedImageFile << ','
        << sample.leftEyeAnnotatedImageFile << ',' << sample.rightEyeAnnotatedImageFile << ','
        << sample.sceneAnnotatedImageFile << ',' << sample.dataFile << '\n';
  }

  bool writeFivePointSampleJson(const std::filesystem::path &path, const FivePointSample &sample, QString *error) {
    std::ofstream json(path);
    if (!json.is_open()) {
      if (error != nullptr) {
        *error = "Could not write the stable point data.json file.";
      }
      return false;
    }
    json << std::fixed << std::setprecision(9);
    json << "{\n";
    json << "  \"point_index\": " << sample.pointIndex << ",\n";
    json << "  \"region\": " << sample.region << ",\n";
    json << "  \"region_name\": \"" << jsonEscape(sample.name) << "\",\n";
    json << "  \"sample_trigger\": \"" << jsonEscape(sample.sampleTrigger) << "\",\n";
    json << "  \"pupil_detected\": " << (sample.pupilDetected ? "true" : "false") << ",\n";
    json << "  \"target_uv\": [" << sample.targetU << ", " << sample.targetV << "],\n";
    json << "  \"eye_center\": ";
    if (sample.pupilDetected) {
      json << "[" << sample.eyeCx << ", " << sample.eyeCy << "]";
    } else {
      json << "null";
    }
    json << ",\n";
    json << "  \"confidence\": ";
    writeJsonNumberOrNull(json, sample.confidence);
    json << ",\n";
    json << "  \"stable_seconds\": " << sample.stableSeconds << ",\n";
    json << "  \"diff_mean_norm\": " << sample.diffMeanNorm << ",\n";
    json << "  \"diff_max_norm\": " << sample.diffMaxNorm << ",\n";
    json << "  \"ellipse\": ";
    if (sample.pupilDetected) {
      json << "{\n";
      json << "    \"major_radius\": " << sample.ellipseMajorRadius << ",\n";
      json << "    \"minor_radius\": " << sample.ellipseMinorRadius << ",\n";
      json << "    \"theta_radians\": " << sample.ellipseThetaRadians << "\n";
      json << "  },\n";
    } else {
      json << "null,\n";
    }
    json << "  \"roi\": ";
    if (sample.pupilDetected) {
      json << "[" << sample.roiX << ", " << sample.roiY << ", " << sample.roiWidth << ", " << sample.roiHeight
           << "]";
    } else {
      json << "null";
    }
    json << ",\n";
    json << "  \"eye_image_size\": [" << sample.eyeWidth << ", " << sample.eyeHeight << "],\n";
    json << "  \"scene_image_size\": [" << sample.sceneWidth << ", " << sample.sceneHeight << "],\n";
    json << "  \"eye_sequence\": " << sample.eyeSequence << ",\n";
    json << "  \"scene_sequence\": " << sample.sceneSequence << ",\n";
    json << "  \"eye_steady_seconds\": " << sample.eyeSteadySeconds << ",\n";
    json << "  \"scene_steady_seconds\": " << sample.sceneSteadySeconds << ",\n";
    json << "  \"stability_eye\": \"" << jsonEscape(sample.stabilityEye) << "\",\n";
    json << "  \"eye_image_file\": \"" << jsonEscape(sample.eyeImageFile) << "\",\n";
    json << "  \"left_eye_image_file\": \"" << jsonEscape(sample.leftEyeImageFile) << "\",\n";
    json << "  \"right_eye_image_file\": \"" << jsonEscape(sample.rightEyeImageFile) << "\",\n";
    json << "  \"scene_image_file\": \"" << jsonEscape(sample.sceneImageFile) << "\",\n";
    json << "  \"eye_annotated_image_file\": \"" << jsonEscape(sample.eyeAnnotatedImageFile) << "\",\n";
    json << "  \"left_eye_annotated_image_file\": \"" << jsonEscape(sample.leftEyeAnnotatedImageFile) << "\",\n";
    json << "  \"right_eye_annotated_image_file\": \"" << jsonEscape(sample.rightEyeAnnotatedImageFile) << "\",\n";
    json << "  \"scene_annotated_image_file\": \"" << jsonEscape(sample.sceneAnnotatedImageFile) << "\"\n";
    json << "}\n";
    return true;
  }

  bool saveFivePointStableSample(const EyeStabilityDetector::Result &stability, const Snapshot &sceneSnap,
                                 QString *error) {
    if (!stability.valid || stability.orientedFrame.isNull()) {
      if (error != nullptr) {
        *error = "No eye image was available at the calibration point.";
      }
      return false;
    }
    if (!sceneSnap.hasFrame || sceneSnap.jpeg.isEmpty()) {
      if (error != nullptr) {
        *error = "No scene frame was available at the stable point.";
      }
      return false;
    }

    const FivePointTarget &target = currentFivePointTarget();
    int sceneWidth = static_cast<int>(sceneSnap.width > 0 ? sceneSnap.width : scene_.spec().width);
    int sceneHeight = static_cast<int>(sceneSnap.height > 0 ? sceneSnap.height : scene_.spec().height);
    int eyeWidth = stability.orientedFrame.isNull() ? static_cast<int>(stability.frame.width) : stability.orientedFrame.width();
    int eyeHeight =
        stability.orientedFrame.isNull() ? static_cast<int>(stability.frame.height) : stability.orientedFrame.height();
    bool hasPupil = stability.pupilDetected && stability.ellipse.valid;

    std::ostringstream dirName;
    dirName << "point_" << std::setw(2) << std::setfill('0') << target.pointIndex << "_" << target.name;
    std::filesystem::path pairDir = fivePointPairsDir_ / dirName.str();
    std::filesystem::create_directories(pairDir);
    std::filesystem::path leftEyePath = pairDir / "left_eye.jpg";
    std::filesystem::path rightEyePath = pairDir / "right_eye.jpg";
    std::filesystem::path scenePath = pairDir / "scene.jpg";
    std::filesystem::path leftEyeAnnotatedPath = pairDir / "left_eye_annotated.jpg";
    std::filesystem::path rightEyeAnnotatedPath = pairDir / "right_eye_annotated.jpg";
    std::filesystem::path sceneAnnotatedPath = pairDir / "scene_annotated.jpg";
    std::filesystem::path dataPath = pairDir / "data.json";
    double targetU = target.normalized.x() * sceneWidth;
    double targetV = target.normalized.y() * sceneHeight;

    EyePreviewCapture leftCapture;
    EyePreviewCapture rightCapture;
    if (!loadEyePreviewCapture(leftEye_, leftEye_.snapshot(), "Left Eye", &leftCapture, error) ||
        !loadEyePreviewCapture(rightEye_, rightEye_.snapshot(), "Right Eye", &rightCapture, error)) {
      return false;
    }
    DominantEye stabilityEye = dominantEye_.load();
    if (stabilityEye == DominantEye::Left && leftCapture.active) {
      leftCapture.snapshot = stability.frame;
      leftCapture.image = stability.orientedFrame;
    } else if (stabilityEye == DominantEye::Right && rightCapture.active) {
      rightCapture.snapshot = stability.frame;
      rightCapture.image = stability.orientedFrame;
    }

    std::string leftEyeImageFile;
    std::string rightEyeImageFile;
    std::string leftEyeAnnotatedImageFile;
    std::string rightEyeAnnotatedImageFile;
    if (!saveEyePreviewCaptureImage(leftCapture, leftEyePath, &leftEyeImageFile, error, "the left eye preview frame") ||
        !saveEyePreviewCaptureImage(rightCapture, rightEyePath, &rightEyeImageFile, error,
                                    "the right eye preview frame")) {
      return false;
    }
    if (!saveSnapshotJpeg(sceneSnap, scenePath, error, "the scene camera frame")) {
      return false;
    }
    QRect roi(stability.roiX, stability.roiY, stability.roiWidth, stability.roiHeight);
    QRect leftRoi = stabilityEye == DominantEye::Left ? roi : QRect();
    QRect rightRoi = stabilityEye == DominantEye::Right ? roi : QRect();
    PupilEllipse leftEllipse = stabilityEye == DominantEye::Left ? stability.ellipse : PupilEllipse{};
    PupilEllipse rightEllipse = stabilityEye == DominantEye::Right ? stability.ellipse : PupilEllipse{};
    if (!saveEyePreviewCaptureAnnotatedImage(leftCapture, leftEyeAnnotatedPath, &leftEyeAnnotatedImageFile, leftRoi,
                                             leftEllipse, error, "the annotated left eye preview frame") ||
        !saveEyePreviewCaptureAnnotatedImage(rightCapture, rightEyeAnnotatedPath, &rightEyeAnnotatedImageFile,
                                             rightRoi, rightEllipse, error,
                                             "the annotated right eye preview frame")) {
      return false;
    }
    if (!saveJpegImage(annotatedSceneImage(sceneSnap, QPointF(targetU, targetV)), sceneAnnotatedPath, error,
                       "the annotated scene camera frame")) {
      return false;
    }

    FivePointSample sample;
    sample.pointIndex = target.pointIndex;
    sample.region = target.region;
    sample.name = target.name;
    sample.sampleTrigger = hasPupil ? "yolo_stability" : "manual_enter";
    sample.pupilDetected = hasPupil;
    sample.targetU = targetU;
    sample.targetV = targetV;
    sample.eyeCx = hasPupil ? stability.ellipse.cx : missingNumber();
    sample.eyeCy = hasPupil ? stability.ellipse.cy : missingNumber();
    sample.confidence = hasPupil ? stability.confidence : missingNumber();
    sample.stableSeconds = stability.stableSeconds;
    sample.diffMeanNorm = stability.diffMeanNorm;
    sample.diffMaxNorm = stability.diffMaxNorm;
    sample.ellipseMajorRadius = hasPupil ? stability.ellipse.majorRadius : missingNumber();
    sample.ellipseMinorRadius = hasPupil ? stability.ellipse.minorRadius : missingNumber();
    sample.ellipseThetaRadians = hasPupil ? stability.ellipse.thetaRadians : missingNumber();
    sample.roiX = hasPupil ? stability.roiX : 0;
    sample.roiY = hasPupil ? stability.roiY : 0;
    sample.roiWidth = hasPupil ? stability.roiWidth : 0;
    sample.roiHeight = hasPupil ? stability.roiHeight : 0;
    sample.eyeWidth = eyeWidth;
    sample.eyeHeight = eyeHeight;
    sample.sceneWidth = sceneWidth;
    sample.sceneHeight = sceneHeight;
    sample.eyeSequence = stability.frame.sequence;
    sample.sceneSequence = sceneSnap.sequence;
    sample.eyeSteadySeconds = stability.frame.steadySeconds;
    sample.sceneSteadySeconds = sceneSnap.steadySeconds;
    sample.pairDirectory = pairDir.filename().string();
    sample.stabilityEye = dominantEyeMetaValue(stabilityEye);
    sample.leftEyeImageFile = leftEyeImageFile;
    sample.rightEyeImageFile = rightEyeImageFile;
    sample.eyeImageFile = stabilityEye == DominantEye::Right ? rightEyeImageFile : leftEyeImageFile;
    sample.sceneImageFile = scenePath.filename().string();
    sample.leftEyeAnnotatedImageFile = leftEyeAnnotatedImageFile;
    sample.rightEyeAnnotatedImageFile = rightEyeAnnotatedImageFile;
    sample.eyeAnnotatedImageFile =
        stabilityEye == DominantEye::Right ? rightEyeAnnotatedImageFile : leftEyeAnnotatedImageFile;
    sample.sceneAnnotatedImageFile = sceneAnnotatedPath.filename().string();
    sample.dataFile = dataPath.filename().string();
    if (!writeFivePointSampleJson(dataPath, sample, error)) {
      return false;
    }
    fivePointSamples_.push_back(sample);
    appendFivePointSampleCsv(sample);
    return true;
  }

  bool fitFivePointCxCyToUvMapping(QString *error) {
    if (fivePointSamples_.size() < fivePointTargets().size()) {
      if (error != nullptr) {
        *error = QString("Need 5 stable samples, got %1.").arg(fivePointSamples_.size());
      }
      return false;
    }

    cv::Mat design(static_cast<int>(fivePointSamples_.size()), 5, CV_64F);
    cv::Mat targetU(static_cast<int>(fivePointSamples_.size()), 1, CV_64F);
    cv::Mat targetV(static_cast<int>(fivePointSamples_.size()), 1, CV_64F);
    for (int row = 0; row < static_cast<int>(fivePointSamples_.size()); ++row) {
      const FivePointSample &sample = fivePointSamples_[static_cast<size_t>(row)];
      std::array<double, 5> f = CxCyToUvQuadraticMapping::features(sample.eyeCx, sample.eyeCy);
      for (int col = 0; col < 5; ++col) {
        design.at<double>(row, col) = f[static_cast<size_t>(col)];
      }
      targetU.at<double>(row, 0) = sample.targetU;
      targetV.at<double>(row, 0) = sample.targetV;
    }

    cv::Mat coeffU;
    cv::Mat coeffV;
    if (!cv::solve(design, targetU, coeffU, cv::DECOMP_SVD) ||
        !cv::solve(design, targetV, coeffV, cv::DECOMP_SVD)) {
      if (error != nullptr) {
        *error = "Quadratic cxcy2uv solve failed.";
      }
      return false;
    }

    CxCyToUvQuadraticMapping mapping;
    mapping.valid = true;
    mapping.sampleCount = static_cast<int>(fivePointSamples_.size());
    mapping.sceneWidth = fivePointSamples_.empty() ? scene_.spec().width : fivePointSamples_.front().sceneWidth;
    mapping.sceneHeight = fivePointSamples_.empty() ? scene_.spec().height : fivePointSamples_.front().sceneHeight;
    for (int i = 0; i < 5; ++i) {
      mapping.uCoefficients[static_cast<size_t>(i)] = coeffU.at<double>(i, 0);
      mapping.vCoefficients[static_cast<size_t>(i)] = coeffV.at<double>(i, 0);
    }

    double sumError = 0.0;
    double maxError = 0.0;
    for (const FivePointSample &sample : fivePointSamples_) {
      QPointF predicted = mapping.predict(sample.eyeCx, sample.eyeCy);
      double errorPx = std::hypot(predicted.x() - sample.targetU, predicted.y() - sample.targetV);
      sumError += errorPx;
      maxError = std::max(maxError, errorPx);
    }
    mapping.meanErrorPx = sumError / static_cast<double>(fivePointSamples_.size());
    mapping.maxErrorPx = maxError;
    fivePointMapping_ = mapping;

    std::ofstream json(fivePointMappingJsonPath());
    if (!json.is_open()) {
      if (error != nullptr) {
        *error = "Could not write five_point_cxcy2uv_mapping.json.";
      }
      fivePointMapping_ = CxCyToUvQuadraticMapping{};
      return false;
    }
    json << std::fixed << std::setprecision(9);
    json << "{\n";
    json << "  \"version\": 1,\n";
    json << "  \"model\": \"cxcy2uv_quadratic\",\n";
    json << "  \"features\": [\"1\", \"cx\", \"cy\", \"cx2\", \"cy2\"],\n";
    json << "  \"source\": \"qt_5point_stability_samples\",\n";
    json << "  \"sample_count\": " << mapping.sampleCount << ",\n";
    json << "  \"scene_image_width\": " << mapping.sceneWidth << ",\n";
    json << "  \"scene_image_height\": " << mapping.sceneHeight << ",\n";
    json << "  \"mean_train_error_px\": " << mapping.meanErrorPx << ",\n";
    json << "  \"max_train_error_px\": " << mapping.maxErrorPx << ",\n";
    json << "  \"u_coefficients\": [" << mapping.uCoefficients[0] << ", " << mapping.uCoefficients[1] << ", "
         << mapping.uCoefficients[2] << ", " << mapping.uCoefficients[3] << ", " << mapping.uCoefficients[4]
         << "],\n";
    json << "  \"v_coefficients\": [" << mapping.vCoefficients[0] << ", " << mapping.vCoefficients[1] << ", "
         << mapping.vCoefficients[2] << ", " << mapping.vCoefficients[3] << ", " << mapping.vCoefficients[4]
         << "],\n";
    json << "  \"samples_csv\": \"" << jsonEscape(fivePointSamplesCsvPath().filename().string()) << "\",\n";
    json << "  \"pairs_dir\": \"" << jsonEscape(fivePointPairsDir_.filename().string()) << "\"\n";
    json << "}\n";
    fivePointPreviewEnabled_ = true;
    return true;
  }

  bool currentMappedPreviewPoint(const CxCyToUvQuadraticMapping &mapping,
                                 const EyeStabilityDetector::Result &result, QPointF *point) const {
    if (!mapping.valid || point == nullptr) {
      return false;
    }
    if (!result.valid || !result.pupilDetected || !result.ellipse.valid) {
      return false;
    }
    QPointF predicted = mapping.predict(result.ellipse.cx, result.ellipse.cy);
    if (!std::isfinite(predicted.x()) || !std::isfinite(predicted.y())) {
      return false;
    }
    *point = predicted;
    return true;
  }

  bool currentCalibrationPreviewPoints(std::vector<CameraPanel::MappedOverlayPoint> *points) const {
    if (points == nullptr) {
      return false;
    }
    points->clear();
    if (leftEyePreviewEnabled_) {
      QPointF point;
      if (currentMappedPreviewPoint(leftEyeMapping_, leftPupilDetector_.result(), &point)) {
        points->push_back(CameraPanel::MappedOverlayPoint{point, QColor("#39d46a"), "L"});
      }
    }
    if (rightEyePreviewEnabled_) {
      QPointF point;
      if (currentMappedPreviewPoint(rightEyeMapping_, rightPupilDetector_.result(), &point)) {
        points->push_back(CameraPanel::MappedOverlayPoint{point, QColor("#62b6ff"), "R"});
      }
    }
    if (points->empty() && fivePointPreviewEnabled_) {
      QPointF point;
      if (currentMappedPreviewPoint(fivePointMapping_, eyeStability_.result(), &point)) {
        points->push_back(CameraPanel::MappedOverlayPoint{point, QColor("#37ff73"), ""});
      }
    }
    return !points->empty();
  }

  bool prepareCalibrationOutput() {
    std::filesystem::path base;
    if (!validateBaseOutputDirectory(&base)) {
      return false;
    }
    calibrationOutputDir_ = base / outputFolderName(true);
    std::filesystem::create_directories(calibrationOutputDir_);

    std::ofstream meta(calibrationOutputDir_ / "meta.txt");
    if (!meta.is_open()) {
      QMessageBox::critical(this, "Calibration error", "Could not open calibration meta.txt.");
      calibrationOutputDir_.clear();
      return false;
    }

    std::time_t t = std::time(nullptr);
    std::tm tm{};
    localtime_s(&tm, &t);
    meta << "record_type=calibration\n";
    meta << "created_local=" << std::put_time(&tm, "%Y-%m-%d %H:%M:%S") << '\n';
    meta << "subject=" << subjectEdit_.text().trimmed().toStdString() << '\n';
    meta << "calibration_mode=" << calibrationModeMetaValue(calibrationMode_) << '\n';
    meta << "point_count=" << calibrationPointCount() << '\n';
    meta << "recording_segments=1\n";
    meta << "recording_layout=single_calibration_folder\n";
    meta << "stability_csv=none\n";
    meta << "pre_task=none\n";
    meta << "pre_task_seconds=0\n";
    meta << "gap_seconds=" << kCalibrationGapSeconds << '\n';
    meta << "gap_shows_next_region=false\n";
    meta << "gap_display=blank\n";
    meta << "judge_delay_seconds=" << kCalibrationJudgeDelaySeconds << '\n';
    if (kLivePupilDetectionEnabled) {
      meta << "left_eye.pupil_detector=" << leftEye_.spec().pupilDetectorOnnxFileName << '\n';
      meta << "right_eye.pupil_detector=" << rightEye_.spec().pupilDetectorOnnxFileName << '\n';
      meta << "pupil_detector_type=xdc_eye_camera_specific_yolo26seg_mask_ellipse\n";
      meta << "pupil_detector_conf=" << kPupilConfThreshold << '\n';
      meta << "pupil_detector_max_pupils=1\n";
      meta << "pupil_roi_expansion_factor=" << kPupilRoiExpansionFactor << '\n';
      meta << "pupil_roi_patch_size=" << kPupilRoiSize << '\n';
      meta << "pupil_detection_phase=live_for_stability_and_after_all_calibration_points_for_mapping\n";
      meta << "stability_source=left_or_right_preview_frame_plus_same_eye_backend_history_frames\n";
      meta << "stability_pass_rule=any_active_eye_stable\n";
      meta << "stability_keyboard_override=" << (kCalibrationManualEnterSampling ? "enter_accepts_current_point" : "none")
           << '\n';
      meta << "sample_trigger=auto_yolo_stability_or_manual_enter\n";
      meta << "stability_frames=" << kPupilStabilityFrameCount << '\n';
      meta << "stability_previous_frames=" << kPupilPreviousFrameCount << '\n';
      meta << "stability_backend_history_fps=" << kPupilBackendHistoryFps << '\n';
      meta << "stability_input_transform=preview_frame_already_oriented\n";
      meta << "stability_roi_mode=current_frame_ellipse_bounding_rect_roi_applied_to_current_and_previous_frames\n";
    } else {
      meta << "pupil_detector=disabled\n";
      meta << "pupil_detector_type=manual_labeling_pending\n";
      meta << "stability_source=manual_enter_key\n";
      meta << "sample_trigger=manual_enter\n";
      meta << "mapping_generated=false\n";
    }
    meta << "eye_sample_frames=left_eye_right_eye_and_scene_saved_on_each_accepted_point_when_active\n";
    meta << "eye_sample_frame_source=latest_30fps_preprocessed_eye_preview\n";
    meta << "scene_annotated_frames=after_all_points_when_marker_detectable\n";
    meta << "point_marker_style=white_concentric_circle_red_center\n";
    meta << "point_marker_center_color=" << kCalibrationMarkerCenterColor << '\n';
    meta << "point_marker_outer_radius_scale=" << kCalibrationMarkerOuterRadiusScale << '\n';
    meta << "point_marker_cutout_radius_scale=" << kCalibrationMarkerCutoutRadiusScale << '\n';
    meta << "point_marker_inner_radius_min_scale=" << kCalibrationMarkerInnerBaseScale << '\n';
    meta << "point_marker_inner_radius_max_scale=" << kCalibrationMarkerInnerBaseScale << '\n';
    meta << "point_marker_outer_to_cutout_radius_ratio="
         << kCalibrationMarkerOuterRadiusScale / kCalibrationMarkerCutoutRadiusScale << '\n';
    meta << "point_marker_outer_to_dot_radius_ratio="
         << kCalibrationMarkerOuterRadiusScale / kCalibrationMarkerInnerBaseScale << '\n';
    if (kLivePupilDetectionEnabled) {
      meta << "preview_overlay=left_right_pupil_ellipse_and_scene_gaze\n";
      meta << "stability_diff_threshold=" << kPupilStableDiffThreshold << '\n';
      meta << "stable_seconds=" << kCalibrationStableSeconds << '\n';
    } else {
      meta << "preview_overlay=none\n";
    }
    meta << "dominant_eye=" << dominantEyeMetaValue(dominantEye_.load()) << '\n';
    meta << "stability_active_eye=" << dominantEyeMetaValue(dominantEye_.load()) << '\n';
    writeCameraMeta(meta, "scene", scene_);
    writeCameraMeta(meta, "left_eye", leftEye_);
    writeCameraMeta(meta, "right_eye", rightEye_);
    meta << "calibration_order=";
    for (size_t i = 0; i < calibrationOrder_.size(); ++i) {
      if (i > 0) {
        meta << ',';
      }
      meta << calibrationOrder_[i];
    }
    meta << '\n';
    meta << "calibration_outer_edge_gap=" << kCalibrationOuterEdgeGap << '\n';
    meta << "calibration_outer_point_center_logic=edge_gap_plus_marker_outer_radius\n";
    meta << "calibration_order_randomized=true\n";
    meta << "scene_marker_type=concentric_circle\n";
    meta << "scene_marker_detection_phase=after_all_calibration_points\n";
    meta << "scene_marker_detector=opencv_contour_concentric_circle\n";
    meta << "mapping_model=cxcy2uv_quadratic\n";
    meta << "mapping_features=1,cx,cy,cx2,cy2\n";
    return prepareNinePointOutputs();
  }

  void openCalibrationSetupDialog() {
    if (recording_) {
      QMessageBox::information(this, "Recording", "Stop recording before calibration.");
      return;
    }
    if (demoMode_) {
      QMessageBox::information(this, "Demo mode", "Calibration is disabled in demo mode.");
      return;
    }
    if (!canCalibrate()) {
      QMessageBox::information(this, "Calibration", "Calibration requires Scene plus one 640x480 eye capture channel.");
      updateActionButtons();
      return;
    }

    QDialog displayDialog(this);
    displayDialog.setWindowTitle("Calibration Display");
    displayDialog.setWindowFlags(Qt::Window | Qt::WindowTitleHint | Qt::WindowSystemMenuHint |
                                 Qt::WindowCloseButtonHint);
    displayDialog.setModal(true);
    displayDialog.setWindowModality(Qt::ApplicationModal);
    displayDialog.setMinimumSize(420, 170);
    auto *displayLayout = new QVBoxLayout(&displayDialog);
    displayLayout->setContentsMargins(28, 24, 28, 24);
    displayLayout->setSpacing(18);
    auto *displayLabel = new QLabel("将当前窗口拖动到目标显示器", &displayDialog);
    displayLabel->setAlignment(Qt::AlignCenter);
    auto *confirmDisplayButton = new QPushButton("确认", &displayDialog);
    confirmDisplayButton->setMinimumHeight(40);
    displayLayout->addStretch(1);
    displayLayout->addWidget(displayLabel);
    displayLayout->addWidget(confirmDisplayButton);
    displayLayout->addStretch(1);

    QScreen *targetScreen = nullptr;
    QObject::connect(confirmDisplayButton, &QPushButton::clicked, &displayDialog, [&] {
      targetScreen = displayDialog.screen() != nullptr ? displayDialog.screen() : QApplication::primaryScreen();
      displayDialog.accept();
    });
    if (displayDialog.exec() != QDialog::Accepted) {
      return;
    }
    if (targetScreen == nullptr) {
      targetScreen = QApplication::primaryScreen();
    }

    QDialog dialog(this);
    dialog.setWindowTitle("Calibration");
    dialog.setWindowFlags(Qt::Window | Qt::WindowTitleHint | Qt::WindowSystemMenuHint |
                          Qt::WindowMinimizeButtonHint | Qt::WindowMaximizeButtonHint |
                          Qt::WindowCloseButtonHint);
    dialog.setModal(true);
    dialog.setWindowModality(Qt::ApplicationModal);
    dialog.setMinimumSize(960, 560);
    QScreen *initialScreen = targetScreen != nullptr ? targetScreen : QApplication::primaryScreen();
    if (initialScreen != nullptr) {
      dialog.setGeometry(initialScreen->geometry());
    } else {
      dialog.resize(1280, 720);
    }

    dialog.setStyleSheet(dialog.styleSheet() + R"(
      QWidget#calibrationSetupPanel {
        background-color: #383838;
        border: 1px solid rgba(240, 240, 240, 120);
        border-radius: 8px;
      }
      QLabel#calibrationSetupTitle {
        font-size: 26px;
        font-weight: 700;
      }
      QLabel#calibrationSetupValue {
        font-size: 22px;
        font-weight: 600;
      }
      QLabel#calibrationSetupTick {
        color: #d8d8d8;
      }
    )");

    auto *rootLayout = new QVBoxLayout(&dialog);
    rootLayout->setContentsMargins(48, 36, 48, 36);
    rootLayout->setSpacing(22);
    auto *contentLayout = new QHBoxLayout();
    contentLayout->setSpacing(28);
    rootLayout->addLayout(contentLayout, 1);

    auto makeTickRow = [](QWidget *parent, const std::array<QString, 3> &labels) {
      auto *row = new QWidget(parent);
      auto *layout = new QHBoxLayout(row);
      layout->setContentsMargins(0, 0, 0, 0);
      layout->setSpacing(0);
      for (const QString &text : labels) {
        auto *label = new QLabel(text, row);
        label->setObjectName("calibrationSetupTick");
        label->setAlignment(Qt::AlignCenter);
        layout->addWidget(label, 1);
      }
      return row;
    };

    auto makePanel = [](QWidget *parent, const QString &titleText, QLabel **valueLabel, QSlider **slider,
                        CalibrationMarkerPreview **preview) {
      auto *panel = new QWidget(parent);
      panel->setObjectName("calibrationSetupPanel");
      panel->setAttribute(Qt::WA_StyledBackground, true);
      auto *layout = new QVBoxLayout(panel);
      layout->setContentsMargins(34, 30, 34, 34);
      layout->setSpacing(16);
      auto *title = new QLabel(titleText, panel);
      title->setObjectName("calibrationSetupTitle");
      title->setAlignment(Qt::AlignCenter);
      *valueLabel = new QLabel(panel);
      (*valueLabel)->setObjectName("calibrationSetupValue");
      (*valueLabel)->setAlignment(Qt::AlignCenter);
      *slider = new QSlider(Qt::Horizontal, panel);
      (*slider)->setRange(0, 2);
      (*slider)->setSingleStep(1);
      (*slider)->setPageStep(1);
      (*slider)->setTickInterval(1);
      (*slider)->setTickPosition(QSlider::TicksBelow);
      *preview = new CalibrationMarkerPreview(panel);
      layout->addWidget(title);
      layout->addSpacing(6);
      layout->addWidget(*valueLabel);
      layout->addWidget(*slider);
      return std::pair<QWidget *, QVBoxLayout *>(panel, layout);
    };

    QLabel *pointValueLabel = nullptr;
    QSlider *pointSlider = nullptr;
    CalibrationMarkerPreview *pointPreview = nullptr;
    auto pointPanel = makePanel(&dialog, "Point Grid", &pointValueLabel, &pointSlider, &pointPreview);
    pointPanel.second->addWidget(makeTickRow(pointPanel.first, {QString("5"), QString("9"), QString("16")}));
    pointPanel.second->addSpacing(22);
    pointPanel.second->addWidget(pointPreview, 1);

    QLabel *sizeValueLabel = nullptr;
    QSlider *sizeSlider = nullptr;
    CalibrationMarkerPreview *sizePreview = nullptr;
    auto sizePanel = makePanel(&dialog, "Point Size", &sizeValueLabel, &sizeSlider, &sizePreview);
    sizePanel.second->addWidget(makeTickRow(sizePanel.first, {QString("60%"), QString("80%"), QString("100%")}));
    sizePanel.second->addSpacing(22);
    sizePanel.second->addWidget(sizePreview, 1);

    pointPreview->setPreviewMode(CalibrationMarkerPreview::PreviewMode::PointGrid);
    sizePreview->setPreviewMode(CalibrationMarkerPreview::PreviewMode::TrueSizeMarker);
    contentLayout->addWidget(pointPanel.first, 1);
    contentLayout->addWidget(sizePanel.first, 1);

    auto *startButton = new QPushButton("Start", &dialog);
    startButton->setMinimumSize(220, 44);
    auto *footerLayout = new QHBoxLayout();
    footerLayout->setContentsMargins(0, 0, 0, 0);
    footerLayout->addStretch(1);
    footerLayout->addWidget(startButton);
    footerLayout->addStretch(1);
    rootLayout->addLayout(footerLayout);

    auto pointCountForSlider = [](int value) {
      if (value <= 0) {
        return kFiveCalibrationPointCount;
      }
      if (value >= 2) {
        return kSixteenCalibrationPointCount;
      }
      return kNineCalibrationPointCount;
    };
    auto scaleForSlider = [](int value) {
      if (value <= 0) {
        return kCalibrationMarkerMinScale;
      }
      if (value >= 2) {
        return kCalibrationMarkerMaxScale;
      }
      return 0.80;
    };
    switch (calibrationMode_) {
    case CalibrationMode::FivePointCxCyToUv:
      pointSlider->setValue(0);
      break;
    case CalibrationMode::SixteenPoint:
      pointSlider->setValue(2);
      break;
    case CalibrationMode::NinePoint:
    default:
      pointSlider->setValue(1);
      break;
    }
    double initialMarkerScale = clampedCalibrationMarkerScale(calibrationMarkerScale_);
    sizeSlider->setValue(initialMarkerScale < 0.70 ? 0 : (initialMarkerScale < 0.90 ? 1 : 2));

    auto updatePreview = [&] {
      int pointCount = pointCountForSlider(pointSlider->value());
      double scale = scaleForSlider(sizeSlider->value());
      QScreen *currentScreen = dialog.screen() != nullptr ? dialog.screen() : initialScreen;
      QSize surfaceSize = currentScreen != nullptr ? currentScreen->geometry().size() : QSize(1920, 1080);
      pointPreview->setSurfaceSize(surfaceSize);
      sizePreview->setSurfaceSize(surfaceSize);
      pointPreview->setPointCount(pointCount);
      sizePreview->setPointCount(pointCount);
      pointPreview->setMarkerScale(scale);
      sizePreview->setMarkerScale(scale);
      pointValueLabel->setText(QString("%1 points").arg(pointCount));
      sizeValueLabel->setText(QString("%1%").arg(static_cast<int>(std::round(scale * 100.0))));
    };

    QObject::connect(pointSlider, &QSlider::valueChanged, &dialog, [&](int) { updatePreview(); });
    QObject::connect(sizeSlider, &QSlider::valueChanged, &dialog, [&](int) { updatePreview(); });
    dialog.winId();
    if (dialog.windowHandle() != nullptr) {
      QObject::connect(dialog.windowHandle(), &QWindow::screenChanged, &dialog,
                       [&](QScreen *) { updatePreview(); });
    }
    updatePreview();

    CalibrationMode selectedMode = calibrationMode_;
    QObject::connect(startButton, &QPushButton::clicked, &dialog, [&] {
      calibrationMarkerScale_ = scaleForSlider(sizeSlider->value());
      int pointCount = pointCountForSlider(pointSlider->value());
      if (pointCount == kFiveCalibrationPointCount) {
        selectedMode = CalibrationMode::FivePointCxCyToUv;
      } else if (pointCount == kSixteenCalibrationPointCount) {
        selectedMode = CalibrationMode::SixteenPoint;
      } else {
        selectedMode = CalibrationMode::NinePoint;
      }
      dialog.accept();
    });

    dialog.showFullScreen();
    if (dialog.exec() == QDialog::Accepted) {
      enterCalibrationMode(targetScreen, calibrationMarkerScale_, selectedMode);
    }
  }

  void enterCalibrationMode(QScreen *targetScreen, double markerScale, CalibrationMode mode) {
    if (recording_) {
      QMessageBox::information(this, "Recording", "Stop recording before calibration.");
      return;
    }
    if (demoMode_) {
      QMessageBox::information(this, "Demo mode", "Calibration is disabled in demo mode.");
      return;
    }
    if (!canCalibrate()) {
      QMessageBox::information(this, "Calibration", "Calibration requires Scene plus at least one eye capture channel.");
      updateActionButtons();
      return;
    }

    calibrationMode_ = mode;
    calibrationOrder_ = shuffledCalibrationOrder();
    if (!prepareCalibrationOutput()) {
      return;
    }
    if (!startCalibrationRecording()) {
      calibrationOutputDir_.clear();
      return;
    }

    calibrationActive_ = true;
    recording_ = true;
    recordStart_ = nowSeconds();
    calibrationState_ = CalibrationState::Gap;
    calibrationIndex_ = -1;
    calibrationStateStart_ = nowSeconds();
    calibrationJudgingStarted_ = false;
    resetPupilStability();
    setModeControlsEnabled(false);
    updateRecordButtonText();
    updateActionButtons();
    calibrationWindow_.setMarkerScale(markerScale);
    calibrationWindow_.beginCalibration(targetScreen);
    showNextCalibrationPoint();
  }

  void stopCalibration(bool closeWindow) {
    if (!calibrationActive_) {
      if (closeWindow) {
        calibrationWindow_.suppressExitCallback(true);
        calibrationWindow_.close();
        calibrationWindow_.suppressExitCallback(false);
      }
      return;
    }

    calibrationActive_ = false;
    calibrationState_ = CalibrationState::Idle;
    calibrationStatus_.clear();
    calibrationJudgingStarted_ = false;
    resetPupilStability();
    stopCalibrationRecording();
    recording_ = false;
    setModeControlsEnabled(true);
    updateRecordButtonText();
    updateActionButtons();
    calibrationOutputDir_.clear();
    if (closeWindow) {
      calibrationWindow_.suppressExitCallback(true);
      calibrationWindow_.close();
      calibrationWindow_.suppressExitCallback(false);
    }
    statusBar()->showMessage("Calibration stopped.");
  }

  void showNextCalibrationPoint() {
    ++calibrationIndex_;
    if (calibrationIndex_ >= static_cast<int>(calibrationOrder_.size())) {
      finishCalibration();
      return;
    }

    calibrationState_ = CalibrationState::Point;
    calibrationStateStart_ = nowSeconds();
    lastEyeDiff_ = 0.0;
    lastEyeMaxDiff_ = 0.0;
    lastEyeStableSeconds_ = 0.0;
    calibrationJudgingStarted_ = false;
    resetPupilStability();
    int region = calibrationOrder_[static_cast<size_t>(calibrationIndex_)];
    calibrationWindow_.showFivePointCalibrationPoint(region, calibrationPointNormalized(region));
    calibrationStatus_ = QString("%1 calibration %2/%3, region %4")
                             .arg(calibrationModeLabel())
                             .arg(calibrationIndex_ + 1)
                             .arg(calibrationPointCount())
                             .arg(region);
  }

  static bool calibrationStabilityPassed(const EyeStabilityDetector::Result &result) {
    return result.stable && stabilityPupilDetected(result) && stabilityPreviewAvailable(result);
  }

  bool pickStableCalibrationResult(const EyeStabilityDetector::Result &leftResult,
                                   const EyeStabilityDetector::Result &rightResult, DominantEye *acceptedEye,
                                   EyeStabilityDetector::Result *acceptedResult) const {
    if (acceptedEye == nullptr || acceptedResult == nullptr) {
      return false;
    }

    bool leftPassed = leftPupilDetectorRunning_ && calibrationStabilityPassed(leftResult);
    bool rightPassed = rightPupilDetectorRunning_ && calibrationStabilityPassed(rightResult);
    DominantEye preferred = dominantEye_.load();
    if (preferred == DominantEye::Left && leftPassed) {
      *acceptedEye = DominantEye::Left;
      *acceptedResult = leftResult;
      return true;
    }
    if (preferred == DominantEye::Right && rightPassed) {
      *acceptedEye = DominantEye::Right;
      *acceptedResult = rightResult;
      return true;
    }
    if (leftPassed) {
      *acceptedEye = DominantEye::Left;
      *acceptedResult = leftResult;
      return true;
    }
    if (rightPassed) {
      *acceptedEye = DominantEye::Right;
      *acceptedResult = rightResult;
      return true;
    }
    return false;
  }

  static QString calibrationEyeGateSummary(const QString &label, bool detectorRunning,
                                           const EyeStabilityDetector::Result &result) {
    if (!detectorRunning) {
      return label + ":off";
    }
    if (!result.valid) {
      return label + ":detecting";
    }
    QString state = result.stable ? "pass" : (result.dataQualityOk ? "gate" : "warming");
    return QString("%1:%2 max %3 stable %4s frames %5")
        .arg(label, state)
        .arg(result.diffMaxNorm, 0, 'f', 4)
        .arg(result.stableSeconds, 0, 'f', 2)
        .arg(result.windowFrames);
  }

  void completeCalibrationPoint(DominantEye acceptedEye, const EyeStabilityDetector::Result &stability,
                                const EyeStabilityDetector::Result &leftStability,
                                const EyeStabilityDetector::Result &rightStability,
                                const Snapshot &sceneSnap, const Snapshot &leftEyeSnap,
                                const Snapshot &rightEyeSnap) {
    QString error;
    if (!saveNinePointStableSample(acceptedEye, stability, leftStability, rightStability, sceneSnap, leftEyeSnap,
                                   rightEyeSnap, &error)) {
      stopCalibration(false);
      QMessageBox::critical(this, calibrationModeLabel() + " calibration", "Could not cache stable sample:\n" + error);
      return;
    }
    writeNinePointSamplesCsv();
    if (calibrationIndex_ + 1 >= static_cast<int>(calibrationOrder_.size())) {
      finishCalibration();
    } else {
      calibrationState_ = CalibrationState::Gap;
      calibrationStateStart_ = nowSeconds();
      calibrationJudgingStarted_ = false;
      resetPupilStability();
      calibrationWindow_.showGap(-1);
      calibrationStatus_ = QString("%1 rest before point %2/%3")
                               .arg(calibrationModeLabel())
                               .arg(calibrationIndex_ + 2)
                               .arg(calibrationPointCount());
    }
  }

  void finishCalibration() {
    bool manualSamplingMode = !kLivePupilDetectionEnabled;
    QString mappingError;
    calibrationActive_ = false;
    calibrationState_ = CalibrationState::Idle;
    calibrationJudgingStarted_ = false;
    resetPupilStability();
    stopCalibrationRecording();
    recording_ = false;
    setModeControlsEnabled(true);
    updateRecordButtonText();
    updateActionButtons();
    calibrationWindow_.suppressExitCallback(true);
    calibrationWindow_.close();
    calibrationWindow_.suppressExitCallback(false);
    calibrationStatus_.clear();

    if (manualSamplingMode) {
      statusBar()->showMessage(QString("Resolving %1 scene-marker annotations...").arg(calibrationModeLabel()));
      QApplication::processEvents();
      bool annotationsReady = resolveNinePointTargetsFromSceneFrames(&mappingError);
      if (annotationsReady) {
        statusBar()->showMessage(
            "Manual calibration samples saved with scene annotations. Label the eye images before training a new YOLO model.");
      } else {
        QMessageBox::warning(this, calibrationModeLabel() + " calibration",
                             "Manual samples were saved, but scene annotation failed:\n" + mappingError);
        statusBar()->showMessage("Manual calibration samples saved, but scene annotation failed.");
      }
      calibrationOutputDir_.clear();
      return;
    }

    bool mappingReady = false;
    statusBar()->showMessage(QString("Resolving %1 circle-marker targets...").arg(calibrationModeLabel()));
    QApplication::processEvents();
    mappingReady = fitNinePointCxCyToUvMappings(&mappingError);

    if (mappingReady) {
      QStringList parts;
      if (leftEyePreviewEnabled_) {
        parts.push_back(QString("L mean %1 px max %2 px")
                            .arg(leftEyeMapping_.meanErrorPx, 0, 'f', 2)
                            .arg(leftEyeMapping_.maxErrorPx, 0, 'f', 2));
      }
      if (rightEyePreviewEnabled_) {
        parts.push_back(QString("R mean %1 px max %2 px")
                            .arg(rightEyeMapping_.meanErrorPx, 0, 'f', 2)
                            .arg(rightEyeMapping_.maxErrorPx, 0, 'f', 2));
      }
      QString suffix = mappingError.isEmpty() ? QString() : ("; " + mappingError);
      statusBar()->showMessage(QString("%1 gaze preview enabled. %2%3")
                                   .arg(calibrationModeLabel(), parts.join("; "), suffix));
    } else {
      ninePointPreviewEnabled_ = false;
      QMessageBox::warning(this, calibrationModeLabel() + " calibration",
                           "Calibration recording completed, but mapping failed:\n" + mappingError);
      statusBar()->showMessage(calibrationModeLabel() + " calibration completed without preview mapping.");
    }
    calibrationOutputDir_.clear();
  }

  void refreshCalibration(const Snapshot &sceneSnap, const Snapshot &leftEyeSnap, const Snapshot &rightEyeSnap) {
    if (!calibrationActive_) {
      return;
    }

    double elapsed = nowSeconds() - calibrationStateStart_;
    switch (calibrationState_) {
    case CalibrationState::Point: {
      if (elapsed >= kCalibrationJudgeDelaySeconds) {
        if (!calibrationJudgingStarted_) {
          calibrationJudgingStarted_ = true;
          resetPupilStability();
          lastEyeDiff_ = 0.0;
          lastEyeMaxDiff_ = 0.0;
          lastEyeStableSeconds_ = 0.0;
        }
      }

      EyeStabilityDetector::Result leftResult =
          leftPupilDetectorRunning_ ? leftPupilDetector_.result() : EyeStabilityDetector::Result{};
      EyeStabilityDetector::Result rightResult =
          rightPupilDetectorRunning_ ? rightPupilDetector_.result() : EyeStabilityDetector::Result{};
      DominantEye acceptedEye = DominantEye::None;
      EyeStabilityDetector::Result acceptedResult;
      bool hasStableEye = pickStableCalibrationResult(leftResult, rightResult, &acceptedEye, &acceptedResult);
      if (hasStableEye) {
        lastEyeDiff_ = acceptedResult.diffMeanNorm;
        lastEyeMaxDiff_ = acceptedResult.diffMaxNorm;
        lastEyeStableSeconds_ = acceptedResult.stableSeconds;
      }
      bool pointCanFinish = calibrationWindow_.pointVisible() && calibrationJudgingStarted_;
      if (pointCanFinish && hasStableEye) {
        completeCalibrationPoint(acceptedEye, acceptedResult, leftResult, rightResult, sceneSnap, leftEyeSnap,
                                 rightEyeSnap);
      } else {
        QStringList parts;
        parts << calibrationEyeGateSummary("L", leftPupilDetectorRunning_, leftResult);
        parts << calibrationEyeGateSummary("R", rightPupilDetectorRunning_, rightResult);
        QString manualHint = kCalibrationManualEnterSampling ? ", Enter override" : "";
        calibrationStatus_ = QString("%1 %2/%3, wait %4s, any-eye gate, %5%6")
                                 .arg(calibrationModeLabel())
                                 .arg(calibrationIndex_ + 1)
                                 .arg(calibrationPointCount())
                                 .arg(std::max(0.0, kCalibrationJudgeDelaySeconds - elapsed), 0, 'f', 2)
                                 .arg(parts.join("; "), manualHint);
      }
      break;
    }
    case CalibrationState::Gap:
      if (elapsed >= kCalibrationGapSeconds) {
        showNextCalibrationPoint();
      } else {
        calibrationStatus_ =
            QString("%1 rest before point %2/%3, %4s")
                .arg(calibrationModeLabel())
                .arg(calibrationIndex_ + 2)
                .arg(calibrationPointCount())
                .arg(std::max(0.0, kCalibrationGapSeconds - elapsed), 0, 'f', 1);
      }
      break;
    case CalibrationState::Idle:
      break;
    }
  }

  enum class CalibrationState {
    Idle,
    Gap,
    Point
  };

  UvcCameraWorker scene_;
  UvcCameraWorker leftEye_;
  UvcCameraWorker rightEye_;
  CameraPanel scenePanel_;
  CameraPanel leftEyePanel_;
  CameraPanel rightEyePanel_;
  CalibrationWindow calibrationWindow_;
  QTimer timer_;
  QWidget *rootWidget_ = nullptr;
  QLabel subjectLabel_;
  QLabel saveDirLabel_;
  QLabel hardwareKitLabel_;
  QLineEdit subjectEdit_;
  QPushButton saveDirButton_;
  QComboBox hardwareKitCombo_;
  QComboBox sceneModeCombo_;
  QComboBox leftEyeDeviceCombo_;
  QComboBox rightEyeDeviceCombo_;
  QComboBox dominantEyeCombo_;
  QPushButton reconnectButton_;
  QPushButton swapDevicesButton_;
  QPushButton calibrateButton_;
  QPushButton recordButton_;
  EyeStabilityDetector eyeStability_;
  EyeStabilityDetector leftPupilDetector_;
  EyeStabilityDetector rightPupilDetector_;
  std::mt19937 random_{std::random_device{}()};
  std::vector<UvcDeviceInfo> allDetectedDevices_;
  UvcDeviceInfo sceneDevice_;
  std::vector<UvcDeviceInfo> eyeDevices_;
  etcap::HardwareKit activeKit_ = etcap::HardwareKit::Unknown;
  QString selectedKitKey_{"auto"};
  std::vector<int> calibrationOrder_;
  std::vector<FivePointSample> fivePointSamples_;
  std::vector<NinePointSample> ninePointSamples_;
  std::filesystem::path calibrationOutputDir_;
  std::filesystem::path sessionDir_;
  std::filesystem::path calibrationFramesDir_;
  std::filesystem::path fivePointPairsDir_;
  CxCyToUvQuadraticMapping fivePointMapping_;
  CxCyToUvQuadraticMapping ninePointMapping_;
  CxCyToUvQuadraticMapping leftEyeMapping_;
  CxCyToUvQuadraticMapping rightEyeMapping_;
  CircleMarkerDetector circleMarkerDetector_;
  CalibrationState calibrationState_ = CalibrationState::Idle;
  CalibrationMode calibrationMode_ = CalibrationMode::NinePoint;
  QString saveDirPath_;
  QString calibrationStatus_;
  QString pupilDetectorError_;
  bool demoMode_ = false;
  bool recording_ = false;
  bool calibrationActive_ = false;
  bool calibrationJudgingStarted_ = false;
  bool updatingModeControls_ = false;
  bool modeControlsEnabled_ = true;
  bool previewActive_ = false;
  bool shutdownStarted_ = false;
  bool recordButtonHover_ = false;
  bool pupilDetectorRunning_ = false;
  bool leftPupilDetectorRunning_ = false;
  bool rightPupilDetectorRunning_ = false;
  bool fivePointPreviewEnabled_ = false;
  bool ninePointPreviewEnabled_ = false;
  bool leftEyePreviewEnabled_ = false;
  bool rightEyePreviewEnabled_ = false;
  std::atomic<DominantEye> dominantEye_{DominantEye::None};
  mutable std::mutex stabilityHistoryMutex_;
  std::deque<Snapshot> leftStabilityBackendHistory_;
  std::deque<Snapshot> rightStabilityBackendHistory_;
  double recordStart_ = 0.0;
  double calibrationStateStart_ = 0.0;
  double calibrationMarkerScale_ = 1.0;
  double lastLeftStabilityHistorySeconds_ = 0.0;
  double lastRightStabilityHistorySeconds_ = 0.0;
  double lastEyeDiff_ = 0.0;
  double lastEyeMaxDiff_ = 0.0;
  double lastEyeStableSeconds_ = 0.0;
  double appliedStyleScale_ = 0.0;
  int calibrationIndex_ = -1;
};

} // namespace

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  app.setApplicationName("XDCLAB CAP");
  std::filesystem::path fontPath = findRuntimeAsset("JetBrainsMono-Regular.ttf");
  if (!fontPath.empty()) {
    QFontDatabase::addApplicationFont(QString::fromStdWString(fontPath.wstring()));
  }
  QFont appFont("JetBrains Mono");
  appFont.setPixelSize(24);
  app.setFont(appFont);
  app.setStyleSheet(responsiveApplicationStyleSheet(1.0));

  bool demoMode = false;
  for (int i = 1; i < argc; ++i) {
    if (std::string(argv[i]) == "--demo") {
      demoMode = true;
    }
  }

  MainWindow window(demoMode);
  window.showMaximized();
  return app.exec();
}
