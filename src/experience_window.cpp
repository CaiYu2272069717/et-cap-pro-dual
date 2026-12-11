#include "experience_window.h"

#include "app_logger.h"
#include "application_license.h"
#include "async_recorder.hpp"
#include "calibration_preparation_dialog.h"
#include "calibration_report.h"
#include "calibration_models.h"
#include "calibration_target_window.h"
#include "calibration_targets.h"
#include "camera_backend.hpp"
#include "camera_capture.h"
#include "camera_driver_manager.h"
#include "camera_driver_policy.h"
#include "camera_error_policy.h"
#include "camera_recovery_frame_gate.h"
#include "camera_selection_policy.h"
#include "camera_operation_gate.h"
#include "dialog_theme.h"
#include "et_qt_overlay.h"
#include "organic_gaze_overlay.h"
#include "eye_channel_auto_assignment.h"
#include "native_camera_recovery_client.h"
#include "near_eye_detection_status.h"
#include "near_eye_preview_processor.h"
#include "near_eye_preview_sync.h"
#include "pupil_labs_binocular_pipeline.h"
#include "recording_analysis_writer.h"
#include "recording_artifacts.h"
#include "recording_packager.h"
#include "recording_playback_data.h"
#include "recording_playback_window.h"
#include "recording_session_path.h"
#include "scene_gaze_export.h"
#include "screen_target_detection_gate.h"
#include "session_completion_dialog.h"
#include "window_chrome.h"

#include <QtCore/QDateTime>
#include <QtCore/QByteArray>
#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QEvent>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QLoggingCategory>
#include <QtCore/QPointer>
#include <QtCore/QProcess>
#include <QtCore/QSet>
#include <QtCore/QStandardPaths>
#include <QtCore/QSettings>
#include <QtCore/QStringList>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtGui/QCloseEvent>
#include <QtGui/QCursor>
#include <QtGui/QDesktopServices>
#include <QtGui/QDragEnterEvent>
#include <QtGui/QDragLeaveEvent>
#include <QtGui/QDragMoveEvent>
#include <QtGui/QDropEvent>
#include <QtGui/QGuiApplication>
#include <QtGui/QFontMetrics>
#include <QtGui/QImage>
#include <QtGui/QGradient>
#include <QtGui/QKeyEvent>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QResizeEvent>
#include <QtGui/QShowEvent>
#include <QtCore/QMimeData>
#include <QtSvg/QSvgRenderer>
#include <QtWidgets/QApplication>
#include <QtWidgets/QColorDialog>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDialog>
#include <QtWidgets/QGraphicsDropShadowEffect>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QMenu>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <exception>
#include <filesystem>
#include <functional>
#include <future>
#include <limits>
#include <memory>
#include <mutex>
#include <numeric>
#include <optional>
#include <random>
#include <thread>
#include <utility>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cfgmgr32.h>
#include <setupapi.h>
#endif

namespace etcap {

bool pupilLabsBinocularResultReady(bool binocularMode,
                                   const NearEyePreviewResult &result, int eyeId) {
  return binocularMode && eyeId >= 0 && eyeId <= 1 && result.frame.hasFrame &&
         std::isfinite(result.frame.steadySeconds);
}

bool binocularObservationPairMatchesLeftFrame(
    const PupilLabsGazeUpdate &update, const NearEyePreviewFrame &frame) {
  if (update.match.observations.size() != 2 || !frame.hasFrame ||
      !std::isfinite(frame.steadySeconds)) {
    return false;
  }
  bool foundEye0 = false;
  bool leftMatches = false;
  for (const BinocularEyeObservation &observation : update.match.observations) {
    if (observation.eyeId == 0) {
      foundEye0 = true;
    } else if (observation.eyeId == 1) {
      leftMatches = observation.sequence == static_cast<std::int64_t>(frame.sequence) &&
                    std::isfinite(observation.timestampSeconds) &&
                    observation.timestampSeconds == frame.steadySeconds;
    }
  }
  return foundEye0 && leftMatches;
}

bool pupilLabsBinocularUpdateMatchesLeftFrame(
    const PupilLabsGazeUpdate &update, const NearEyePreviewFrame &frame) {
  return update.kind == PupilLabsGazeUpdateKind::Binocular &&
         binocularObservationPairMatchesLeftFrame(update, frame);
}

NearEyePreviewResult demoNearEyePreviewResult(
    const PlaybackTrackingSample &tracking, const QImage &previewImage) {
  NearEyePreviewResult result;
  result.frame.sequence = tracking.eyeSequence;
  result.frame.steadySeconds = tracking.eyeSteadySeconds;
  result.frame.width = previewImage.width();
  result.frame.height = previewImage.height();
  result.frame.hasFrame = tracking.valid && !previewImage.isNull();
  result.orientedFrame = previewImage;
  result.pupil.valid = tracking.pupilValid;
  result.pupil.cx = tracking.pupilEllipse.cxPx;
  result.pupil.cy = tracking.pupilEllipse.cyPx;
  result.pupil.majorRadius = tracking.pupilEllipse.majorRadiusPx;
  result.pupil.minorRadius = tracking.pupilEllipse.minorRadiusPx;
  result.pupil.thetaRadians = tracking.pupilEllipse.thetaRadians;
  result.pupilRoi = tracking.pupilRoi;
  result.eyeModel = tracking.eyeModel;
  result.pupilDetected = tracking.pupilDetected;
  result.eyeModelValid = tracking.eyeModelValid;
  result.error = QStringLiteral("DEMO MODE");
  return result;
}

bool recordingMappingRequired(bool demoMode, bool hasActiveMapping) noexcept {
  return !demoMode && !hasActiveMapping;
}

bool periodicDriverScanAllowed(
    bool active, bool demoMode, bool cameraConfigurationLocked) noexcept {
  return active && !demoMode && !cameraConfigurationLocked;
}

} // namespace etcap

namespace {

Q_LOGGING_CATEGORY(kAppLog, "app")

constexpr qreal kCanvasWidth = 1152.0;
constexpr qreal kCanvasHeight = 700.0;
constexpr qreal kControlButtonCenterInset = 37.0;
constexpr int kRefreshIntervalMs = 1000 / 30;
constexpr int kDriverDeviceScanIntervalMs = 2000;
constexpr int kDriverGuidanceRefreshDelayMs = 1200;
constexpr int kPanelFadeDurationMs = 180;
constexpr int kTransientNotificationDurationMs = 5000;
constexpr int kStickyActionFeedbackDurationMs = 6000;
constexpr int kNativeRecoveryFrameTimeoutMs = 16000;
constexpr int kNativeRecoveryNoticeMs = 16000;
constexpr qsizetype kMaxNativeRecoveryTargets = 8;
constexpr int kApplicationLicensePollIntervalMs = 1000;
constexpr int kEyePreviewScaleMinPercent = 60;
constexpr int kEyePreviewScaleMaxPercent = 150;
constexpr qreal kDevicePanelSeparatorWidth = 1.0;
constexpr std::array<int, 4> kDevicePanelSeparatorOffsets = {91, 130, 169, 208};
constexpr auto kSettingsOrganization = "XDCLAB";
constexpr auto kSettingsApplication = "CAP";
constexpr auto kDeveloperModeSetting = "developer/mode";
constexpr auto kGazeColorSetting = "display/gazeColor";
constexpr auto kShowGazeSetting = "display/showGaze";
constexpr auto kShowEyePreviewSetting = "display/showEyePreview";
constexpr auto kShowEyeOverlaySetting = "display/showEyeOverlay";
constexpr auto kRawRecordingAllowedSetting = "recording/rawRecordingAllowed";
constexpr auto kEyePreviewScaleSetting = "display/eyePreviewScalePercent";
constexpr auto kOverlayOpacitySetting = "display/overlayOpacity";
constexpr auto kOutputRootSetting = "recording/outputRoot";
constexpr std::array<QRgb, 5> kGazeColorPresets = {
    0xFFF5F8FFu, // Soft White (default)
    0xFFD4E137u, // Warm Lime Yellow
    0xFF2AE6F7u, // Cyan
    0xFFEE2631u, // Brand Red
    0xFF39D46Au, // Emerald Green
};
constexpr int kGazeColorCustomSwatchIndex = 5;
constexpr int kGazeColorSwatchCount = 6;
constexpr auto kBinocularModeSetting = "developer/binocularMode";
constexpr bool kDefaultBinocularMode = true;
constexpr auto kEyeChannelsSwappedSetting = "devices/eyeChannelsSwapped";
constexpr auto kSceneCameraSetting = "developer/sceneCamera";
constexpr auto kLeftEyeCameraSetting = "developer/leftEyeCamera";
constexpr auto kRightEyeCameraSetting = "developer/rightEyeCamera";
constexpr auto kSceneCameraProfileSetting = "developer/sceneCameraProfile";
constexpr auto kLeftEyeCameraProfileSetting = "developer/leftEyeCameraProfile";
constexpr auto kRightEyeCameraProfileSetting = "developer/rightEyeCameraProfile";
constexpr auto kCalibrationGateLogFileName = "XDCLAB-CAP-lite-calibration-gate.txt";
constexpr int kCalibrationJudgeDelayMs = 500;
constexpr int kCalibrationPointGapMs = 600;
constexpr double kFusionQuadraticLiveMaxPairDeltaSeconds = 0.100;
constexpr double kGeometryLiveMaxAgeSeconds = 0.500;

struct CameraDeviceRefreshResult {
  std::vector<etcap::CameraDriverDeviceInfo> driverDevices;
  std::vector<etcap::CameraDeviceInfo> cameraDevices;
  bool driverScanComplete = false;
  bool libuvcAccessBlocked = false;
  bool nativeDirectShow = false;
  QString nativeProbeError;
  QString error;
};

[[nodiscard]] QStringList usbInstanceOwnersForCapturePath(const std::string &rawPath) {
#ifdef Q_OS_WIN
  const QString path = QString::fromStdString(etcap::canonicalDirectShowDevicePath(rawPath));
  if (!path.startsWith(QStringLiteral("\\\\?\\usb#"))) {
    return {};
  }
  const std::wstring link = path.toStdWString();
  const HDEVINFO devices = SetupDiCreateDeviceInfoList(nullptr, nullptr);
  if (devices == INVALID_HANDLE_VALUE) {
    return {};
  }
  SP_DEVICE_INTERFACE_DATA interfaceData{};
  interfaceData.cbSize = sizeof(interfaceData);
  SP_DEVINFO_DATA device{};
  device.cbSize = sizeof(device);
  DWORD requiredSize = 0;
  // SetupAPI documents that devinfo is filled on ERROR_INSUFFICIENT_BUFFER
  // when only DevInst is requested, without parsing the symbolic link.
  const bool resolved =
      SetupDiOpenDeviceInterfaceW(devices, link.c_str(), 0, &interfaceData) &&
      !SetupDiGetDeviceInterfaceDetailW(devices, &interfaceData, nullptr, 0,
                                        &requiredSize, &device) &&
      GetLastError() == ERROR_INSUFFICIENT_BUFFER;
  QStringList owners;
  if (resolved && !(interfaceData.Flags & SPINT_REMOVED)) {
    const auto readId = [](DEVINST node) {
      wchar_t id[MAX_DEVICE_ID_LEN]{};
      return CM_Get_Device_IDW(node, id, MAX_DEVICE_ID_LEN, 0) == CR_SUCCESS
                 ? QString::fromWCharArray(id).toUpper()
                 : QString();
    };
    const QString id = readId(device.DevInst);
    if (id.startsWith(QStringLiteral("USB\\VID_"))) {
      owners.append(id);
      DEVINST parent{};
      if (id.section(QLatin1Char('\\'), 1, 1).contains(QStringLiteral("&MI_")) &&
          CM_Get_Parent(&parent, device.DevInst, 0) == CR_SUCCESS) {
        const QString parentId = readId(parent);
        // A composite USB parent has the same VID/PID as its video child.
        if (parentId.left(21) == id.left(21)) {
          owners.append(parentId);
        }
      }
    }
  }
  SetupDiDestroyDeviceInfoList(devices);
  return owners;
#else
  (void)rawPath;
  return {};
#endif
}

struct NearEyeProcessorStartupResult {
  std::uint64_t generation = 0;
  std::unique_ptr<etcap::NearEyePreviewProcessor> left;
  std::unique_ptr<etcap::NearEyePreviewProcessor> right;
  QString leftError;
  QString rightError;
};

[[nodiscard]] bool cameraDriversBlockLibuvc(
    const std::vector<etcap::CameraDriverDeviceInfo> &devices) {
  return std::any_of(devices.cbegin(), devices.cend(),
                     etcap::cameraDriverDeviceBlocksLibuvcAccess);
}

[[nodiscard]] bool isLiteNearEyeHardware(
    const etcap::CameraDriverDeviceInfo &device) noexcept {
  return (device.vid == 0x0C45 && device.pid == 0x6366) ||
         (device.vid == 0x0BDE && device.pid == 0x8076);
}

[[nodiscard]] QString liteNearEyeHardwareFingerprint(
    const std::vector<etcap::CameraDriverDeviceInfo> &devices) {
  QStringList keys;
  for (const etcap::CameraDriverDeviceInfo &device : devices) {
    if (isLiteNearEyeHardware(device)) {
      const QString key = etcap::cameraDriverDeviceKey(device);
      if (!key.isEmpty()) {
        keys.push_back(key);
      }
    }
  }
  keys.sort(Qt::CaseInsensitive);
  keys.removeDuplicates();
  return keys.join(QLatin1Char('|'));
}

[[nodiscard]] std::vector<etcap::CameraStreamProfile> knownLiteProfiles(
    const etcap::CameraDeviceInfo &device) {
  if (device.vid == 0x0C45 && device.pid == 0x6366) {
    return {{640, 480, 30, 30, false}, {320, 240, 120, 120, false}};
  }
  if ((device.vid == 0x10BB && device.pid == 0x2B08) ||
      (device.vid == 0x0EDC && device.pid == 0x2B10) ||
      (device.vid == 0x0BDE && device.pid == 0xB740)) {
    return {{1920, 1080, 30, 30, false}};
  }
  if (device.vid == 0x0BDE &&
      (device.pid == 0xC0A1 || device.pid == 0xC0A2 || device.pid == 0x8076)) {
    return {{640, 480, 24, 240, true}};
  }
  return {};
}

enum class BinocularMappingMethod {
  PupilLabsGeometry,
  CyclopeanQuadratic,
};

constexpr BinocularMappingMethod kDefaultBinocularMappingMethod =
    BinocularMappingMethod::CyclopeanQuadratic;

QString binocularMappingMethodName(BinocularMappingMethod method) {
  switch (method) {
  case BinocularMappingMethod::PupilLabsGeometry:
    return QStringLiteral("Pupil Labs 几何");
  case BinocularMappingMethod::CyclopeanQuadratic:
    return QStringLiteral("融合二次");
  }
  return QStringLiteral("Pupil Labs 几何");
}

QString calibrationLogBoolean(bool value) {
  return value ? QStringLiteral("yes") : QStringLiteral("no");
}

QString calibrationLogNumber(double value, int precision = 3) {
  return std::isfinite(value) ? QString::number(value, 'f', precision)
                              : QStringLiteral("NA");
}

QString pupilLabsUpdateKindName(etcap::PupilLabsGazeUpdateKind kind) {
  switch (kind) {
  case etcap::PupilLabsGazeUpdateKind::Binocular:
    return QStringLiteral("binocular");
  case etcap::PupilLabsGazeUpdateKind::MonocularFallback:
    return QStringLiteral("monocular_fallback");
  case etcap::PupilLabsGazeUpdateKind::Rejected:
    return QStringLiteral("rejected");
  }
  return QStringLiteral("rejected");
}

QString singleLocalXdcPath(const QMimeData *mimeData) {
  if (mimeData == nullptr || !mimeData->hasUrls()) {
    return {};
  }
  const QList<QUrl> urls = mimeData->urls();
  if (urls.size() != 1 || !urls.front().isLocalFile()) {
    return {};
  }
  const QFileInfo info(urls.front().toLocalFile());
  if (!info.exists() || !info.isFile() ||
      info.suffix().compare(QStringLiteral("xdc"), Qt::CaseInsensitive) != 0) {
    return {};
  }
  return info.canonicalFilePath();
}

QColor color(const char *value) {
  return QColor(QString::fromLatin1(value));
}

qreal clamp01(qreal value) {
  return std::clamp(value, 0.0, 1.0);
}

qreal easeOutCubic(qreal value) {
  value = 1.0 - clamp01(value);
  return 1.0 - value * value * value;
}

etcap::RawEyeFrameStatus rawEyeFrameStatus(RecordingFrameWriteState state) {
  switch (state) {
  case RecordingFrameWriteState::Written:
    return etcap::RawEyeFrameStatus::Persisted;
  case RecordingFrameWriteState::DroppedByWriterQueue:
    return etcap::RawEyeFrameStatus::DroppedByWriterQueue;
  case RecordingFrameWriteState::WriteFailed:
    return etcap::RawEyeFrameStatus::WriteFailed;
  case RecordingFrameWriteState::Unavailable:
  case RecordingFrameWriteState::Pending:
    return etcap::RawEyeFrameStatus::Unavailable;
  }
  return etcap::RawEyeFrameStatus::Unavailable;
}

etcap::BinocularEyeObservation binocularObservation(
    const etcap::NearEyePreviewResult &result, int eyeId) {
  etcap::BinocularEyeObservation observation;
  observation.valid = etcap::nearEyeRealtimeGazeQualityUsable(result);
  observation.eyeId = eyeId;
  observation.sequence = result.frame.sequence;
  observation.timestampSeconds = result.frame.steadySeconds;
  observation.confidence = observation.valid && std::isfinite(result.eyeModel.confidence)
                               ? std::clamp(result.eyeModel.confidence, 0.0, 1.0)
                               : 0.0;
  observation.modelConfidence = result.eyeModel.modelConfidence;
  observation.phiRadians = result.eyeModel.phi;
  observation.thetaRadians = result.eyeModel.theta;
  observation.sphereCenter = result.eyeModel.sphereCenter;
  observation.circleNormal = result.eyeModel.circleNormal;
  return observation;
}

cv::Mat sceneCameraMatrix(const etcap::SceneCameraIntrinsics &intrinsics) {
  cv::Mat matrix(3, 3, CV_64F);
  for (int row = 0; row < 3; ++row) {
    for (int column = 0; column < 3; ++column) {
      matrix.at<double>(row, column) = intrinsics.K(row, column);
    }
  }
  return matrix;
}

cv::Mat sceneDistortion(const etcap::SceneCameraIntrinsics &intrinsics) {
  cv::Mat distortion(1, static_cast<int>(intrinsics.D.size()), CV_64F);
  for (int index = 0; index < distortion.cols; ++index) {
    distortion.at<double>(0, index) = intrinsics.D[static_cast<std::size_t>(index)];
  }
  return distortion;
}

bool updateBinocularPixelErrorReport(
    const std::vector<etcap::NinePointSample> &targetSamples,
    const std::vector<etcap::BinocularCalibrationSample> &binocularSamples,
    const etcap::SceneCameraIntrinsics &intrinsics,
    etcap::BinocularGazeModel *model) {
  if (model == nullptr || !model->valid || !intrinsics.valid ||
      targetSamples.size() != binocularSamples.size() || targetSamples.empty()) {
    return false;
  }

  const cv::Mat cameraMatrix = sceneCameraMatrix(intrinsics);
  const cv::Mat distortion = sceneDistortion(intrinsics);
  std::vector<double> pixelErrors;
  pixelErrors.reserve(binocularSamples.size());
  double totalPixelError = 0.0;
  for (std::size_t index = 0; index < binocularSamples.size(); ++index) {
    const etcap::BinocularCalibrationSample &sample = binocularSamples[index];
    const etcap::BinocularGazeResult gaze =
        etcap::mapPupilLabsBinocularGaze(*model, sample.eye0, sample.eye1);
    cv::Point2d prediction;
    if (!etcap::projectBinocularGazeToScene(gaze, cameraMatrix, distortion,
                                            &prediction)) {
      return false;
    }
    const QPointF target = targetSamples[index].targetPx;
    if (!std::isfinite(target.x()) || !std::isfinite(target.y())) {
      return false;
    }
    const double error =
        std::hypot(prediction.x - target.x(), prediction.y - target.y());
    if (!std::isfinite(error)) {
      return false;
    }
    pixelErrors.push_back(error);
    totalPixelError += error;
  }

  std::sort(pixelErrors.begin(), pixelErrors.end());
  const std::size_t p95Index = static_cast<std::size_t>(
      std::ceil(static_cast<double>(pixelErrors.size()) * 0.95) - 1.0);
  model->meanPixelErrorPx =
      totalPixelError / static_cast<double>(pixelErrors.size());
  model->p95PixelErrorPx =
      pixelErrors[std::min(p95Index, pixelErrors.size() - 1)];
  model->pixelErrorSampleCount = static_cast<int>(pixelErrors.size());
  return true;
}

void setPainterFont(QPainter &painter, int pixelSize, QFont::Weight weight = QFont::Normal,
                    qreal letterSpacing = 0.0, const QString &family = QStringLiteral("Noto Sans CJK SC")) {
  QFont font(family);
  font.setPixelSize(pixelSize);
  font.setWeight(weight);
  font.setLetterSpacing(QFont::AbsoluteSpacing, letterSpacing);
  painter.setFont(font);
}

QString eyeImageSizeSettingLabel() {
  return QStringLiteral("眼部图像大小");
}

QString nearEyeDetectionOpacitySettingLabel() {
  return QStringLiteral("近眼检测结果不透明度");
}

QString saveLocationSettingLabel() {
  return QStringLiteral("保存位置");
}

QString gazeColorSettingLabel() {
  return QStringLiteral("注视点颜色");
}

QRectF gazeColorSwatchRect(int panelTop, int index) {
  // 6 swatches (5 presets + 1 custom color button), right-aligned with 1059.
  const qreal cx = 931.0 + index * 24.0;
  const qreal cy = panelTop + 230.0;
  return QRectF(cx - 9.0, cy - 9.0, 18.0, 18.0);
}

QRectF saveLocationLabelRect(int panelTop) {
  return QRectF(819, panelTop + 363, 240, 15);
}

QRectF saveLocationAddressRect(int panelTop) {
  return QRectF(819, panelTop + 385, 240, 15);
}

QString saveLocationAddressColorName(bool hovered) {
  return hovered ? QStringLiteral("#ee2631") : QStringLiteral("#a6a6aa");
}

void drawSettingsLabel(QPainter &painter, const QRectF &rect,
                       const QString &label) {
  setPainterFont(painter, 12, QFont::Normal, 0.2);
  painter.setPen(color("#dedee0"));
  painter.drawText(rect, Qt::AlignLeft | Qt::AlignVCenter, label);
}

QString softwareInformationText() {
  return QStringLiteral("XDCLAB Eye Tracking Pro 特供版");
}

QString softwareBuildSummaryText() {
  return QStringLiteral("版本：v1.0.20261211 · 构建：%1 %2")
      .arg(QString::fromLatin1(__DATE__), QString::fromLatin1(__TIME__));
}

QString formatRecordingOffsetMmSs(qint64 ms) {
  const qint64 sec = qMax<qint64>(0, ms) / 1000;
  return QStringLiteral("%1:%2")
      .arg(sec / 60, 2, 10, QLatin1Char('0'))
      .arg(sec % 60, 2, 10, QLatin1Char('0'));
}

class CanvasPage : public QWidget {
public:
  explicit CanvasPage(QWidget *parent = nullptr) : QWidget(parent) {
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
  }

protected:
  [[nodiscard]] qreal canvasScale() const {
    return std::min(width() / kCanvasWidth, height() / kCanvasHeight);
  }

  [[nodiscard]] QPointF canvasOffset() const {
    const qreal scale = canvasScale();
    return QPointF((width() - kCanvasWidth * scale) * 0.5, (height() - kCanvasHeight * scale) * 0.5);
  }

  [[nodiscard]] QPointF designPoint(const QPointF &point) const {
    const qreal scale = canvasScale();
    return (point - canvasOffset()) / (scale <= 0.0 ? 1.0 : scale);
  }

  [[nodiscard]] qreal rightRailExtraDesignX() const {
    const qreal scale = canvasScale();
    if (scale <= 0.0) {
      return 0.0;
    }
    const qreal widgetRightInDesign = (width() - canvasOffset().x()) / scale;
    return std::max<qreal>(0.0, widgetRightInDesign - kCanvasWidth);
  }

  [[nodiscard]] QPointF rightRailDesignPoint(const QPointF &point) const {
    const QPointF mapped = designPoint(point);
    return QPointF(mapped.x() - rightRailExtraDesignX(), mapped.y());
  }

  void beginCanvas(QPainter &painter, const QColor &canvasColor) const {
    painter.fillRect(rect(), canvasColor);
    painter.translate(canvasOffset());
    painter.scale(canvasScale(), canvasScale());
    painter.fillRect(QRectF(0, 0, kCanvasWidth, kCanvasHeight), canvasColor);
  }
};

enum class Action {
  Record,
  Calibration,
  Settings,
  Device,
  Playback,
  Info,
};

constexpr std::array<Action, 6> kAcquisitionActions = {
    Action::Record, Action::Calibration, Action::Settings,
    Action::Device, Action::Playback, Action::Info};

QPointF actionCenter(Action action) {
  switch (action) {
  case Action::Record: return QPointF(1119, kControlButtonCenterInset);
  case Action::Calibration: return QPointF(1119, 97);
  case Action::Settings: return QPointF(1119, 157);
  case Action::Device: return QPointF(1119, 217);
  case Action::Playback: return QPointF(1119, 277);
  case Action::Info: return QPointF(1119, kCanvasHeight - kControlButtonCenterInset);
  }
  return {};
}

Action toolbarHitAction(const QPointF &point) {
  for (const Action action : kAcquisitionActions) {
    if (QLineF(point, actionCenter(action)).length() <= 23.0) {
      return action;
    }
  }
  return Action::Info;
}

bool isToolbarActionHit(const QPointF &point, Action action) {
  return QLineF(point, actionCenter(action)).length() <= 23.0;
}

QRectF recordingDurationRect() {
  return QRectF(948, 12, 122, 42);
}

QRectF actionTooltipRect(Action action, bool recording, qreal width) {
  const qreal top = action == Action::Record && recording
                        ? recordingDurationRect().bottom() + 6
                        : actionCenter(action).y() - 15;
  return QRectF(1086 - width, top, width, 30);
}

QString recordingDurationFontFamily() {
  return QStringLiteral("Noto Sans CJK SC");
}

constexpr int recordingDurationFontPixelSize() noexcept {
  return 22;
}

QString recordingDurationTextColorName() {
  return QStringLiteral("#ee2631");
}

QRectF notificationBarRect(bool interactive) {
  Q_UNUSED(interactive);
  return QRectF(358, 592, 436, 40);
}

QRectF bannerFeedbackButtonRect() {
  return QRectF(802, 598, 76, 28);
}

QRectF bannerRestoreDriverButtonRect() {
  return QRectF(802, 598, 108, 28);
}

QRectF infoFeedbackButtonRect(int panelTop) {
  return QRectF(819, panelTop + 208, 240, 32);
}

QRectF diagnosticsRect() {
  return QRectF(16, 592, 334, 96);
}

QRectF notificationConfirmButtonRect() {
  return QRectF(656, 598, 56, 28);
}

QRectF notificationRecalibrateButtonRect() {
  return QRectF(720, 598, 56, 28);
}

QString recordingConfirmButtonStyle(int fontPixelSize, int horizontalPadding,
                                    int borderRadius) {
  return QStringLiteral(R"(
    QPushButton {
      background-color: #e73342;
      color: #ffffff;
      border: 1px solid #e73342;
      border-radius: %3px;
      padding: 0 %2px;
      font-family: 'Noto Sans CJK SC', 'Microsoft YaHei UI', 'Segoe UI';
      font-size: %1px;
      font-weight: 600;
    }
    QPushButton:hover {
      background-color: #f13b4a;
      border-color: #f13b4a;
    }
    QPushButton:pressed {
      background-color: #c82a37;
      border-color: #c82a37;
    }
    QPushButton:focus { border: 1px solid #ffd0d3; }
  )").arg(fontPixelSize).arg(horizontalPadding).arg(borderRadius);
}

QString recordingRecalibrateButtonStyle(int fontPixelSize, int horizontalPadding,
                                        int borderRadius) {
  return QStringLiteral(R"(
    QPushButton {
      background-color: transparent;
      color: #ff9ca3;
      border: 1px solid #a93b45;
      border-radius: %3px;
      padding: 0 %2px;
      font-family: 'Noto Sans CJK SC', 'Microsoft YaHei UI', 'Segoe UI';
      font-size: %1px;
      font-weight: 600;
    }
    QPushButton:hover {
      background-color: rgba(255, 156, 163, 24);
      border-color: #d14a55;
    }
    QPushButton:pressed { background-color: rgba(120, 20, 28, 180); }
    QPushButton:focus { border: 1px solid #ffd0d3; }
  )").arg(fontPixelSize).arg(horizontalPadding).arg(borderRadius);
}

QString recordingWearerConfirmationText() {
  return QStringLiteral("校准完成，是否开始正式录制？");
}

enum class Panel {
  None,
  Settings,
  Device,
  Info,
};

enum class CameraRole {
  Scene,
  LeftEye,
  RightEye,
};

enum class CalibrationRunState {
  Idle,
  WaitingForTarget,
  CollectingSamples,
  Fitting,
  Completed,
  Failed,
  Cancelled,
};

QString actionName(Action action) {
  switch (action) {
  case Action::Record: return QStringLiteral("开始录制");
  case Action::Calibration: return QStringLiteral("校准");
  case Action::Settings: return QStringLiteral("设置");
  case Action::Device: return QStringLiteral("相机设置");
  case Action::Playback: return QStringLiteral("录像回放");
  case Action::Info: return QStringLiteral("软件信息");
  }
  return {};
}

QString cameraDriverPostInstallInstruction() {
  return QStringLiteral(
      "安装完成后，请重新插拔相机，软件将自动检测并恢复画面。");
}
Panel panelForAction(Action action) {
  switch (action) {
  case Action::Settings: return Panel::Settings;
  case Action::Device: return Panel::Device;
  case Action::Info: return Panel::Info;
  default: return Panel::None;
  }
}

int panelTop(Panel panel) {
  switch (panel) {
  case Panel::Settings: return 135;
  case Panel::Device: return 193;
  case Panel::Info: return 428;
  default: return 0;
  }
}

int panelHeight(Panel panel) {
  switch (panel) {
  case Panel::Settings: return 417;
  case Panel::Device: return 253;
  case Panel::Info: return 262;
  default: return 0;
  }
}

QString panelTitle(Panel panel) {
  switch (panel) {
  case Panel::Settings: return QStringLiteral("设置");
  case Panel::Device: return QStringLiteral("相机设置");
  case Panel::Info: return QStringLiteral("软件信息");
  default: return {};
  }
}

QString displayCalibrationModelName(etcap::CalibrationModel model) {
  switch (model) {
  case etcap::CalibrationModel::MapT6:
    return QStringLiteral("MapT6");
  case etcap::CalibrationModel::GazeAnglesQuadratic:
    return QStringLiteral("注视角二次");
  case etcap::CalibrationModel::None:
    return QStringLiteral("未激活");
  }
  return QStringLiteral("未激活");
}

QString prototypeIconResource(Action action, bool recording) {
  switch (action) {
  case Action::Record: return recording ? QStringLiteral(":/prototype-icons/stop.svg")
                                      : QStringLiteral(":/prototype-icons/play.svg");
  case Action::Calibration: return QStringLiteral(":/prototype-icons/calibration.svg");
  case Action::Settings: return QStringLiteral(":/prototype-icons/settings.svg");
  case Action::Device: return QStringLiteral(":/prototype-icons/device.svg");
  case Action::Playback: return QStringLiteral(":/prototype-icons/playback.svg");
  case Action::Info: return QStringLiteral(":/prototype-icons/info.svg");
  }
  return {};
}

QImage prototypeIconImage(const QString &resource, const QColor &stroke, bool solid = false) {
  static QHash<QString, QImage> cache;
  const QString key = resource + QLatin1Char('|') + stroke.name(QColor::HexArgb) +
                      (solid ? QStringLiteral("|solid") : QStringLiteral("|outline"));
  if (const auto found = cache.constFind(key); found != cache.cend()) {
    return *found;
  }
  QFile file(resource);
  if (!file.open(QIODevice::ReadOnly)) {
    return {};
  }
  QByteArray svg = file.readAll();
  const QByteArray iconColor = stroke.name(QColor::HexRgb).toUtf8();
  svg.replace("currentColor", iconColor);
  if (solid) {
    svg.replace("fill=\"none\"", "fill=\"" + iconColor + "\"");
  }
  QSvgRenderer renderer(svg);
  if (!renderer.isValid()) {
    return {};
  }
  QImage image(QSize(48, 48), QImage::Format_ARGB32_Premultiplied);
  image.fill(Qt::transparent);
  QPainter iconPainter(&image);
  iconPainter.setRenderHint(QPainter::Antialiasing, true);
  renderer.render(&iconPainter);
  cache.insert(key, image);
  return image;
}

void drawPrototypeToolIcon(QPainter &painter, Action action, const QPointF &center, bool recording, bool hover) {
  const bool isRecord = action == Action::Record;
  const QColor stroke = isRecord || !hover ? color("#f3f3f4") : color("#151517");
  const QImage image = prototypeIconImage(prototypeIconResource(action, recording), stroke, isRecord);
  if (!image.isNull()) {
    painter.drawImage(QRectF(center.x() - 11, center.y() - 11, 22, 22), image);
  }
}

void drawBackToolIcon(QPainter &painter, const QPointF &center, bool hover) {
  painter.setBrush(Qt::NoBrush);
  painter.setPen(QPen(hover ? color("#151517") : color("#f3f3f4"),
                      1.8, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
  QPainterPath arrow;
  arrow.moveTo(center.x() + 8, center.y());
  arrow.lineTo(center.x() - 7, center.y());
  arrow.moveTo(center.x() - 1, center.y() - 7);
  arrow.lineTo(center.x() - 8, center.y());
  arrow.lineTo(center.x() - 1, center.y() + 7);
  painter.drawPath(arrow);
}

void drawToolbarButton(QPainter &painter, Action action,
                       bool recording, bool hover,
                       bool useBackIcon = false) {
  const QPointF center = actionCenter(action);
  const bool record = action == Action::Record;
  painter.setBrush(record ? color("#ee2631")
                          : (hover ? color("#f3f3f4") : Qt::NoBrush));
  painter.setPen(QPen(record ? color("#ee2631")
                            : (hover ? color("#f3f3f4") : color("#767679")),
                      1));
  painter.drawEllipse(center, 20, 20);
  if (useBackIcon && action == Action::Playback) {
    drawBackToolIcon(painter, center, hover);
  } else {
    drawPrototypeToolIcon(painter, action, center, recording, hover);
  }
}

QRectF playbackTitleRect() {
  return QRectF(kCanvasWidth / 2.0 - 270, kCanvasHeight / 2.0 - 68,
                540, 32);
}

QRectF playbackFolderIconRect() {
  return QRectF(kCanvasWidth / 2.0 - 21, kCanvasHeight / 2.0 - 20,
                42, 42);
}

QRectF playbackInstructionRect() {
  return QRectF(kCanvasWidth / 2.0 - 496, kCanvasHeight / 2.0 + 38,
                992, 30);
}

class ApplicationLockedPage final : public CanvasPage {
public:
  explicit ApplicationLockedPage(
      const etcap::ApplicationLicenseStatus &status,
      std::function<void()> exitHandler, QWidget *parent = nullptr)
      : CanvasPage(parent), status_(status),
        exitHandler_(std::move(exitHandler)) {
    setObjectName(QStringLiteral("applicationLockedPage"));
    setAccessibleName(titleText());
    setAccessibleDescription(descriptionText());

    exitButton_ = new QPushButton(QStringLiteral("退出软件"), this);
    exitButton_->setObjectName(QStringLiteral("applicationLicenseExitButton"));
    exitButton_->setAccessibleName(QStringLiteral("退出软件"));
    exitButton_->setAccessibleDescription(
        QStringLiteral("关闭 XDCLAB Eye Tracking"));
    exitButton_->setCursor(Qt::PointingHandCursor);
    exitButton_->setFocusPolicy(Qt::StrongFocus);
    exitButton_->setStyleSheet(QStringLiteral(R"(
      QPushButton {
        background-color: #29292c;
        color: #f4f4f5;
        border: 1px solid #66666b;
        border-radius: 4px;
        padding: 0 24px;
        font-family: 'Noto Sans CJK SC', 'Microsoft YaHei UI', 'Segoe UI';
        font-size: 14px;
        font-weight: 500;
      }
      QPushButton:hover {
        background-color: #343438;
        border-color: #8a8a90;
      }
      QPushButton:pressed {
        background-color: #202023;
        border-color: #ee2631;
      }
      QPushButton:focus {
        border: 1px solid #ee2631;
      }
    )"));
    connect(exitButton_, &QPushButton::clicked, this, [this] {
      if (exitHandler_) {
        exitHandler_();
      }
    });
    layoutExitButton();
  }

  [[nodiscard]] QString titleText() const {
    return etcap::applicationLockTitleText(status_);
  }

  [[nodiscard]] QString descriptionText() const {
    return etcap::applicationLockDescriptionText(status_);
  }

  [[nodiscard]] QString detailText() const {
    return etcap::applicationLockDetailText(status_);
  }

protected:
  void paintEvent(QPaintEvent *) override {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    beginCanvas(painter, color("#080809"));

    QLinearGradient background(0, 0, 0, kCanvasHeight);
    background.setColorAt(0.0, color("#151517"));
    background.setColorAt(1.0, color("#080809"));
    painter.fillRect(QRectF(0, 0, kCanvasWidth, kCanvasHeight), background);

    QSvgRenderer logo(QStringLiteral(":/prototype-icons/xdclab.svg"));
    if (logo.isValid()) {
      logo.render(&painter, QRectF(430, 63, 292, 53));
    }

    // Neutral broken-document glyph, following the visual language of a
    // browser error page without exposing the underlying authorization state.
    painter.setBrush(QColor(255, 255, 255, 8));
    painter.setPen(QPen(color("#8a8a90"), 3, Qt::SolidLine,
                        Qt::RoundCap, Qt::RoundJoin));
    QPainterPath document;
    document.moveTo(551, 198);
    document.lineTo(584, 198);
    document.lineTo(602, 216);
    document.lineTo(602, 270);
    document.lineTo(551, 270);
    document.closeSubpath();
    painter.drawPath(document);

    QPainterPath foldedCorner;
    foldedCorner.moveTo(584, 199);
    foldedCorner.lineTo(584, 216);
    foldedCorner.lineTo(601, 216);
    painter.drawPath(foldedCorner);

    painter.setPen(Qt::NoPen);
    painter.setBrush(color("#8a8a90"));
    painter.drawRoundedRect(QRectF(563, 232, 5, 5), 1.5, 1.5);
    painter.drawRoundedRect(QRectF(585, 232, 5, 5), 1.5, 1.5);
    painter.setPen(QPen(color("#8a8a90"), 3, Qt::SolidLine,
                        Qt::RoundCap, Qt::RoundJoin));
    painter.drawLine(QPointF(565, 253), QPointF(588, 253));

    setPainterFont(painter, 26, QFont::DemiBold, 0.6);
    painter.setPen(color("#f4f4f5"));
    painter.drawText(QRectF(326, 292, 500, 42),
                     Qt::AlignHCenter | Qt::AlignVCenter, titleText());

    setPainterFont(painter, 14, QFont::Normal, 0.2);
    painter.setPen(color("#b9b9bd"));
    painter.drawText(
        QRectF(346, 352, 460, 58),
        Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap,
        descriptionText());

    painter.setPen(QPen(QColor(255, 255, 255, 30), 1));
    painter.drawLine(QPointF(456, 425), QPointF(696, 425));

    setPainterFont(painter, 14, QFont::Normal, 0.2);
    painter.setPen(color("#b9b9bd"));
    painter.drawText(QRectF(346, 442, 460, 24),
                     Qt::AlignHCenter | Qt::AlignVCenter,
                     detailText());

    setPainterFont(painter, 10, QFont::Normal, 0.2);
    painter.setPen(color("#66666b"));
    painter.drawText(QRectF(346, 565, 460, 20),
                     Qt::AlignHCenter | Qt::AlignVCenter,
                     softwareInformationText());
  }

  void resizeEvent(QResizeEvent *event) override {
    CanvasPage::resizeEvent(event);
    layoutExitButton();
  }

private:
  [[nodiscard]] QRect designRectToWidgetRect(const QRectF &designRect) const {
    const qreal scale = canvasScale();
    const QPointF offset = canvasOffset();
    return QRectF(offset.x() + designRect.x() * scale,
                  offset.y() + designRect.y() * scale,
                  designRect.width() * scale,
                  designRect.height() * scale)
        .toAlignedRect();
  }

  void layoutExitButton() {
    if (exitButton_ != nullptr) {
      exitButton_->setGeometry(
          designRectToWidgetRect(QRectF(496, 500, 160, 44)));
    }
  }

  etcap::ApplicationLicenseStatus status_;
  std::function<void()> exitHandler_;
  QPushButton *exitButton_ = nullptr;
};

class PlaybackDropAreaButton final : public QPushButton {
public:
  using DropHandler = std::function<bool(const QString &)>;

  explicit PlaybackDropAreaButton(DropHandler dropHandler,
                                  QWidget *parent = nullptr)
      : QPushButton(parent), dropHandler_(std::move(dropHandler)) {
    setObjectName(QStringLiteral("playbackDropAreaButton"));
    setAccessibleName(titleText());
    setAccessibleDescription(instructionText());
    setAcceptDrops(true);
    setAutoDefault(false);
    setDefault(false);
    setFlat(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
  }

  [[nodiscard]] static QString titleText() {
    return QStringLiteral("选择文件");
  }

  [[nodiscard]] static QString instructionText() {
    return QStringLiteral("将.xdc文件拖到此处，开始播放");
  }

  [[nodiscard]] QRectF contentBoundsForTest() const {
    return playbackTitleRect()
        .united(playbackFolderIconRect())
        .united(playbackInstructionRect());
  }

  [[nodiscard]] bool dropLocalFileForTest(const QString &path) {
    QMimeData mimeData;
    mimeData.setUrls({QUrl::fromLocalFile(path)});
    const Qt::DropActions possibleActions = Qt::CopyAction | Qt::MoveAction;
    QDragEnterEvent enterEvent(QPoint(100, 100), possibleActions, &mimeData,
                               Qt::LeftButton, Qt::NoModifier);
    enterEvent.setDropAction(Qt::MoveAction);
    QCoreApplication::sendEvent(this, &enterEvent);
    if (!enterEvent.isAccepted() || enterEvent.dropAction() != Qt::CopyAction) {
      return false;
    }
    QDragMoveEvent moveEvent(QPoint(200, 140), possibleActions, &mimeData,
                             Qt::LeftButton, Qt::NoModifier);
    moveEvent.setDropAction(Qt::MoveAction);
    QCoreApplication::sendEvent(this, &moveEvent);
    if (!moveEvent.isAccepted() || moveEvent.dropAction() != Qt::CopyAction) {
      return false;
    }
    QDropEvent dropEvent(QPointF(200, 140), possibleActions, &mimeData,
                         Qt::LeftButton, Qt::NoModifier);
    dropEvent.setDropAction(Qt::MoveAction);
    QCoreApplication::sendEvent(this, &dropEvent);
    return dropEvent.isAccepted() && dropEvent.dropAction() == Qt::CopyAction;
  }

protected:
  void paintEvent(QPaintEvent *) override {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    if (width() != 1088 || height() != 700) {
      const qreal scale = std::min(width() / 1088.0, height() / 700.0);
      painter.translate(width() * 0.5, height() * 0.5);
      painter.scale(scale, scale);
      painter.translate(-576.0, -350.0);
    }

    const bool emphasized = dragActive_ || underMouse() || hasFocus() || isDown();
    const QColor contentColor =
        color(!isEnabled() ? "#5f5f63"
                           : emphasized ? "#f0f0f1" : "#929297");
    setPainterFont(painter, 22, QFont::DemiBold, 0.2);
    painter.setPen(color("#f4f4f5"));
    painter.drawText(playbackTitleRect(),
                     Qt::AlignHCenter | Qt::AlignVCenter,
                     titleText());

    const QImage folderIcon = prototypeIconImage(
        QStringLiteral(":/prototype-icons/folder.svg"), contentColor);
    if (!folderIcon.isNull()) {
      painter.drawImage(playbackFolderIconRect(), folderIcon);
    }

    setPainterFont(painter, 14, QFont::Normal, 0.1);
    painter.setPen(contentColor);
    painter.drawText(playbackInstructionRect(),
                     Qt::AlignHCenter | Qt::AlignVCenter,
                     instructionText());
  }
  void dragEnterEvent(QDragEnterEvent *event) override {
    acceptCopyDrag(event);
  }

  void dragMoveEvent(QDragMoveEvent *event) override {
    acceptCopyDrag(event);
  }

  void dragLeaveEvent(QDragLeaveEvent *event) override {
    dragActive_ = false;
    event->accept();
    update();
  }

  void dropEvent(QDropEvent *event) override {
    const QString path = singleLocalXdcPath(event->mimeData());
    dragActive_ = false;
    if (!isEnabled() || !event->possibleActions().testFlag(Qt::CopyAction) ||
        path.isEmpty() || dropHandler_ == nullptr || !dropHandler_(path)) {
      event->ignore();
      update();
      return;
    }
    event->setDropAction(Qt::CopyAction);
    event->accept();
    update();
  }

private:
  template <typename DragEvent>
  void acceptCopyDrag(DragEvent *event) {
    if (isEnabled() && event->possibleActions().testFlag(Qt::CopyAction) &&
        !singleLocalXdcPath(event->mimeData()).isEmpty()) {
      dragActive_ = true;
      event->setDropAction(Qt::CopyAction);
      event->accept();
    } else {
      dragActive_ = false;
      event->ignore();
    }
    update();
  }

  DropHandler dropHandler_;
  bool dragActive_ = false;
};

class PlaybackModePage final : public CanvasPage {
public:
  using OpenCompletion = std::function<void(bool, const QString &)>;
  using OpenHandler = std::function<bool(const QString &, OpenCompletion)>;
  using ActionHandler = std::function<void(Action)>;

  explicit PlaybackModePage(OpenHandler openHandler,
                            std::function<void()> exitHandler,
                            ActionHandler actionHandler,
                            QWidget *parent = nullptr)
      : CanvasPage(parent), openHandler_(std::move(openHandler)),
        exitHandler_(std::move(exitHandler)),
        actionHandler_(std::move(actionHandler)) {
    setObjectName(QStringLiteral("playbackModePage"));
    setAccessibleName(QStringLiteral("录像回放"));
    setAccessibleDescription(PlaybackDropAreaButton::instructionText());

    player_ = new etcap::RecordingPlaybackWindow(this, true);
    player_->setObjectName(QStringLiteral("embeddedRecordingPlayback"));
    player_->setExitRequestedHandler([this] { requestExit(); });
    player_->hide();

    dropAreaButton_ = new PlaybackDropAreaButton(
        [this](const QString &path) { return submitPath(path); }, this);
    connect(dropAreaButton_, &QPushButton::clicked, this,
            [this] { openFilePicker(); });
    layoutChildren();
  }

  [[nodiscard]] etcap::RecordingPlaybackWindow *player() const noexcept {
    return player_;
  }

  void prepareForShow(const QString &initialDirectory) {
    initialDirectory_ = initialDirectory.trimmed().isEmpty()
                            ? QString()
                            : QDir::cleanPath(
                                  QDir::fromNativeSeparators(initialDirectory));
    playerMode_ = false;
    player_->pause();
    player_->hide();
    dropAreaButton_->show();
    dropAreaButton_->setEnabled(!opening_);
    dropAreaButton_->setFocus(Qt::OtherFocusReason);
    setFocus(Qt::OtherFocusReason);
    update();
  }

  void showPlayer() {
    opening_ = false;
    playerMode_ = true;
    dropAreaButton_->setEnabled(true);
    dropAreaButton_->hide();
    player_->show();
    player_->setFocus(Qt::OtherFocusReason);
    update();
  }

  void leavePlaybackMode() {
    player_->cancelPendingOpen();
    player_->pause();
    opening_ = false;
    dropAreaButton_->setEnabled(true);
    hoverValid_ = false;
    update();
  }

  [[nodiscard]] QString instructionTextForTest() const {
    return PlaybackDropAreaButton::instructionText();
  }

  [[nodiscard]] QString initialDirectoryForTest() const {
    return initialDirectory_;
  }

  [[nodiscard]] bool dropLocalFileForTest(const QString &path) {
    return dropAreaButton_ != nullptr &&
           dropAreaButton_->dropLocalFileForTest(path);
  }

  [[nodiscard]] bool importViewVisibleForTest() const noexcept {
    return !playerMode_ && dropAreaButton_ != nullptr &&
           !dropAreaButton_->isHidden();
  }

  [[nodiscard]] bool playerVisibleForTest() const noexcept {
    return playerMode_ && player_ != nullptr && !player_->isHidden();
  }

  [[nodiscard]] QString exitIconNameForTest() const {
    return QStringLiteral("back");
  }

  [[nodiscard]] QRectF importContentBoundsForTest() const {
    return dropAreaButton_ == nullptr ? QRectF()
                                      : dropAreaButton_->contentBoundsForTest();
  }

  [[nodiscard]] int toolbarActionCountForTest() const noexcept {
    return static_cast<int>(kAcquisitionActions.size());
  }

  [[nodiscard]] QString toolbarIconNameForTest(int index) const {
    if (index < 0 || index >= toolbarActionCountForTest()) {
      return {};
    }
    const Action action = kAcquisitionActions[static_cast<std::size_t>(index)];
    if (action == Action::Playback) {
      return QStringLiteral("back");
    }
    return QFileInfo(prototypeIconResource(action, false)).completeBaseName();
  }

  [[nodiscard]] bool toolbarActionHoveredForTest(int index) const noexcept {
    return index >= 0 && index < toolbarActionCountForTest() && hoverValid_ &&
           hoveredAction_ ==
               kAcquisitionActions[static_cast<std::size_t>(index)];
  }

  void movePointerForTest(const QPointF &point) {
    QMouseEvent move(QEvent::MouseMove, point, point, Qt::NoButton,
                     Qt::NoButton, Qt::NoModifier);
    mouseMoveEvent(&move);
  }

  void clickAtForTest(const QPointF &point) {
    QMouseEvent press(QEvent::MouseButtonPress, point, point, Qt::LeftButton,
                      Qt::LeftButton, Qt::NoModifier);
    mousePressEvent(&press);
  }

  void requestExitForTest() {
    requestExit();
  }

protected:
  void paintEvent(QPaintEvent *) override {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    beginCanvas(painter, color("#000000"));
    painter.fillRect(QRectF(0, 0, 1088, 700), color("#000000"));
    painter.save();
    painter.translate(rightRailExtraDesignX(), 0.0);
    painter.fillRect(QRectF(1088, -1000, 64, 2700), color("#101010"));

    for (const Action action : kAcquisitionActions) {
      painter.save();
      const bool hover = hoverValid_ && hoveredAction_ == action;
      drawToolbarButton(painter, action, false, hover,
                        action == Action::Playback);
      painter.restore();
    }
    painter.restore();
  }

  void resizeEvent(QResizeEvent *event) override {
    CanvasPage::resizeEvent(event);
    layoutChildren();
  }

  void mouseMoveEvent(QMouseEvent *event) override {
    const QPointF point = rightRailDesignPoint(event->position());
    const Action next = toolbarHitAction(point);
    const bool nextHoverValid = isToolbarActionHit(point, next);
    if (next != hoveredAction_ || nextHoverValid != hoverValid_) {
      hoveredAction_ = next;
      hoverValid_ = nextHoverValid;
      setCursor(nextHoverValid ? Qt::PointingHandCursor : Qt::ArrowCursor);
      update();
    }
    CanvasPage::mouseMoveEvent(event);
  }

  void leaveEvent(QEvent *event) override {
    hoveredAction_ = Action::Info;
    hoverValid_ = false;
    setCursor(Qt::ArrowCursor);
    update();
    CanvasPage::leaveEvent(event);
  }

  void mousePressEvent(QMouseEvent *event) override {
    if (event->button() == Qt::LeftButton) {
      const QPointF point = rightRailDesignPoint(event->position());
      const Action action = toolbarHitAction(point);
      if (isToolbarActionHit(point, action)) {
        if (action == Action::Playback) {
          requestExit();
        } else if (actionHandler_) {
          actionHandler_(action);
        }
        event->accept();
        return;
      }
    }
    CanvasPage::mousePressEvent(event);
  }

  void keyPressEvent(QKeyEvent *event) override {
    if (event->key() == Qt::Key_Escape) {
      requestExit();
      event->accept();
      return;
    }
    CanvasPage::keyPressEvent(event);
  }

private:
  [[nodiscard]] QRect designRectToWidgetRect(const QRectF &designRect) const {
    const qreal scale = canvasScale();
    const QPointF offset = canvasOffset();
    return QRectF(offset.x() + designRect.x() * scale,
                  offset.y() + designRect.y() * scale,
                  designRect.width() * scale,
                  designRect.height() * scale)
        .toAlignedRect();
  }

  void layoutChildren() {
    const int sidebarWidth = qRound(64.0 * canvasScale());
    const QRect contentRect(0, 0, std::max(1, width() - sidebarWidth), std::max(1, height()));
    if (player_ != nullptr) {
      player_->setGeometry(contentRect);
    }
    if (dropAreaButton_ != nullptr) {
      dropAreaButton_->setGeometry(contentRect);
    }
  }

  void openFilePicker() {
    if (opening_) {
      return;
    }
    QString startDirectory = initialDirectory_;
    if (startDirectory.isEmpty()) {
      startDirectory = QStandardPaths::writableLocation(
          QStandardPaths::MoviesLocation);
    } else if (!QDir(startDirectory).exists()) {
      QDir().mkpath(startDirectory);
    }
    const QString path = chooseApplicationOpenFile(
        this, PlaybackDropAreaButton::titleText(), startDirectory,
        QStringLiteral("XDC 录像 (*.xdc)"));
    if (!path.isEmpty()) {
      (void)submitPath(path);
    }
  }

  [[nodiscard]] bool submitPath(const QString &path) {
    if (opening_) {
      return false;
    }
    const QFileInfo info(path);
    if (!info.exists() || !info.isFile() ||
        info.suffix().compare(QStringLiteral("xdc"), Qt::CaseInsensitive) != 0) {
      return false;
    }
    const QString canonicalPath = info.canonicalFilePath();
    if (canonicalPath.isEmpty()) {
      return false;
    }

    opening_ = true;
    dropAreaButton_->setEnabled(false);
    update();
    const QPointer<PlaybackModePage> owner(this);
    const bool accepted =
        openHandler_ != nullptr &&
        openHandler_(canonicalPath,
                     [owner](bool ok, const QString &error) {
                       if (owner != nullptr) {
                         owner->finishOpen(ok, error);
                       }
                     });
    if (accepted) {
      return true;
    }
    finishOpen(false, QString());
    return false;
  }

  void finishOpen(bool ok, const QString &) {
    opening_ = false;
    dropAreaButton_->setEnabled(true);
    if (ok) {
      showPlayer();
      return;
    }
    dropAreaButton_->setFocus(Qt::OtherFocusReason);
    update();
  }

  void requestExit() {
    if (exitHandler_) {
      exitHandler_();
    }
  }

  OpenHandler openHandler_;
  std::function<void()> exitHandler_;
  ActionHandler actionHandler_;
  etcap::RecordingPlaybackWindow *player_ = nullptr;
  PlaybackDropAreaButton *dropAreaButton_ = nullptr;
  QString initialDirectory_;
  bool opening_ = false;
  bool playerMode_ = false;
  Action hoveredAction_ = Action::Info;
  bool hoverValid_ = false;
};

} // namespace

class AcquisitionPage final : public CanvasPage {
public:
  explicit AcquisitionPage(bool demoMode, const QString &settingsFileForTest = {},
                           const QStringList &demoRecordingPaths = {},
                           QWidget *parent = nullptr)
      : CanvasPage(parent), scene_(scene1080pCameraSpec()), eye_(leftEyeCameraSpec()),
        rightEye_(rightEyeCameraSpec()), settingsFileForTest_(settingsFileForTest),
        demoRecordingPaths_(demoRecordingPaths), demoMode_(demoMode) {
    qWarning("launch checkpoint: AcquisitionPage body");
    setObjectName(QStringLiteral("acquisitionPage"));
    setAccessibleName(QStringLiteral("采集"));
    installEyeChannelRawFrameObserver(nearEyeProcessor_,
                                      etcap::EyeChannelStream::CurrentLeft);
    installEyeChannelRawFrameObserver(rightNearEyeProcessor_,
                                      etcap::EyeChannelStream::CurrentRight);
    refreshTimer_.setInterval(kRefreshIntervalMs);
    connect(&refreshTimer_, &QTimer::timeout, this, [this] { refresh(); });
    driverDeviceScanTimer_.setInterval(kDriverDeviceScanIntervalMs);
    connect(&driverDeviceScanTimer_, &QTimer::timeout, this, [this] {
      if (!etcap::periodicDriverScanAllowed(
              active_, demoMode_, deviceDiscoveryPaused())) {
        return;
      }
      if (cameraDevicesInjectedForTest_ || driverDevicesInjectedForTest_) {
        beginBackgroundDriverScan(false);
      } else {
        beginBackgroundDeviceRefresh(false);
      }
    });
    QString movies = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
    if (movies.isEmpty()) {
      movies = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    }
    outputRoot_ =
        QDir::toNativeSeparators(movies + QStringLiteral("/XDCLAB Eye Tracking"));
    loadDeviceSettings();
    qWarning("launch checkpoint: device settings loaded");
    applyCameraConfiguration(false);
    initializeEyeChannelAutoAssignmentSession();
    qWarning("launch checkpoint: camera configuration applied");
    calibrationTargetWindow_.setCancelledCallback([this] { cancelCalibration(); });
    initializeRecordingConfirmationButtons();
    initializeRealWorldCalibrationButtons();
  }

  ~AcquisitionPage() override {
    deactivate();
    shutdownPackagingWorker();
  }

  void activate() {
    if (active_) {
      return;
    }
    active_ = true;
    if (nativeRecoveryVerification_.isValid()) {
      nativeRecoveryVerification_.restart();
    }
    activationWorkStarted_ = false;
    actionFeedback_ = QStringLiteral("正在扫描可用设备");
    clearCameraReadiness();
    if (demoMode_) {
      loadDemoPlayback();
    }
    driverGuidancePromptedDeviceKeys_.clear();
    refreshTimer_.start();
    if (!demoMode_) {
      driverDeviceScanTimer_.start();
    }
    refresh();
    QTimer::singleShot(0, this, [this] { beginDeferredActivation(); });
  }

  void prewarmCalibrationPreparation() {
    ensureCalibrationPreparationDialog()->warmUp();
  }

  void setPlaybackRequestedHandler(std::function<void()> handler) {
    playbackRequestedHandler_ = std::move(handler);
  }

  void setRecordingStoppedHandler(std::function<void()> handler) {
    recordingStoppedHandler_ = std::move(handler);
  }

  [[nodiscard]] bool isRecordingActive() const noexcept {
    return recording_;
  }

  [[nodiscard]] bool isCalibrationActive() const noexcept {
    return calibrationRunning();
  }

  [[nodiscard]] QString connectedDeviceSummaryText() const {
    const bool sceneLive = sceneSnapshot_.hasFrame;
    const bool eyeLive = eyeSnapshot_.hasFrame;
    const bool rightLive = binocularMode_ && rightEyeSnapshot_.hasFrame;
    if (demoMode_) {
      return QStringLiteral("设备：演示模式");
    }
    if (!sceneLive && !eyeLive && !rightLive) {
      return QStringLiteral("设备：未连接");
    }
    if (activeHardwareKit_ == etcap::HardwareKit::ProV1) {
      return QStringLiteral("设备：Pro（前视 %1 · 右眼 %2 FPS）")
          .arg(sceneLive ? QString::number(qRound(sceneSnapshot_.fps)) : QStringLiteral("-"))
          .arg(eyeLive ? QString::number(qRound(eyeSnapshot_.fps)) : QStringLiteral("-"));
    }
    if (activeHardwareKit_ == etcap::HardwareKit::ThreeUsbLite) {
      return QStringLiteral("设备：3-USB Lite（%1 %2 FPS）")
          .arg(binocularMode_ ? QStringLiteral("双目") : QStringLiteral("单目"))
          .arg(liteHighFps_ ? 120 : 30);
    }
    return QStringLiteral("设备：自定义相机");
  }

  void setRecordingAnomalyForTest(std::uint64_t droppedFrames, const QString &writerError) {
    droppedFramesForTest_ = droppedFrames;
    analysisWriterError_ = writerError;
    analysisWriterFailed_ = !writerError.isEmpty();
    refreshStatus();
    update();
  }

  void setCalibrationSessionDirForTest(const QString &path) {
    calibrationSessionDir_ = std::filesystem::path(path.toStdWString());
  }

  void startRecordingForTest() {
    (void)startRecording();
    refreshStatus();
    update();
  }

  [[nodiscard]] int eyePreviewScaleForTest() const {
    return eyePreviewScalePercent_;
  }

  void setEyePreviewScaleForTest(int percent) {
    setEyePreviewScale(percent);
    refreshStatus();
    update();
  }

  void setRecordingOutputRootPersistentForTest(const QString &path) {
    outputRoot_ = QDir::toNativeSeparators(path);
    if (!settingsPersistenceDisabledForTest_) {
      applicationSettings()->setValue(QString::fromLatin1(kOutputRootSetting), outputRoot_);
    }
  }

  void setApplicationLicenseStatus(const etcap::ApplicationLicenseStatus &status) {
    applicationLicenseStatus_ = status;
    update();
  }

  void setApplicationLicenseWarningText(const QString &text) {
    if (applicationLicenseWarningText_ == text) {
      return;
    }
    applicationLicenseWarningText_ = text;
    setAccessibleDescription(text);
    update();
  }

  void executeForwardedAction(Action action) {
    execute(action);
  }

  void deactivate() {
    if (!active_) {
      return;
    }
    cancelRecordingWearerConfirmation();
    activationWorkStarted_ = false;
    ++deviceRefreshGeneration_;
    ++driverScanGeneration_;
    ++nearEyeStartupGeneration_;
    refreshTimer_.stop();
    driverDeviceScanTimer_.stop();
    if (calibrationRunning()) {
      calibrationTargetWindow_.finish();
      cancelCalibration();
    }
    stopCalibrationRawRecording();
    calibrationSessionDir_.clear();
    stopRecording(false);
    for (auto *dialog : findChildren<QDialog *>(Qt::FindDirectChildrenOnly)) {
      if (dialog->objectName() == QStringLiteral("calibrationCompletionDialog") ||
          dialog->objectName() == QStringLiteral("recordingCompletionDialog")) {
        dialog->close();
      }
    }
    eyeChannelClassifierWorker_.cancelRound();
    stopNearEyeProcessor();
    if (!demoMode_) {
      stopAllCameraStreams();
    }
    capturePipelineStarted_ = false;
    clearCameraReadiness();
    resetPanelAnimation();
    active_ = false;
  }

  void openSettingsForTest() {
    showPanel(Panel::Settings);
    refreshStatus();
    update();
  }

  void setHardwareKitFromHost(etcap::HardwareKit kit, bool liteHighFps) {
    selectHardwareKit(kit, liteHighFps);
  }

  void setRawRecordingAllowedFromHost(bool allowed) {
    rawRecordingAllowed_ = allowed;
  }

  [[nodiscard]] QString runtimeSummaryFromHost() const {
    return liveRuntimeSummary();
  }

  [[nodiscard]] etcap::FeedbackBundleRequest buildFeedbackBundleRequest(
      const QString &outputZipPath) const {
    etcap::FeedbackBundleRequest req;
    req.outputZipPath = outputZipPath;
    req.recordingOutputRoot = outputRoot_;
    req.runtimeSummary = liveRuntimeSummary();
    req.activeKitName =
        QString::fromLatin1(etcap::hardwareKitDisplayName(activeHardwareKit_));

    QJsonObject state;
    QJsonArray camerasJson;
    for (const auto &dev : cameraDevices_) {
      QJsonObject c;
      c.insert(QStringLiteral("vid_pid"),
               QStringLiteral("%1:%2")
                   .arg(dev.vid, 4, 16, QLatin1Char('0'))
                   .arg(dev.pid, 4, 16, QLatin1Char('0'))
                   .toUpper());
      c.insert(QStringLiteral("product"), QString::fromStdString(dev.product));
      c.insert(QStringLiteral("device_path"), QString::fromStdString(dev.dshowDevicePath));
      c.insert(QStringLiteral("hardware_kit"),
               QString::fromLatin1(etcap::hardwareKitName(dev.hardwareKit)));
      c.insert(QStringLiteral("backend"),
               QString::fromLatin1(etcap::captureBackendName(dev.backend)));
      if (!dev.probeError.empty()) {
        c.insert(QStringLiteral("probe_error"), QString::fromStdString(dev.probeError));
      }
      c.insert(QStringLiteral("probe_elapsed_ms"), dev.probeElapsedMs);
      QJsonArray profilesJson;
      for (const auto &p : dev.mjpgProfiles) {
        profilesJson.append(QStringLiteral("%1x%2@%3(actual:%4)")
                                .arg(p.width)
                                .arg(p.height)
                                .arg(p.descriptorFps)
                                .arg(p.actualFps));
      }
      c.insert(QStringLiteral("mjpg_profiles"), profilesJson);
      camerasJson.append(c);
    }
    state.insert(QStringLiteral("detected_cameras"), camerasJson);

    const auto channelToJson = [](const CameraCapture &cap, const Snapshot &snap) {
      QJsonObject ch;
      const CameraSpec &spec = cap.spec();
      ch.insert(QStringLiteral("label"), QString::fromStdString(spec.label));
      ch.insert(QStringLiteral("enabled"), cap.enabled());
      ch.insert(QStringLiteral("running"), cap.isRunning());
      ch.insert(QStringLiteral("vid_pid"),
                QStringLiteral("%1:%2")
                    .arg(spec.vid, 4, 16, QLatin1Char('0'))
                    .arg(spec.pid, 4, 16, QLatin1Char('0'))
                    .toUpper());
      ch.insert(QStringLiteral("requested_mode"),
                QStringLiteral("%1x%2@%3(actual:%4)")
                    .arg(spec.width)
                    .arg(spec.height)
                    .arg(spec.descriptorFps)
                    .arg(spec.actualFps));
      ch.insert(QStringLiteral("pinned_path"), QString::fromStdString(spec.dshowDevicePath));
      ch.insert(QStringLiteral("has_frame"), snap.hasFrame);
      ch.insert(QStringLiteral("fps"), snap.fps);
      ch.insert(QStringLiteral("raw_error"), QString::fromStdString(snap.error));
      const auto summary = etcap::summarizeCameraError(snap.error);
      ch.insert(QStringLiteral("summarized_error"), summary.shortText);
      return ch;
    };
    QJsonObject channelsJson;
    channelsJson.insert(QStringLiteral("scene"), channelToJson(scene_, sceneSnapshot_));
    channelsJson.insert(QStringLiteral("primary_eye"), channelToJson(eye_, eyeSnapshot_));
    channelsJson.insert(QStringLiteral("right_eye"), channelToJson(rightEye_, rightEyeSnapshot_));
    state.insert(QStringLiteral("channels"), channelsJson);

    QJsonObject nearEyeJson;
    nearEyeJson.insert(QStringLiteral("running"), nearEyeProcessorRunning_);
    nearEyeJson.insert(QStringLiteral("backend"), nearEyeProcessor_.backendName());
    nearEyeJson.insert(QStringLiteral("error"), nearEyeProcessorError_);
    nearEyeJson.insert(QStringLiteral("right_running"), rightNearEyeProcessorRunning_);
    nearEyeJson.insert(QStringLiteral("right_backend"), rightNearEyeProcessor_.backendName());
    nearEyeJson.insert(QStringLiteral("right_error"), rightNearEyeProcessorError_);
    state.insert(QStringLiteral("near_eye_processor"), nearEyeJson);

    state.insert(QStringLiteral("banner"), banner_);
    state.insert(QStringLiteral("discovery_feedback"), discoveryFeedback_);
    state.insert(QStringLiteral("action_feedback"), actionFeedback_);
    state.insert(QStringLiteral("binocular_mode"), binocularMode_);
    if (!legacyLibusbBlockingDevices_.isEmpty()) {
      QJsonArray legacyArr;
      for (const QString &item : legacyLibusbBlockingDevices_) {
        legacyArr.append(item);
      }
      state.insert(QStringLiteral("legacy_libusb_blocking_devices"), legacyArr);
    }

    if (!lastRecordingQualityStats_.empty()) {
      QJsonArray statsJson;
      for (const auto &s : lastRecordingQualityStats_) {
        QJsonObject item;
        item.insert(QStringLiteral("channel"), QString::fromStdString(s.channel));
        item.insert(QStringLiteral("backend"), QString::fromStdString(s.backend));
        item.insert(QStringLiteral("grade"), QString::fromStdString(s.grade));
        item.insert(QStringLiteral("frames"), static_cast<qint64>(s.frames));
        item.insert(QStringLiteral("queue_overflow_drops"), static_cast<qint64>(s.queue_overflow_drops));
        item.insert(QStringLiteral("long_stall_count"), static_cast<qint64>(s.long_stall_count));
        item.insert(QStringLiteral("effective_fps"), s.effective_fps);
        item.insert(QStringLiteral("expected_fps"), s.expected_fps);
        item.insert(QStringLiteral("delivery_ratio"), s.delivery_ratio);
        statsJson.append(item);
      }
      state.insert(QStringLiteral("last_recording_quality_stats"), statsJson);
    }

    req.extraRuntimeState = state;
    return req;
  }

  [[nodiscard]] etcap::FeedbackBundleResult exportDiagnosticFeedbackToPath(
      const QString &zipPath) {
    return etcap::AppLogger::instance().createFeedbackBundle(
        buildFeedbackBundleRequest(zipPath));
  }

  void exportDiagnosticFeedbackInteractive(bool fromCrashPrompt = false) {
    qCInfo(kAppLog).noquote()
        << QStringLiteral("User requested diagnostic feedback bundle (fromCrashPrompt=%1)")
               .arg(fromCrashPrompt ? 1 : 0);
    const etcap::FeedbackBundleResult result =
        exportDiagnosticFeedbackToPath(QString());
    if (!result.ok) {
      setStickyActionFeedback(QStringLiteral("诊断包导出失败：%1").arg(result.error));
      showTransientNotification(QStringLiteral("导出诊断包失败：%1").arg(result.error));
      QMessageBox::warning(this, QStringLiteral("导出诊断包失败"),
                           QStringLiteral("无法生成诊断压缩包：%1").arg(result.error));
      return;
    }

    const QString nativePath = QDir::toNativeSeparators(result.zipPath);
    setStickyActionFeedback(QStringLiteral("诊断包已导出：%1").arg(QFileInfo(nativePath).fileName()));
    showTransientNotification(QStringLiteral("诊断包已导出：%1").arg(QFileInfo(nativePath).fileName()));

    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("诊断包已生成"));
    dialog.setModal(true);
    dialog.setFixedWidth(520);
    dialog.setStyleSheet(QStringLiteral(
        "QDialog{background:#121214;color:#f2f2f3;font-family:'Noto Sans CJK SC','Microsoft YaHei UI';}"
        "QLabel{color:#dcdce0;font-size:13px;background:transparent;}"
        "QLabel#titleLbl{color:#ffffff;font-size:16px;font-weight:700;}"
        "QLabel#pathLbl{color:#9ad6ff;font-size:12px;background:#1a1a1f;border:1px solid #303038;padding:8px 10px;}"
        "QPushButton{background:#2a2a30;color:#f4f4f5;border:1px solid #4d4d55;padding:7px 16px;font-size:13px;}"
        "QPushButton:hover{background:#383842;}"
        "QPushButton#primaryBtn{background:#ee2631;border:none;font-weight:600;}"
        "QPushButton#primaryBtn:hover{background:#ff3b45;}"));
    auto *layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(22, 18, 22, 18);
    layout->setSpacing(12);

    auto *titleLbl = new QLabel(QStringLiteral("已生成问题反馈诊断包"), &dialog);
    titleLbl->setObjectName(QStringLiteral("titleLbl"));
    layout->addWidget(titleLbl);

    auto *descLbl = new QLabel(
        QStringLiteral("压缩包已包含本次与上次运行日志、系统与显卡信息、相机连接状态以及最近一次会话元数据（共 %1 个文件，不含大体积视频）。请将该压缩包发送给技术支持人员。")
            .arg(result.includedFileCount),
        &dialog);
    descLbl->setWordWrap(true);
    layout->addWidget(descLbl);

    auto *pathLbl = new QLabel(nativePath, &dialog);
    pathLbl->setObjectName(QStringLiteral("pathLbl"));
    pathLbl->setWordWrap(true);
    pathLbl->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(pathLbl);

    auto *btnRow = new QHBoxLayout();
    auto *openFolderBtn = new QPushButton(QStringLiteral("打开所在文件夹"), &dialog);
    openFolderBtn->setObjectName(QStringLiteral("primaryBtn"));
    auto *closeBtn = new QPushButton(QStringLiteral("确定"), &dialog);
    btnRow->addStretch(1);
    btnRow->addWidget(openFolderBtn);
    btnRow->addWidget(closeBtn);
    layout->addLayout(btnRow);

    connect(openFolderBtn, &QPushButton::clicked, &dialog, [nativePath] {
#ifdef Q_OS_WIN
      QProcess::startDetached(QStringLiteral("explorer.exe"),
                              {QStringLiteral("/select,%1").arg(nativePath)});
#else
      QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(nativePath).absolutePath()));
#endif
    });
    connect(closeBtn, &QPushButton::clicked, &dialog, &QDialog::accept);
    dialog.exec();
  }

  void promptPreviousCrashFeedback() {
    const etcap::UncleanExitInfo crash = etcap::AppLogger::instance().previousUncleanExit();
    if (!crash.detected) {
      return;
    }
    qCInfo(kAppLog).noquote()
        << QStringLiteral("Showing previous unclean-exit feedback prompt (prevPid=%1, exception=%2)")
               .arg(crash.pid)
               .arg(crash.exceptionCode.isEmpty() ? QStringLiteral("none") : crash.exceptionCode);

    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("检测到上次异常退出"));
    dialog.setModal(true);
    dialog.setFixedWidth(500);
    dialog.setStyleSheet(QStringLiteral(
        "QDialog{background:#121214;color:#f2f2f3;font-family:'Noto Sans CJK SC','Microsoft YaHei UI';}"
        "QLabel{color:#dcdce0;font-size:13px;background:transparent;}"
        "QLabel#titleLbl{color:#ffffff;font-size:16px;font-weight:700;}"
        "QLabel#metaLbl{color:#a8a8b2;font-size:12px;}"
        "QPushButton{background:#2a2a30;color:#f4f4f5;border:1px solid #4d4d55;padding:7px 16px;font-size:13px;}"
        "QPushButton:hover{background:#383842;}"
        "QPushButton#primaryBtn{background:#ee2631;border:none;font-weight:600;}"
        "QPushButton#primaryBtn:hover{background:#ff3b45;}"));

    auto *layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(22, 18, 22, 18);
    layout->setSpacing(12);

    auto *titleLbl = new QLabel(QStringLiteral("上次运行未能正常结束"), &dialog);
    titleLbl->setObjectName(QStringLiteral("titleLbl"));
    layout->addWidget(titleLbl);

    auto *descLbl = new QLabel(
        QStringLiteral("检测到软件上一次发生崩溃或异常退出。是否立即一键打包诊断日志，方便我们定位并彻底修复问题？"),
        &dialog);
    descLbl->setWordWrap(true);
    layout->addWidget(descLbl);

    QStringList metaParts;
    if (!crash.startedUtc.isEmpty()) {
      metaParts.push_back(QStringLiteral("上次启动时间 (UTC)：%1").arg(crash.startedUtc));
    }
    if (!crash.exceptionCode.isEmpty()) {
      metaParts.push_back(QStringLiteral("异常代码：%1").arg(crash.exceptionCode));
    }
    if (!metaParts.isEmpty()) {
      auto *metaLbl = new QLabel(metaParts.join(QLatin1Char('\n')), &dialog);
      metaLbl->setObjectName(QStringLiteral("metaLbl"));
      metaLbl->setWordWrap(true);
      layout->addWidget(metaLbl);
    }

    bool shouldExport = false;
    auto *btnRow = new QHBoxLayout();
    auto *dismissBtn = new QPushButton(QStringLiteral("暂不需要"), &dialog);
    auto *exportBtn = new QPushButton(QStringLiteral("反馈问题（打包日志）"), &dialog);
    exportBtn->setObjectName(QStringLiteral("primaryBtn"));
    exportBtn->setDefault(true);
    btnRow->addStretch(1);
    btnRow->addWidget(dismissBtn);
    btnRow->addWidget(exportBtn);
    layout->addLayout(btnRow);

    connect(dismissBtn, &QPushButton::clicked, &dialog, &QDialog::reject);
    connect(exportBtn, &QPushButton::clicked, &dialog, [&] {
      shouldExport = true;
      dialog.accept();
    });

    dialog.exec();
    if (shouldExport) {
      exportDiagnosticFeedbackInteractive(true);
    }
  }

  void setChannelSnapshotErrorForTest(int role, const QString &error) {
    Snapshot *target = nullptr;
    switch (static_cast<CameraRole>(role)) {
    case CameraRole::Scene:
      target = &sceneSnapshot_;
      break;
    case CameraRole::LeftEye:
      target = &eyeSnapshot_;
      break;
    case CameraRole::RightEye:
      target = &rightEyeSnapshot_;
      break;
    }
    if (target == nullptr) {
      return;
    }
    target->hasFrame = false;
    target->error = error.toStdString();
    refreshStatus();
    update();
  }

  [[nodiscard]] QString cameraRowErrorTextForTest(int role) const {
    return cameraRowErrorText(static_cast<CameraRole>(role));
  }

  [[nodiscard]] bool bannerFeedbackButtonVisibleForTest() const {
    return bannerFeedbackButtonVisible();
  }

  [[nodiscard]] QRectF infoFeedbackButtonRectForTest() const {
    return infoFeedbackButtonRect(panelTop(Panel::Info));
  }

  [[nodiscard]] QString actionFeedbackTextForTest() const {
    return actionFeedback_;
  }

  void setSubjectIdForTest(const QString &subjectId) {
    currentSubjectId_ = etcap::sanitizeSessionToken(subjectId);
  }

  [[nodiscard]] QString subjectIdForTest() const {
    return currentSubjectId_;
  }

  void suppressSubjectIdPromptForTest(bool suppress) {
    subjectIdPromptSuppressedForTest_ = suppress;
  }

  void resetPanelAnimationForTest() {
    resetPanelAnimation();
    update();
  }

  [[nodiscard]] bool settingsPanelOpenForTest() const {
    return panel_ == Panel::Settings;
  }

  void openInfoForTest() {
    showPanel(Panel::Info);
    refreshStatus();
    update();
  }

  [[nodiscard]] bool infoPanelOpenForTest() const {
    return panel_ == Panel::Info;
  }

  [[nodiscard]] QString softwareVersionForTest() const {
    return softwareInformationText();
  }

  [[nodiscard]] int gazeTrailSampleCountForTest() const {
    return static_cast<int>(mappedGazeTrail_.size());
  }

  [[nodiscard]] std::uint64_t gazeTrailGenerationForTest() const {
    return mappedGazeTrail_.generation();
  }

  [[nodiscard]] int gazeTrailDurationMsForTest() const {
    return static_cast<int>(etcap::kOrganicGazeTrailDurationMs);
  }

  [[nodiscard]] int gazeTrailPeakAlphaForTest() const {
    return qRound(etcap::kOrganicGazeMaximumAlpha * 255.0);
  }

  [[nodiscard]] QColor gazeColor() const {
    return gazeColor_;
  }

  void setGazeColorChangedHandler(std::function<void(const QColor &)> handler) {
    gazeColorChangedHandler_ = std::move(handler);
  }

  void setGazeColor(const QColor &color, bool persist = true) {
    const QColor resolved =
        color.isValid() ? color : etcap::defaultOrganicGazeColor();
    if (gazeColor_ == resolved) {
      return;
    }
    gazeColor_ = resolved;
    mappedGazeHeatmapCache_.clear();
    if (persist && !settingsPersistenceDisabledForTest_) {
      applicationSettings()->setValue(QString::fromLatin1(kGazeColorSetting),
                                      gazeColor_.name(QColor::HexRgb));
    }
    if (gazeColorChangedHandler_) {
      gazeColorChangedHandler_(gazeColor_);
    }
    settingsFeedback_ = QStringLiteral("注视点颜色：%1")
                            .arg(gazeColor_.name(QColor::HexRgb).toUpper());
    update();
  }

  [[nodiscard]] QRectF gazeColorSwatchRectForTest(int index) const {
    return gazeColorSwatchRect(panelTop(Panel::Settings), index);
  }

  [[nodiscard]] int devicePanelSeparatorCountForTest() const {
    return static_cast<int>(kDevicePanelSeparatorOffsets.size());
  }

  [[nodiscard]] qreal devicePanelSeparatorWidthForTest() const {
    return kDevicePanelSeparatorWidth;
  }

  [[nodiscard]] bool infoModelSelectionVisibleForTest() const {
    return false;
  }

  [[nodiscard]] int infoPanelTopForTest() const {
    return panelTop(Panel::Info);
  }

  [[nodiscard]] int infoPanelHeightForTest() const {
    return panelHeight(Panel::Info);
  }

  [[nodiscard]] QString cameraDriverPostInstallInstructionForTest() const {
    return cameraDriverPostInstallInstruction();
  }

  [[nodiscard]] QString binocularMappingMethodForTest() const {
    return binocularMappingMethodName(binocularMappingMethod_);
  }

  void setDeveloperModeForTest(bool enabled) {
    settingsPersistenceDisabledForTest_ = true;
    setDeveloperMode(enabled);
  }

  [[nodiscard]] bool developerModeForTest() const {
    return developerMode_;
  }

  [[nodiscard]] bool deviceActionVisibleForTest() const {
    return true;
  }

  [[nodiscard]] bool devicePanelOpenForTest() const {
    return panel_ == Panel::Device;
  }

  [[nodiscard]] int devicePanelHeightForTest() const {
    return panelHeight(Panel::Device);
  }

  [[nodiscard]] QString devicePanelTitleForTest() const {
    return panelTitle(Panel::Device);
  }

  [[nodiscard]] bool sceneStatusTextVisibleForTest() const {
    return sceneStatusTextVisible();
  }

  void openDeviceForTest() {
    showPanel(Panel::Device);
    refreshStatus();
    update();
  }

  void setDriverDevicesForTest(std::vector<etcap::CameraDriverDeviceInfo> devices) {
    driverDevicesInjectedForTest_ = true;
    setDriverDevices(std::move(devices));
    update();
  }

  void completeNativeDeviceScanForTest(std::vector<etcap::CameraDriverDeviceInfo> devices,
                                       std::vector<etcap::CameraDeviceInfo> visibleCameras) {
    const bool wasActive = std::exchange(active_, true);
    std::promise<CameraDeviceRefreshResult> scan;
    CameraDeviceRefreshResult result;
    result.driverScanComplete = true;
    result.nativeDirectShow = true;
    result.driverDevices = std::move(devices);
    result.cameraDevices = std::move(visibleCameras);
    scan.set_value(std::move(result));
    auto previousScan = std::exchange(deviceRefreshFuture_, scan.get_future());
    const auto previousGeneration = std::exchange(deviceRefreshFutureGeneration_,
                                                  deviceRefreshGeneration_);
    pollBackgroundDeviceRefresh();
    active_ = wasActive;
    deviceRefreshFuture_ = std::move(previousScan);
    deviceRefreshFutureGeneration_ = previousGeneration;
    refreshStatus();
  }

  [[nodiscard]] QString completeRecordingPackageForTest(const QString &activePath,
                                                        const QString &finishedPath,
                                                        bool saved) {
    const bool wasActive = std::exchange(active_, true);
    const QString previousPath = std::exchange(recordingPath_, activePath);
    PackagingCompletion completion;
    completion.result.ok = saved;
    completion.result.xdcPath = std::filesystem::path(finishedPath.toStdWString());
    completion.result.outputDirectory = completion.result.xdcPath.parent_path();
    completion.result.retainedSessionPath = completion.result.outputDirectory;
    completion.result.error = saved ? QString() : QStringLiteral("Synthetic write failure");
    completion.summary.durationMs = 3661234;
    completion.summary.channels = {{QStringLiteral("前视相机"), 1827},
                                   {QStringLiteral("右近眼相机"), 14597}};
    {
      std::lock_guard<std::mutex> lock(packagingMutex_);
      packagingCompleted_.push_back(std::move(completion));
    }
    pollPackaging(false);
    active_ = wasActive;
    return std::exchange(recordingPath_, previousPath);
  }

  void selectDriverDeviceForTest(const QString &key) {
    selectDriverDevice(key);
  }

  [[nodiscard]] bool cameraDriverControlsVisibleForTest() const {
    return false;
  }

  [[nodiscard]] bool cameraDriverInstallAvailableForTest() const {
    return cameraDriverInstallAvailable();
  }

  [[nodiscard]] QString cameraDriverStatusForTest() const {
    return cameraDriverStatusText();
  }

  [[nodiscard]] QString cameraDriverDeviceLabelForTest() const {
    return driverDeviceSelectionLabel();
  }

  [[nodiscard]] QString cameraDriverTargetVersionForTest() const {
    return cameraDriverTargetVersion();
  }

  [[nodiscard]] QString selectedDriverDeviceKeyForTest() const {
    return selectedDriverDeviceKey_;
  }

  void suppressCameraDriverGuidanceDialogsForTest(bool suppress) {
    driverGuidanceDialogsSuppressedForTest_ = suppress;
    driverGuidancePromptCountForTest_ = 0;
    driverGuidancePromptedDeviceKeys_.clear();
  }

  [[nodiscard]] bool cameraDriverGuidanceRequiredForTest() const {
    return cameraDriverDeviceNeedingGuidance() != nullptr;
  }

  void checkCameraDriverGuidanceForTest(bool manualRefresh) {
    maybeGuideCameraDriverInstall(manualRefresh, true);
  }

  [[nodiscard]] int cameraDriverGuidancePromptCountForTest() const {
    return driverGuidancePromptCountForTest_;
  }

  void setCameraStreamsPausedForDriverInstallForTest(bool paused) {
    streamsPausedForDriverInstall_ = paused;
  }

  [[nodiscard]] bool cameraStreamsPausedForDriverInstallForTest() const {
    return streamsPausedForDriverInstall_;
  }

  void setCameraReadinessForTest(bool ready) {
    eyeSnapshot_.hasFrame = ready;
    rightEyeSnapshot_.hasFrame = ready;
    sceneSnapshot_.hasFrame = ready;
  }

  [[nodiscard]] bool cameraReadinessForTest() const {
    return eyeSnapshot_.hasFrame || rightEyeSnapshot_.hasFrame || sceneSnapshot_.hasFrame;
  }

  [[nodiscard]] bool reloadDemoPlaybackForTest() {
    loadDemoPlayback();
    refreshStatus();
    update();
    return demoPlaybackLoaded_ && sceneSnapshot_.hasFrame &&
           eyeSnapshot_.hasFrame && rightEyeSnapshot_.hasFrame;
  }

  void pauseCameraStreamsForDriverInstallForTest() {
    pauseStreamsForDriverInstall();
  }

  void setCameraDriverInstallAwaitingRefreshForTest(bool awaitingRefresh) {
    driverInstallAwaitingRefresh_ = awaitingRefresh;
  }

  [[nodiscard]] bool cameraDriverInstallAwaitingRefreshForTest() const {
    return driverInstallAwaitingRefresh_;
  }

  void refreshDevicesForTest() {
    refreshDevices();
    driverInstallAwaitingRefresh_ = false;
    applyCameraConfiguration(true);
    resumeStreamsAfterDriverInstallPause();
    if (driverGuidanceDialogsSuppressedForTest_) {
      maybeGuideCameraDriverInstall(true, true);
    }
  }

  [[nodiscard]] bool activationWorkStartedForTest() const {
    return activationWorkStarted_;
  }

  void setCameraDevicesForTest(std::vector<etcap::CameraDeviceInfo> devices) {
    cameraDevicesInjectedForTest_ = true;
    cameraDevices_ = std::move(devices);
    applyCameraConfiguration(false);
    update();
  }

  void setCameraProfilesForTest(const QString &deviceKey,
                                std::vector<etcap::CameraStreamProfile> profiles) {
    cameraProfilesByDeviceKey_.insert(deviceKey, std::move(profiles));
    applyCameraConfiguration(false);
    update();
  }

  void selectCameraProfileForTest(int role, const QString &deviceKey, const QString &profileKey) {
    const CameraRole cameraRole = role <= 0 ? CameraRole::Scene
                                            : (role == 1 ? CameraRole::LeftEye : CameraRole::RightEye);
    selectCamera(cameraRole, deviceKey, profileKey);
  }

  [[nodiscard]] CameraSpec cameraSpecForRoleForTest(int role) const {
    const CameraRole cameraRole = role <= 0 ? CameraRole::Scene
                                            : (role == 1 ? CameraRole::LeftEye : CameraRole::RightEye);
    return cameraSpecForRole(cameraRole);
  }

  [[nodiscard]] QString cameraSelectionSummaryForTest(int role) const {
    const CameraRole cameraRole = role <= 0 ? CameraRole::Scene
                                            : (role == 1 ? CameraRole::LeftEye : CameraRole::RightEye);
    return cameraSelectionSummary(cameraRole);
  }

  [[nodiscard]] QString cameraRowDeviceLabelForTest(int role) const {
    const CameraRole cameraRole = role <= 0 ? CameraRole::Scene
                                            : (role == 1 ? CameraRole::LeftEye : CameraRole::RightEye);
    return cameraRole == CameraRole::Scene ? cameraSelectionLabel(cameraRole)
                                           : eyeCameraAssignmentLabel(cameraRole);
  }

  void setBinocularModeForTest(bool enabled) {
    settingsPersistenceDisabledForTest_ = true;
    setBinocularMode(enabled);
  }

  [[nodiscard]] bool binocularModeForTest() const {
    return binocularMode_;
  }

  [[nodiscard]] bool rightEyeCameraEnabledForTest() const {
    return rightEye_.enabled();
  }

  void swapEyeChannelsForTest() {
    settingsPersistenceDisabledForTest_ = true;
    swapEyeChannels();
  }

  [[nodiscard]] bool eyeChannelsSwappedForTest() const {
    return eyeChannelsSwapped_;
  }

  void setPupilLabsBinocularModelForTest(const etcap::BinocularGazeModel &model) {
    binocularGazeModel_ = model;
    pupilLabsBinocularPipeline_.setModel(model);
    latestPupilLabsUpdate_ = etcap::PupilLabsGazeUpdate{};
  }

  void pushPupilLabsObservationForTest(
      const etcap::BinocularEyeObservation &observation) {
    processPupilLabsUpdates(pupilLabsBinocularPipeline_.push(observation));
  }

  [[nodiscard]] QString pupilLabsUpdateKindForTest() const {
    switch (latestPupilLabsUpdate_.kind) {
    case etcap::PupilLabsGazeUpdateKind::Binocular:
      return QStringLiteral("binocular");
    case etcap::PupilLabsGazeUpdateKind::MonocularFallback:
      return QStringLiteral("monocular_fallback");
    case etcap::PupilLabsGazeUpdateKind::Rejected:
      return QStringLiteral("rejected");
    }
    return QStringLiteral("rejected");
  }

  void installCalibrationModelsForTest() {
    calibrationComparison_ = etcap::ModelComparison{};
    calibrationComparison_.mapT6.report.valid = true;
    calibrationComparison_.mapT6.report.validationP95ErrorPx = 12.50;
    calibrationComparison_.mapT6.report.validationP95AngularErrorDeg = 1.25;
    calibrationComparison_.quadratic.report.valid = true;
    calibrationComparison_.quadratic.report.validationP95ErrorPx = 25.00;
    calibrationComparison_.quadratic.report.validationP95AngularErrorDeg = 2.50;
    calibrationComparison_.selected = etcap::CalibrationModel::MapT6;
    activeCalibrationModel_ = calibrationComparison_.selected;
    binocularGazeModel_.valid = true;
    binocularGazeModel_.meanPixelErrorPx = 11.00;
    binocularGazeModel_.p95PixelErrorPx = 14.00;
    binocularGazeModel_.pixelErrorSampleCount = 45;
    binocularGazeModel_.meanAngularErrorDeg = 1.10;
    cyclopeanQuadraticModel_ = etcap::CyclopeanQuadraticModel{};
    cyclopeanQuadraticModel_.valid = true;
    cyclopeanQuadraticModel_.eyes[0].report.valid = true;
    cyclopeanQuadraticModel_.eyes[0].report.validationP95ErrorPx = 7.50;
    cyclopeanQuadraticModel_.eyes[0].report.validationP95AngularErrorDeg = 0.75;
    cyclopeanQuadraticModel_.eyes[1].report.valid = true;
    cyclopeanQuadraticModel_.eyes[1].report.validationP95ErrorPx = 15.00;
    cyclopeanQuadraticModel_.eyes[1].report.validationP95AngularErrorDeg = 1.50;
    cyclopeanQuadraticModel_.mapping.report.valid = true;
    cyclopeanQuadraticModel_.mapping.report.validationP95ErrorPx = 6.50;
    cyclopeanQuadraticModel_.mapping.report.validationP95AngularErrorDeg = 0.65;
    refreshStatus();
    update();
  }

  void showDisconnectedBannerForTest() {
    clearTransientNotification();
    recordingWearerConfirmationPending_ = false;
    showTransientNotification(etcap::missingCameraBannerText(
        false, false, false, binocularMode_));
    update();
  }

  void showCompletedMappedGazeForTest(const QPointF &point) {
    installCalibrationModelsForTest();
    calibrationRunState_ = CalibrationRunState::Completed;
    calibrationStatusText_.clear();
    showGaze_ = true;
    mappedGazeValid_ = true;
    if (scenePreviewImage_.isNull()) {
      scenePreviewImage_ = QImage(1088, 700, QImage::Format_RGB32);
      scenePreviewImage_.fill(QColor("#101011"));
    }
    mappedGazePoint_ =
        QPointF(point.x() / 1088.0 * scenePreviewImage_.width(),
                point.y() / 700.0 * scenePreviewImage_.height());
    cyclopeanQuadraticPrediction_ = etcap::CyclopeanQuadraticLivePrediction{};
    cyclopeanQuadraticPrediction_.valid = true;
    cyclopeanQuadraticPrediction_.point = mappedGazePoint_;
    cyclopeanQuadraticPrediction_.eyeValid = {true, true};
    mappedGazeStatus_ = QStringLiteral("测试 gaze：%1, %2")
                            .arg(mappedGazePoint_.x(), 0, 'f', 0)
                            .arg(mappedGazePoint_.y(), 0, 'f', 0);
    mappedGazeSource_ = QStringLiteral("test");
    (void)updateMappedGazeTrail(mappedGazePoint_);
    refreshStatus();
    update();
  }

  [[nodiscard]] bool recordingForTest() const {
    return recording_;
  }

  [[nodiscard]] QRectF recordingDurationRectForTest() const {
    return recordingDurationRect();
  }

  [[nodiscard]] QRectF recordingStopTooltipRectForTest() const {
    return actionTooltipRect(Action::Record, true, 100);
  }

  [[nodiscard]] QRectF diagnosticsRectForTest() const {
    return diagnosticsRect();
  }

  [[nodiscard]] QString diagnosticsTextForTest() const {
    return diagnosticsLines().join(QLatin1Char('\n'));
  }

  [[nodiscard]] QRectF notificationBarRectForTest() const {
    return notificationBarRect(recordingWearerConfirmationPending_);
  }

  [[nodiscard]] QString recordingDurationFontFamilyForTest() const {
    return recordingDurationFontFamily();
  }

  [[nodiscard]] int recordingDurationFontPixelSizeForTest() const {
    return recordingDurationFontPixelSize();
  }

  [[nodiscard]] QString recordingDurationTextColorForTest() const {
    return recordingDurationTextColorName();
  }

  [[nodiscard]] bool recordingWearerConfirmationVisibleForTest() const {
    return recordingWearerConfirmationPending_;
  }

  [[nodiscard]] QString recordingWearerConfirmationTextForTest() const {
    return recordingWearerConfirmationPending_ ? recordingWearerConfirmationText() : QString();
  }

  [[nodiscard]] QString statusNotificationTextForTest() const {
    return currentNotificationText();
  }

  void failNextRecordingStartForTest() {
    recordingStartFailureForTest_ = true;
  }

  void invalidateQuadraticModelForTest() {
    calibrationComparison_.quadratic.report.valid = false;
    calibrationComparison_.quadratic.report.failureReason = QStringLiteral("测试：二次模型无效");
    update();
  }

  void showCalibrationFailureForTest() {
    failCalibration(QStringLiteral("测试：没有可用的校准模型"));
    refreshStatus();
    update();
  }

  void restartNearEyeProcessorForTest() {
    startNearEyeProcessor();
  }

  void configureBinocularMappingArtifactsForTest(bool geometryValid,
                                                  bool cyclopeanValid) {
    binocularMode_ = true;
    activeCalibrationModel_ = etcap::CalibrationModel::None;
    calibrationComparison_ = etcap::ModelComparison{};
    binocularGazeModel_ = etcap::BinocularGazeModel{};
    binocularGazeModel_.valid = geometryValid;
    cyclopeanQuadraticModel_ = etcap::CyclopeanQuadraticModel{};
    cyclopeanQuadraticModel_.valid = cyclopeanValid;
  }

  [[nodiscard]] bool hasAnyCalibrationArtifactForTest() const {
    return hasAnyCalibrationArtifact();
  }

  void showCalibrationEyeModelFreezeFailureForTest() {
    failCalibrationEyeModelFreeze(
        QStringLiteral("测试：无法锁定当前近眼 3D 眼球模型"));
  }

  void setEyeModelSlipWarningForTest(bool leftWarning, bool rightWarning,
                                     double candidateOffsetMm,
                                     double maxCompensationMm) {
    calibrationRunState_ = CalibrationRunState::Completed;
    nearEyeResult_.eyeModelValid = leftWarning;
    nearEyeResult_.eyeModel.valid = leftWarning;
    nearEyeResult_.eyeModel.calibrationReferenceActive = leftWarning;
    nearEyeResult_.eyeModel.calibrationModelSlipWarning = leftWarning;
    nearEyeResult_.eyeModel.calibrationModelCandidateOffsetMm = candidateOffsetMm;
    nearEyeResult_.eyeModel.calibrationModelMaxCompensationMm = maxCompensationMm;
    nearEyeResult_.eyeModel.calibrationModelSlipWarningThresholdMm =
        pye3d::Pye3dConfig{}.stabilizedModelSlipWarningThresholdMm;
    rightNearEyeResult_.eyeModelValid = rightWarning;
    rightNearEyeResult_.eyeModel.valid = rightWarning;
    rightNearEyeResult_.eyeModel.calibrationReferenceActive = rightWarning;
    rightNearEyeResult_.eyeModel.calibrationModelSlipWarning = rightWarning;
    rightNearEyeResult_.eyeModel.calibrationModelCandidateOffsetMm = candidateOffsetMm;
    rightNearEyeResult_.eyeModel.calibrationModelMaxCompensationMm = maxCompensationMm;
    rightNearEyeResult_.eyeModel.calibrationModelSlipWarningThresholdMm =
        pye3d::Pye3dConfig{}.stabilizedModelSlipWarningThresholdMm;
  }

  [[nodiscard]] QString activeCalibrationModelForTest() const {
    return displayCalibrationModelName(activeCalibrationModel_);
  }

  [[nodiscard]] QString calibrationDiagnosticsForTest() const {
    return activeCalibrationDiagnosticText();
  }

  [[nodiscard]] QString calibrationStageForTest() const {
    return stage_;
  }

  [[nodiscard]] QString calibrationCollectionStatusForTest() const {
    return calibrationStatusText_;
  }

  void setCalibrationGateLogPathForTest(const QString &path) {
    calibrationGateLogPath_ = QFileInfo(path).absoluteFilePath();
  }

  void updateCalibrationGateStatusForTest(int pointIndex, int samplesForPoint,
                                          const QString &detail) {
    updateCalibrationStatus(pointIndex, samplesForPoint, detail);
  }

  void setDisplaySettingForTest(int settingIndex, bool enabled) {
    setDisplaySetting(settingIndex, enabled);
    update();
  }

  [[nodiscard]] bool displaySettingForTest(int settingIndex) const {
    return displaySetting(settingIndex);
  }

  void setOverlayOpacityForTest(int opacity) {
    setOverlayOpacity(opacity);
    update();
  }

  [[nodiscard]] int overlayOpacityForTest() const {
    return overlayOpacity_;
  }

  [[nodiscard]] QString eyeImageSizeSettingLabelForTest() const {
    return eyeImageSizeSettingLabel();
  }

  [[nodiscard]] QString nearEyeDetectionOpacitySettingLabelForTest() const {
    return nearEyeDetectionOpacitySettingLabel();
  }

  [[nodiscard]] QRectF saveLocationLabelRectForTest() const {
    return saveLocationLabelRect(panelTop(Panel::Settings));
  }

  [[nodiscard]] QRectF saveLocationAddressRectForTest() const {
    return saveLocationAddressRect(panelTop(Panel::Settings));
  }

  [[nodiscard]] bool saveLocationHoveredForTest() const {
    return saveLocationHovered_;
  }

  [[nodiscard]] QString saveLocationAddressColorForTest() const {
    return saveLocationAddressColorName(saveLocationHovered_);
  }

  [[nodiscard]] bool interactiveCursorIsPointingForTest() const {
    return cursor().shape() == Qt::PointingHandCursor;
  }

  [[nodiscard]] bool calibrationOverlayOpenForTest() const {
    return calibrationPreparationDialog_ != nullptr && calibrationPreparationDialog_->isVisible();
  }

  [[nodiscard]] bool calibrationAnimationReadyForTest() const {
    return calibrationPreparationDialog_ != nullptr && calibrationPreparationDialog_->animationReady();
  }

  void showScreenCalibrationPhaseForTest() {
    if (calibrationPreparationDialog_ != nullptr) {
      calibrationPreparationDialog_->showScreenCalibrationPhaseForTest();
    }
  }

  [[nodiscard]] QString calibrationInstructionForTest() const {
    return calibrationPreparationDialog_ != nullptr ? calibrationPreparationDialog_->instructionForTest() : QString();
  }

  void startCalibrationFromPreparationForTest() {
    if (calibrationPreparationDialog_ == nullptr) {
      return;
    }
    calibrationStartAllowedForTest_ = true;
    auto *button = calibrationPreparationDialog_->findChild<QPushButton *>(
        QStringLiteral("calibrationStartButton"));
    if (button != nullptr) {
      button->click();
    }
    calibrationStartAllowedForTest_ = false;
  }

  [[nodiscard]] bool calibrationTargetFullScreenForTest() const {
    return calibrationRunning() && calibrationTargetWindow_.isVisible() &&
           calibrationTargetWindow_.isFullScreen();
  }

  void cancelCalibrationForTest() {
    cancelCalibration();
  }

  void closeCalibrationPreparationForTest() {
    if (calibrationPreparationDialog_ != nullptr) {
      calibrationPreparationDialog_->close();
    }
  }

  void setRecordingOutputRootForTest(const QString &path) {
    outputRoot_ = QDir::toNativeSeparators(path);
  }

  [[nodiscard]] QString recordingOutputRootForPlayback() const {
    return outputRoot_;
  }

  void movePointerForTest(const QPointF &point) {
    QMouseEvent event(QEvent::MouseMove, point, point, Qt::NoButton, Qt::NoButton, Qt::NoModifier);
    mouseMoveEvent(&event);
  }

  void clickAtForTest(const QPointF &point) {
    QMouseEvent press(QEvent::MouseButtonPress, point, point, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    mousePressEvent(&press);
    QMouseEvent release(QEvent::MouseButtonRelease, point, point, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    mouseReleaseEvent(&release);
  }

  void dragPointerForTest(const QPointF &from, const QPointF &to) {
    QMouseEvent press(QEvent::MouseButtonPress, from, from, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    mousePressEvent(&press);
    QMouseEvent move(QEvent::MouseMove, to, to, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    mouseMoveEvent(&move);
    QMouseEvent release(QEvent::MouseButtonRelease, to, to, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    mouseReleaseEvent(&release);
  }

protected:
  void paintEvent(QPaintEvent *) override {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    beginCanvas(painter, color("#000000"));

    drawScenePreview(painter);
    drawCameraCard(painter);
    drawDiagnostics(painter);
    drawStatus(painter);
    drawRealWorldCalibrationOverlay(painter);
    drawApplicationLicenseWarning(painter);
    drawControls(painter);
    drawPanel(painter);
  }

  void resizeEvent(QResizeEvent *event) override {
    CanvasPage::resizeEvent(event);
    layoutRecordingConfirmationButtons();
    layoutRealWorldCalibrationButtons();
  }

  void mouseMoveEvent(QMouseEvent *event) override {
    const QPointF point = designPoint(event->position());
    const QPointF railPoint = rightRailDesignPoint(event->position());
    if (draggingOverlayOpacity_) {
      setOverlayOpacityFromPoint(railPoint);
      update();
      return;
    }
    if (draggingEyePreviewSize_) {
      setEyePreviewScaleFromPoint(railPoint);
      update();
      return;
    }
    const Action next = hitAction(railPoint);
    const bool nextHoverValid = isActionHit(railPoint, next);
    const bool nextSaveLocationHovered =
        panel_ == Panel::Settings &&
        saveLocationRect(panelTop(Panel::Settings)).contains(railPoint);
    const bool nextGazeColorHovered =
        panel_ == Panel::Settings &&
        gazeColorSwatchAt(railPoint, panelTop(Panel::Settings)) >= 0;
    const bool nextInfoFeedbackHovered =
        panel_ == Panel::Info &&
        infoFeedbackButtonRect(panelTop(Panel::Info)).contains(railPoint);
    const bool nextBannerFeedbackHovered =
        bannerFeedbackButtonVisible() &&
        activeBannerButtonRect().contains(point);
    if (next != hoveredAction_ || nextHoverValid != hoverValid_ ||
        nextSaveLocationHovered != saveLocationHovered_ ||
        nextGazeColorHovered != gazeColorHovered_ ||
        nextInfoFeedbackHovered != infoFeedbackHovered_ ||
        nextBannerFeedbackHovered != bannerFeedbackHovered_) {
      hoveredAction_ = next;
      hoverValid_ = nextHoverValid;
      saveLocationHovered_ = nextSaveLocationHovered;
      gazeColorHovered_ = nextGazeColorHovered;
      infoFeedbackHovered_ = nextInfoFeedbackHovered;
      bannerFeedbackHovered_ = nextBannerFeedbackHovered;
      refreshInteractiveCursor();
      update();
    }
  }

  void mouseReleaseEvent(QMouseEvent *event) override {
    if (event->button() == Qt::LeftButton) {
      draggingOverlayOpacity_ = false;
      draggingEyePreviewSize_ = false;
    }
  }

  void leaveEvent(QEvent *event) override {
    CanvasPage::leaveEvent(event);
    hoveredAction_ = Action::Info;
    hoverValid_ = false;
    saveLocationHovered_ = false;
    gazeColorHovered_ = false;
    infoFeedbackHovered_ = false;
    bannerFeedbackHovered_ = false;
    refreshInteractiveCursor();
    update();
  }

  void mousePressEvent(QMouseEvent *event) override {
    if (event->button() != Qt::LeftButton) {
      return;
    }
    const QPointF point = designPoint(event->position());
    if (recordingWearerConfirmationPending_ &&
        notificationBarRect(true).contains(point)) {
      return;
    }
    if (bannerFeedbackButtonVisible() &&
        activeBannerButtonRect().contains(point)) {
      if (legacyDriverRestoreNeeded()) {
        runOneClickRestoreUvcDriver();
      } else {
        exportDiagnosticFeedbackInteractive(false);
      }
      return;
    }
    const QPointF railPoint = rightRailDesignPoint(event->position());
    if (handlePanelClick(railPoint)) {
      return;
    }
    const Action action = hitAction(railPoint);
    if (isActionHit(railPoint, action)) {
      execute(action);
      return;
    }
    if (panel_ != Panel::None) {
      closePanel();
      refreshStatus();
      update();
    }
  }

private:
  [[nodiscard]] std::unique_ptr<QSettings> applicationSettings() const {
    if (!settingsFileForTest_.isEmpty()) {
      return std::make_unique<QSettings>(settingsFileForTest_, QSettings::IniFormat);
    }
    return std::make_unique<QSettings>(QString::fromLatin1(kSettingsOrganization),
                                       QString::fromLatin1(kSettingsApplication));
  }

  QRect designRectToWidgetRect(const QRectF &designRect) const {
    const qreal scale = canvasScale();
    const QPointF offset = canvasOffset();
    return QRect(qRound(offset.x() + designRect.x() * scale),
                 qRound(offset.y() + designRect.y() * scale),
                 std::max(1, qRound(designRect.width() * scale)),
                 std::max(1, qRound(designRect.height() * scale)));
  }

  void initializeRecordingConfirmationButtons() {
    recordingConfirmButton_ = new QPushButton(QStringLiteral("是"), this);
    recordingConfirmButton_->setObjectName(QStringLiteral("recordingConfirmButton"));
    recordingConfirmButton_->setAccessibleName(QStringLiteral("是"));
    recordingConfirmButton_->setAccessibleDescription(
        QStringLiteral("校准完成后开始正式录制"));
    recordingConfirmButton_->setFocusPolicy(Qt::StrongFocus);
    recordingConfirmButton_->setAutoDefault(false);
    recordingRecalibrateButton_ = new QPushButton(QStringLiteral("否"), this);
    recordingRecalibrateButton_->setObjectName(
        QStringLiteral("recordingRecalibrateButton"));
    recordingRecalibrateButton_->setAccessibleName(QStringLiteral("否"));
    recordingRecalibrateButton_->setAccessibleDescription(
        QStringLiteral("暂不录制并重新进行校准"));
    recordingRecalibrateButton_->setFocusPolicy(Qt::StrongFocus);
    recordingRecalibrateButton_->setAutoDefault(false);
    connect(recordingConfirmButton_, &QPushButton::clicked, this,
            [this] { resolveRecordingWearerConfirmation(true); });
    connect(recordingRecalibrateButton_, &QPushButton::clicked, this,
            [this] { resolveRecordingWearerConfirmation(false); });
    QWidget::setTabOrder(recordingConfirmButton_, recordingRecalibrateButton_);
    setRecordingConfirmationButtonsVisible(false);
  }

  void layoutRecordingConfirmationButtons() {
    if (recordingConfirmButton_ == nullptr || recordingRecalibrateButton_ == nullptr) {
      return;
    }
    recordingConfirmButton_->setGeometry(
        designRectToWidgetRect(notificationConfirmButtonRect()));
    recordingRecalibrateButton_->setGeometry(
        designRectToWidgetRect(notificationRecalibrateButtonRect()));
    const qreal scale = canvasScale();
    const int fontPixelSize = std::max(1, qRound(13.0 * scale));
    const int horizontalPadding = std::max(1, qRound(10.0 * scale));
    const int borderRadius = 0;
    QFont buttonFont(QStringLiteral("Noto Sans CJK SC"));
    buttonFont.setPixelSize(fontPixelSize);
    buttonFont.setWeight(QFont::DemiBold);
    buttonFont.setLetterSpacing(QFont::AbsoluteSpacing, 0.2 * canvasScale());
    recordingConfirmButton_->setFont(buttonFont);
    recordingRecalibrateButton_->setFont(buttonFont);
    if (recordingConfirmationFontPixelSize_ != fontPixelSize ||
        recordingConfirmationHorizontalPadding_ != horizontalPadding ||
        recordingConfirmationBorderRadius_ != borderRadius) {
      recordingConfirmButton_->setStyleSheet(
          recordingConfirmButtonStyle(fontPixelSize, horizontalPadding, borderRadius));
      recordingRecalibrateButton_->setStyleSheet(
          recordingRecalibrateButtonStyle(fontPixelSize, horizontalPadding, borderRadius));
      recordingConfirmationFontPixelSize_ = fontPixelSize;
      recordingConfirmationHorizontalPadding_ = horizontalPadding;
      recordingConfirmationBorderRadius_ = borderRadius;
    }
  }

  void initializeRealWorldCalibrationButtons() {
    auto makeBtn = [this](const QString &text, const QString &objName) {
      auto *btn = new QPushButton(text, this);
      btn->setObjectName(objName);
      btn->setFocusPolicy(Qt::StrongFocus);
      btn->setAutoDefault(false);
      btn->setCursor(Qt::PointingHandCursor);
      return btn;
    };
    realWorldNextButton_ = makeBtn(QStringLiteral("确认下一校准点"), QStringLiteral("realWorldNextButton"));
    realWorldFinishButton_ = makeBtn(QStringLiteral("结束校准"), QStringLiteral("realWorldFinishButton"));
    realWorldCancelButton_ = makeBtn(QStringLiteral("取消校准"), QStringLiteral("realWorldCancelButton"));
    connect(realWorldNextButton_, &QPushButton::clicked, this, [this] {
      confirmRealWorldNextPoint();
    });
    connect(realWorldFinishButton_, &QPushButton::clicked, this, [this] {
      finishRealWorldCalibration();
    });
    connect(realWorldCancelButton_, &QPushButton::clicked, this, [this] {
      cancelCalibration();
    });
    updateRealWorldCalibrationButtons();
  }

  void layoutRealWorldCalibrationButtons() {
    if (realWorldNextButton_ == nullptr || realWorldFinishButton_ == nullptr ||
        realWorldCancelButton_ == nullptr) {
      return;
    }
    realWorldNextButton_->setGeometry(designRectToWidgetRect(QRectF(318, 616, 176, 38)));
    realWorldFinishButton_->setGeometry(designRectToWidgetRect(QRectF(510, 616, 140, 38)));
    realWorldCancelButton_->setGeometry(designRectToWidgetRect(QRectF(666, 616, 110, 38)));
    const qreal scale = canvasScale();
    const int fontPx = std::max(10, qRound(13.0 * scale));
    const QString primaryStyle = QStringLiteral(
        "QPushButton { background: #D52B31; color: #FFFFFF; border: none; font-family: 'Noto Sans CJK SC', 'Microsoft YaHei UI'; font-size: %1px; font-weight: 600; }"
        "QPushButton:hover { background: #E63940; }"
        "QPushButton:disabled { background: #2D2D33; color: #707078; }").arg(fontPx);
    const QString finishStyle = QStringLiteral(
        "QPushButton { background: #1D7A46; color: #FFFFFF; border: none; font-family: 'Noto Sans CJK SC', 'Microsoft YaHei UI'; font-size: %1px; font-weight: 600; }"
        "QPushButton:hover { background: #239355; }"
        "QPushButton:disabled { background: #2D2D33; color: #707078; }").arg(fontPx);
    const QString cancelStyle = QStringLiteral(
        "QPushButton { background: #242429; color: #D8D8DE; border: 1px solid #44444C; font-family: 'Noto Sans CJK SC', 'Microsoft YaHei UI'; font-size: %1px; font-weight: 500; }"
        "QPushButton:hover { background: #32323A; color: #FFFFFF; }").arg(fontPx);
    realWorldNextButton_->setStyleSheet(primaryStyle);
    realWorldFinishButton_->setStyleSheet(finishStyle);
    realWorldCancelButton_->setStyleSheet(cancelStyle);
  }

  void updateRealWorldCalibrationButtons() {
    const bool activeRealWorld =
        calibrationRunState_ == CalibrationRunState::WaitingForTarget &&
        calibrationMode_ == CalibrationMode::RealWorld;
    if (realWorldNextButton_ != nullptr) {
      realWorldNextButton_->setVisible(activeRealWorld);
      realWorldNextButton_->setEnabled(activeRealWorld && realWorldAwaitingConfirm_);
      if (activeRealWorld) {
        realWorldNextButton_->raise();
      }
    }
    if (realWorldFinishButton_ != nullptr) {
      realWorldFinishButton_->setVisible(activeRealWorld);
      realWorldFinishButton_->setEnabled(
          activeRealWorld && realWorldCompletedPoints_ >= etcap::kMinimumRealWorldCalibrationPoints);
      if (activeRealWorld) {
        realWorldFinishButton_->raise();
      }
    }
    if (realWorldCancelButton_ != nullptr) {
      realWorldCancelButton_->setVisible(activeRealWorld);
      realWorldCancelButton_->setEnabled(activeRealWorld);
      if (activeRealWorld) {
        realWorldCancelButton_->raise();
      }
    }
    if (activeRealWorld) {
      layoutRealWorldCalibrationButtons();
    }
  }

  void drawRealWorldCalibrationOverlay(QPainter &painter) {
    if (calibrationRunState_ != CalibrationRunState::WaitingForTarget ||
        calibrationMode_ != CalibrationMode::RealWorld) {
      return;
    }
    painter.save();
    const QRectF cardRect(284, 540, 520, 128);
    painter.setBrush(QColor(16, 16, 18, 228));
    painter.setPen(QPen(realWorldAwaitingConfirm_ ? QColor("#30d158") : QColor("#44444c"), 1.5));
    painter.drawRect(cardRect);
    const int currentSamples = calibrationSampleCountForPoint(realWorldPointIndex_);
    setPainterFont(painter, 15, QFont::DemiBold, 0.3);
    if (realWorldAwaitingConfirm_) {
      painter.setPen(QColor("#30d158"));
      painter.drawText(
          QRectF(cardRect.left() + 18, cardRect.top() + 12, cardRect.width() - 36, 26),
          Qt::AlignHCenter | Qt::AlignVCenter,
          QStringLiteral("第 %1 点校准完成！（已完成 %2 点）")
              .arg(realWorldPointIndex_)
              .arg(realWorldCompletedPoints_));
    } else {
      painter.setPen(QColor("#f5f5f7"));
      painter.drawText(
          QRectF(cardRect.left() + 18, cardRect.top() + 12, cardRect.width() - 36, 26),
          Qt::AlignHCenter | Qt::AlignVCenter,
          QStringLiteral("真实世界校准 · 第 %1 点（已完成 %2 点 · 样本 %3/%4）")
              .arg(realWorldPointIndex_)
              .arg(realWorldCompletedPoints_)
              .arg(currentSamples)
              .arg(etcap::kCalibrationSamplesRequiredPerPoint));
    }
    setPainterFont(painter, 11, QFont::Normal, 0.2);
    painter.setPen(QColor("#b8b8c0"));
    const QString subHint = realWorldAwaitingConfirm_
        ? (realWorldCompletedPoints_ >= etcap::kMinimumRealWorldCalibrationPoints
               ? QStringLiteral("请移动标定卡片后点击「确认下一校准点」，或点击「结束校准」生成模型")
               : QStringLiteral("请移动标定卡片后点击「确认下一校准点」（至少完成 %1 点后可结束校准）")
                     .arg(etcap::kMinimumRealWorldCalibrationPoints))
        : (calibrationStatusText_.isEmpty()
               ? QStringLiteral("请被试注视真实世界中的标定圆点卡片中心")
               : calibrationStatusText_);
    painter.drawText(
        QRectF(cardRect.left() + 18, cardRect.top() + 42, cardRect.width() - 36, 24),
        Qt::AlignHCenter | Qt::AlignVCenter,
        QFontMetrics(painter.font()).elidedText(subHint, Qt::ElideRight, static_cast<int>(cardRect.width() - 36)));
    painter.restore();
  }

  void setRecordingConfirmationButtonsVisible(bool visible) {
    if (recordingConfirmButton_ == nullptr || recordingRecalibrateButton_ == nullptr) {
      return;
    }
    if (visible) {
      layoutRecordingConfirmationButtons();
    }
    recordingConfirmButton_->setVisible(visible);
    recordingRecalibrateButton_->setVisible(visible);
    if (visible) {
      recordingConfirmButton_->raise();
      recordingRecalibrateButton_->raise();
      recordingConfirmButton_->setFocus(Qt::OtherFocusReason);
    }
  }

  [[nodiscard]] bool transientNotificationActive() const {
    return !transientNotification_.isEmpty() &&
           transientNotificationElapsed_.isValid() &&
           transientNotificationElapsed_.elapsed() < kTransientNotificationDurationMs;
  }

  [[nodiscard]] QString currentNotificationText() const {
    if (recordingWearerConfirmationPending_) {
      return recordingWearerConfirmationText();
    }
    return transientNotificationActive() ? transientNotification_ : banner_;
  }

  void showTransientNotification(const QString &message) {
    transientNotification_ = message.trimmed();
    if (transientNotification_.isEmpty()) {
      transientNotificationElapsed_.invalidate();
      return;
    }
    transientNotificationElapsed_.restart();
    update();
  }

  void setStickyActionFeedback(const QString &message) {
    actionFeedback_ = message;
    if (actionFeedback_.isEmpty()) {
      stickyActionFeedbackElapsed_.invalidate();
    } else {
      stickyActionFeedbackElapsed_.restart();
    }
  }

  [[nodiscard]] bool stickyActionFeedbackActive() const {
    return !actionFeedback_.isEmpty() &&
           stickyActionFeedbackElapsed_.isValid() &&
           stickyActionFeedbackElapsed_.elapsed() < kStickyActionFeedbackDurationMs;
  }

  [[nodiscard]] bool nativeRecoveryBusy() const {
    return nativeRecoveryFuture_.valid() || nativeRecoveryVerification_.isValid();
  }

  [[nodiscard]] bool usesNativeDirectShow() const {
    return etcap::preferNativeDirectShowCapture() && !driverDevicesInjectedForTest_;
  }

  [[nodiscard]] bool deviceDiscoveryPaused() const {
    return recording_ || calibrationRunning() || nativeRecoveryFuture_.valid();
  }

  [[nodiscard]] bool legacyDriverRestoreNeeded() const {
    return !cameraConfigurationLocked() && !legacyLibusbBlockingDevices_.isEmpty();
  }

  [[nodiscard]] QStringList nativeRecoveryCandidateIds() const {
    QStringList ids;
    for (const auto &device : nativeRecoveryCandidates_) {
      ids.append(etcap::cameraDriverDeviceKey(device));
    }
    ids.sort();
    ids.removeDuplicates();
    return ids;
  }

  [[nodiscard]] bool nativeRecoveryNoticeActive() const {
    return nativeRecoveryNoticeClock_.isValid() &&
           nativeRecoveryNoticeClock_.elapsed() < kNativeRecoveryNoticeMs;
  }

  void setNativeRecoveryNotice(const QString &message) {
    nativeRecoveryNotice_ = message;
    nativeRecoveryNoticeClock_.restart();
    qCInfo(kAppLog).noquote() << QStringLiteral("Native camera recovery: %1").arg(message);
    refreshStatus();
    update();
  }

  [[nodiscard]] QRectF activeBannerButtonRect() const {
    return legacyDriverRestoreNeeded() ? bannerRestoreDriverButtonRect()
                                       : bannerFeedbackButtonRect();
  }

  [[nodiscard]] bool bannerFeedbackButtonVisible() const {
    return !demoMode_ && !recording_ && !recordingWearerConfirmationPending_ &&
           panel_ == Panel::None && renderedPanel_ == Panel::None &&
           pendingPanel_ == Panel::None && !banner_.isEmpty() &&
           !transientNotificationActive();
  }

  void runOneClickRestoreUvcDriver() {
    if (!active_ || demoMode_ || driverDevicesInjectedForTest_ || nativeRecoveryConfirming_ ||
        !legacyDriverRestoreNeeded()) {
      return;
    }
    const QStringList ids = nativeRecoveryCandidateIds();
    if (ids.isEmpty() || ids.size() > kMaxNativeRecoveryTargets) {
      setNativeRecoveryNotice(QStringLiteral("无法确认恢复范围，请只连接当前要恢复的一副眼镜后重试。"));
      return;
    }

    QMessageBox dialog(QMessageBox::Question, QStringLiteral("一键恢复相机驱动"),
                       QStringLiteral("检测到 %1 个眼镜相机设备仍在使用旧版驱动。\n\n"
                                      "只为下列设备重新绑定 Windows 原生驱动，不删除驱动包或修改其他设备。"
                                      "需要你确认 Windows 管理员授权；完成后软件会自动检测新画面。\n\n%2")
                           .arg(ids.size())
                           .arg(legacyLibusbBlockingDevices_.join(QLatin1Char('\n'))),
                       QMessageBox::NoButton, this);
    dialog.setTextFormat(Qt::PlainText);
    dialog.setDetailedText(ids.join(QLatin1Char('\n')));
    auto *later = dialog.addButton(QStringLiteral("暂不恢复"), QMessageBox::RejectRole);
    auto *confirm = dialog.addButton(QStringLiteral("恢复并检测"), QMessageBox::AcceptRole);
    dialog.setDefaultButton(later);
    dialog.setEscapeButton(later);
    nativeRecoveryConfirming_ = true;
    dialog.exec();
    nativeRecoveryConfirming_ = false;
    if (dialog.clickedButton() != confirm || !active_ || cameraConfigurationLocked()) {
      return;
    }
    if (ids != nativeRecoveryCandidateIds()) {
      setNativeRecoveryNotice(QStringLiteral("待恢复设备列表已变化，请重新确认后再试。"));
      return;
    }
    ++deviceRefreshGeneration_;
    ++driverScanGeneration_;
    pauseStreamsForDriverInstall();
    nativeRecoveryFrameFloor_ = etcap::nowSteadySeconds();
    nativeRecoveryTargets_ = ids;
    nativeRecoveryNoticeClock_.invalidate();
    try {
      nativeRecoveryFuture_ = etcap::startNativeCameraRecovery(ids);
    } catch (const std::exception &error) {
      qCWarning(kAppLog).noquote() << "Cannot start native camera recovery:" << error.what();
    }
    if (!nativeRecoveryFuture_.valid()) {
      streamsPausedForDriverInstall_ = false;
      nativeRecoveryTargets_.clear();
      setNativeRecoveryNotice(QStringLiteral("无法启动驱动恢复工具。"));
      beginBackgroundDeviceRefresh(false);
    }
    refreshStatus();
    update();
  }

  void maybePromptLegacyDriverRestore() {
    if (legacyDriverPromptShown_ || !legacyDriverRestoreNeeded() ||
        demoMode_ || driverGuidanceDialogsSuppressedForTest_ || !isVisible() ||
        nativeRecoveryNoticeActive() || QApplication::activeModalWidget() != nullptr) {
      return;
    }
    legacyDriverPromptShown_ = true;
    QTimer::singleShot(0, this, [this] { runOneClickRestoreUvcDriver(); });
  }

  void setNativeRecoveryCandidates(std::vector<etcap::CameraDriverDeviceInfo> devices) {
    nativeRecoveryCandidates_.clear();
    legacyLibusbBlockingDevices_.clear();
    for (auto &device : devices) {
      if (!device.blocksNativeDirectShow || etcap::cameraDriverDeviceKey(device).isEmpty()) {
        continue;
      }
      legacyLibusbBlockingDevices_.append(QStringLiteral("%1 — %2")
          .arg(etcap::cameraDriverDeviceDisplayName(device), device.serviceName));
      nativeRecoveryCandidates_.push_back(std::move(device));
    }
    const QString signature = nativeRecoveryCandidateIds().join(QLatin1Char('|'));
    if (signature.isEmpty()) {
      legacyDriverPromptShown_ = false;
    } else if (signature != lastLoggedLegacyDriverSignature_) {
      qCWarning(kAppLog).noquote()
          << QStringLiteral("Legacy USB bindings eligible for native recovery: %1")
                 .arg(legacyLibusbBlockingDevices_.join(QStringLiteral(", ")));
    }
    lastLoggedLegacyDriverSignature_ = signature;
    maybePromptLegacyDriverRestore();
  }

  void pollNativeDriverRecovery() {
    if (!nativeRecoveryFuture_.valid() ||
        nativeRecoveryFuture_.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) {
      return;
    }
    etcap::NativeCameraRecoveryResult result;
    try {
      result = nativeRecoveryFuture_.get();
    } catch (...) {
      result.error = QStringLiteral("驱动恢复工具没有返回有效结果。");
    }
    streamsPausedForDriverInstall_ = false;
    nativeRecoveryFrameFloor_ = etcap::nowSteadySeconds();
    nativeRecoveryNextFrameCheck_ = nativeRecoveryFrameFloor_;

    using Outcome = etcap::NativeCameraRecoveryOutcome;
    QStringList problems;
    bool needsRestart = false;
    for (std::size_t i = 0; i < result.outcomes.size(); ++i) {
      QString status;
      switch (result.outcomes[i]) {
      case Outcome::Rebound: status = QStringLiteral("已重新绑定"); break;
      case Outcome::AlreadyNative: status = QStringLiteral("已使用原生驱动"); break;
      case Outcome::NeedsRestart:
        status = QStringLiteral("需要重启 Windows");
        needsRestart = true;
        break;
      case Outcome::NoCompatibleDriver: status = QStringLiteral("没有兼容的 Windows 原生驱动"); break;
      case Outcome::DeviceChanged: status = QStringLiteral("设备已拔出或发生变化"); break;
      case Outcome::Failed: status = QStringLiteral("设备重新绑定失败"); break;
      case Outcome::NotAttempted: status = QStringLiteral("未处理的设备"); break;
      }
      if (result.outcomes[i] != Outcome::Rebound && result.outcomes[i] != Outcome::AlreadyNative &&
          !problems.contains(status)) {
        problems.append(status);
      }
      qCInfo(kAppLog).noquote()
          << QStringLiteral("Native camera recovery [%1]: %2")
                 .arg(nativeRecoveryTargets_.value(static_cast<qsizetype>(i)), status);
    }

    if (result.canceled) {
      setNativeRecoveryNotice(QStringLiteral("已取消 Windows 管理员授权，未修改相机驱动。"));
    } else if (!result.error.isEmpty()) {
      setNativeRecoveryNotice(result.error);
    } else if (result.outcomes.size() != static_cast<std::size_t>(nativeRecoveryTargets_.size())) {
      setNativeRecoveryNotice(QStringLiteral("未能确认所有设备的驱动恢复结果。"));
    } else if (!problems.isEmpty()) {
      setNativeRecoveryNotice(needsRestart
          ? QStringLiteral("未确认恢复：%1。重启后软件会重新检测相机。").arg(problems.join(QStringLiteral("；")))
          : QStringLiteral("未确认恢复：%1。").arg(problems.join(QStringLiteral("；"))));
    } else {
      nativeRecoveryVerification_.start();
    }
    if (!nativeRecoveryVerification_.isValid()) {
      nativeRecoveryTargets_.clear();
    }
    // The regular idle scan continues retrying if PnP takes time to expose the streams.
    beginBackgroundDeviceRefresh(false);
  }

  void pollNativeRecoveryFrameVerification() {
    if (!nativeRecoveryVerification_.isValid()) {
      return;
    }
    const double now = etcap::nowSteadySeconds();
    if (now < nativeRecoveryNextFrameCheck_) {
      return;
    }
    nativeRecoveryNextFrameCheck_ = now + 0.25;

    const auto fresh = [this, now](const Snapshot &frame) {
      return etcap::freshNativeRecoveryFrame(frame, nativeRecoveryFrameFloor_, now);
    };
    bool allTargetsDelivering = false;
    if (capturePipelineStarted_ && fresh(sceneSnapshot_) && fresh(eyeSnapshot_) &&
        (!binocularMode_ || fresh(rightEyeSnapshot_))) {
      std::vector<QStringList> owners = {
          usbInstanceOwnersForCapturePath(sceneSnapshot_.directShowDevicePath),
          usbInstanceOwnersForCapturePath(eyeSnapshot_.directShowDevicePath)};
      if (binocularMode_) {
        owners.push_back(usbInstanceOwnersForCapturePath(rightEyeSnapshot_.directShowDevicePath));
      }
      allTargetsDelivering = etcap::nativeRecoveryFramesCoverTargets(nativeRecoveryTargets_, owners);
    }
    if (!allTargetsDelivering && nativeRecoveryVerification_.elapsed() < kNativeRecoveryFrameTimeoutMs) {
      return;
    }
    nativeRecoveryVerification_.invalidate();
    nativeRecoveryTargets_.clear();
    setNativeRecoveryNotice(allTargetsDelivering
        ? QStringLiteral("驱动已恢复，软件已收到各路相机的新画面。")
        : QStringLiteral("还未收到各路相机画面。请重新插拔眼镜 USB，软件会继续检测。"));
  }

  void clearTransientNotification() {
    transientNotification_.clear();
    transientNotificationElapsed_.invalidate();
  }

  void showRecordingFailureNotification(const QString &fallback) {
    showTransientNotification(actionFeedback_.isEmpty() ? fallback : actionFeedback_);
  }

  void loadDeviceSettings() {
    const std::unique_ptr<QSettings> settings = applicationSettings();
    developerMode_ = settings->value(QString::fromLatin1(kDeveloperModeSetting), false).toBool();
    const QColor savedGazeColor(
        settings->value(QString::fromLatin1(kGazeColorSetting)).toString());
    gazeColor_ = savedGazeColor.isValid() ? savedGazeColor
                                          : etcap::defaultOrganicGazeColor();
    showGaze_ = settings->value(QString::fromLatin1(kShowGazeSetting), true).toBool();
    showEyePreview_ = settings->value(QString::fromLatin1(kShowEyePreviewSetting), true).toBool();
    showEyeOverlay_ = showEyePreview_ &&
        settings->value(QString::fromLatin1(kShowEyeOverlaySetting), true).toBool();
    rawRecordingAllowed_ =
        settings->value(QString::fromLatin1(kRawRecordingAllowedSetting), false).toBool();
    eyePreviewScalePercent_ = std::clamp(
        settings->value(QString::fromLatin1(kEyePreviewScaleSetting), 100).toInt(),
        kEyePreviewScaleMinPercent, kEyePreviewScaleMaxPercent);
    overlayOpacity_ = std::clamp(
        settings->value(QString::fromLatin1(kOverlayOpacitySetting), 85).toInt(), 10, 100);
    const QString savedOutputRoot =
        settings->value(QString::fromLatin1(kOutputRootSetting)).toString().trimmed();
    if (!savedOutputRoot.isEmpty()) {
      outputRoot_ = QDir::toNativeSeparators(savedOutputRoot);
    }
    preferredBinocularMode_ =
        settings->value(QString::fromLatin1(kBinocularModeSetting), kDefaultBinocularMode).toBool();
    binocularMode_ = activeHardwareKit_ != etcap::HardwareKit::ProV1 && preferredBinocularMode_;
    eyeChannelsSwapped_ =
        settings->value(QString::fromLatin1(kEyeChannelsSwappedSetting),
                        etcap::kLiteDefaultEyeChannelsSwapped).toBool();
    sceneCameraKey_ = settings->value(QString::fromLatin1(kSceneCameraSetting)).toString();
    sceneCameraProfileKey_ = settings->value(QString::fromLatin1(kSceneCameraProfileSetting)).toString();
    leftEyeCameraKey_.clear();
    rightEyeCameraKey_.clear();
    leftEyeCameraProfileKey_.clear();
    rightEyeCameraProfileKey_.clear();
  }

  void setDeveloperMode(bool enabled) {
    if (developerMode_ == enabled) {
      return;
    }
    developerMode_ = enabled;
    if (!settingsPersistenceDisabledForTest_) {
      applicationSettings()->setValue(QString::fromLatin1(kDeveloperModeSetting), developerMode_);
    }
    if (!developerMode_ && (panel_ == Panel::Device || renderedPanel_ == Panel::Device ||
                            pendingPanel_ == Panel::Device)) {
      closePanel();
    }
    actionFeedback_ = developerMode_ ? QStringLiteral("开发者模式已开启，可在设备菜单中指定相机")
                                    : QStringLiteral("开发者模式已关闭");
    refreshStatus();
    update();
  }

  [[nodiscard]] QString cameraSelectionKey(CameraRole role) const {
    switch (role) {
    case CameraRole::Scene: return sceneCameraKey_;
    case CameraRole::LeftEye: return leftEyeCameraKey_;
    case CameraRole::RightEye: return rightEyeCameraKey_;
    }
    return {};
  }

  [[nodiscard]] QString cameraProfileSelectionKey(CameraRole role) const {
    switch (role) {
    case CameraRole::Scene: return sceneCameraProfileKey_;
    case CameraRole::LeftEye: return leftEyeCameraProfileKey_;
    case CameraRole::RightEye: return rightEyeCameraProfileKey_;
    }
    return {};
  }

  void persistCameraSelection(CameraRole role, const QString &key, const QString &profileKey = {}) {
    std::unique_ptr<QSettings> settings;
    if (!settingsPersistenceDisabledForTest_) {
      settings = applicationSettings();
    }
    switch (role) {
    case CameraRole::Scene:
      sceneCameraKey_ = key;
      sceneCameraProfileKey_ = key.isEmpty() ? QString() : profileKey;
      if (settings) {
        settings->setValue(QString::fromLatin1(kSceneCameraSetting), sceneCameraKey_);
        settings->setValue(QString::fromLatin1(kSceneCameraProfileSetting), sceneCameraProfileKey_);
      }
      break;
    case CameraRole::LeftEye:
      leftEyeCameraKey_ = key;
      leftEyeCameraProfileKey_ = key.isEmpty() ? QString() : profileKey;
      if (settings) {
        settings->setValue(QString::fromLatin1(kLeftEyeCameraSetting), leftEyeCameraKey_);
        settings->setValue(QString::fromLatin1(kLeftEyeCameraProfileSetting), leftEyeCameraProfileKey_);
      }
      break;
    case CameraRole::RightEye:
      rightEyeCameraKey_ = key;
      rightEyeCameraProfileKey_ = key.isEmpty() ? QString() : profileKey;
      if (settings) {
        settings->setValue(QString::fromLatin1(kRightEyeCameraSetting), rightEyeCameraKey_);
        settings->setValue(QString::fromLatin1(kRightEyeCameraProfileSetting), rightEyeCameraProfileKey_);
      }
      break;
    }
  }

  void refreshCameraDevices() {
    if (cameraDevicesInjectedForTest_) {
      return;
    }
    cameraDevices_ =
        demoMode_ ? std::vector<etcap::CameraDeviceInfo>{}
                  : etcap::enumerateCameraDevices();
    QHash<QString, std::vector<etcap::CameraStreamProfile>> refreshedProfiles;
    for (const etcap::CameraDeviceInfo &device : cameraDevices_) {
      const QString key = etcap::cameraDeviceKey(device);
      std::vector<etcap::CameraStreamProfile> profiles = knownLiteProfiles(device);
      const auto cached = cameraProfilesByDeviceKey_.constFind(key);
      if (cached != cameraProfilesByDeviceKey_.cend()) {
        profiles = etcap::mergedCameraStreamProfiles(std::move(profiles), *cached);
      }
      refreshedProfiles.insert(key, std::move(profiles));
    }
    cameraProfilesByDeviceKey_ = std::move(refreshedProfiles);
  }

  void setDriverDevices(std::vector<etcap::CameraDriverDeviceInfo> devices,
                        bool observeConnection = true) {
    const QString retainedKey = selectedDriverDeviceKey_;
    driverDevices_ = std::move(devices);
    if (observeConnection) {
      observeEyeChannelHardwareConnection();
    }

    QSet<QString> connectedKeys;
    for (const etcap::CameraDriverDeviceInfo &device : driverDevices_) {
      connectedKeys.insert(etcap::cameraDriverDeviceKey(device));
    }
    for (auto key = driverGuidancePromptedDeviceKeys_.begin();
         key != driverGuidancePromptedDeviceKeys_.end();) {
      if (connectedKeys.contains(*key)) {
        ++key;
      } else {
        key = driverGuidancePromptedDeviceKeys_.erase(key);
      }
    }

    const auto retained = std::find_if(
        driverDevices_.cbegin(), driverDevices_.cend(), [&retainedKey](const auto &device) {
          return etcap::cameraDriverDeviceKey(device) == retainedKey;
        });
    if (retained != driverDevices_.cend()) {
      selectedDriverDeviceKey_ = retainedKey;
      return;
    }

    const auto needsConfiguration = std::find_if(
        driverDevices_.cbegin(), driverDevices_.cend(), [](const auto &device) {
          return !device.libusbKActive;
        });
    const auto selected = needsConfiguration != driverDevices_.cend()
                              ? needsConfiguration
                              : driverDevices_.cbegin();
    selectedDriverDeviceKey_ = selected == driverDevices_.cend()
                                   ? QString()
                                   : etcap::cameraDriverDeviceKey(*selected);
  }

  void refreshDriverDevices() {
    if (driverDevicesInjectedForTest_) {
      return;
    }
    etcap::CameraDriverEnumerationResult result =
        etcap::enumerateSupportedCameraDriverDevices();
    if (result.complete) {
      setDriverDevices(std::move(result.devices));
    } else {
      actionFeedback_ = QStringLiteral("设备检测失败，软件将自动重试");
    }
  }

  void refreshDevices() {
    refreshCameraDevices();
    refreshDriverDevices();
  }

  void setCameraDevicesFromDiscovery(std::vector<etcap::CameraDeviceInfo> devices) {
    if (cameraDevicesInjectedForTest_) {
      return;
    }
    cameraDevices_ = std::move(devices);
    QHash<QString, std::vector<etcap::CameraStreamProfile>> refreshedProfiles;
    for (const etcap::CameraDeviceInfo &device : cameraDevices_) {
      const QString key = etcap::cameraDeviceKey(device);
      std::vector<etcap::CameraStreamProfile> profiles = knownLiteProfiles(device);
      const auto cached = cameraProfilesByDeviceKey_.constFind(key);
      if (cached != cameraProfilesByDeviceKey_.cend()) {
        profiles = etcap::mergedCameraStreamProfiles(std::move(profiles), *cached);
      }
      refreshedProfiles.insert(key, std::move(profiles));
    }
    cameraProfilesByDeviceKey_ = std::move(refreshedProfiles);
  }

  static void applyDemoVideoFrame(const etcap::PlaybackVideoFrame &frame,
                                  double framesPerSecond, Snapshot *snapshot,
                                  QImage *previewImage,
                                  int rotationDegrees = 0) {
    *snapshot = Snapshot{};
    *previewImage = QImage();
    if (!frame.valid || frame.image.isNull()) {
      return;
    }
    snapshot->fps = framesPerSecond;
    snapshot->sequence = frame.sequence;
    snapshot->width = static_cast<std::uint32_t>(frame.sourceWidth);
    snapshot->height = static_cast<std::uint32_t>(frame.sourceHeight);
    snapshot->hasFrame = true;
    snapshot->error = "DEMO MODE";
    *previewImage = rotationDegrees == 180
                        ? frame.image.mirrored(true, true)
                        : frame.image;
  }

  void loadDemoPlayback() {
    if (!demoMode_ ||
        (demoPlaybackLoaded_ && sceneSnapshot_.hasFrame &&
         eyeSnapshot_.hasFrame && rightEyeSnapshot_.hasFrame)) {
      return;
    }
    demoPlaybackLoaded_ = false;
    if (demoRecordingPaths_.isEmpty()) {
      qWarning("Demo mode found no XDC recording candidates.");
      return;
    }

    QStringList errors;
    for (const QString &sourcePath : std::as_const(demoRecordingPaths_)) {
      etcap::RecordingPlaybackData playback;
      QString error;
      if (!playback.open(std::filesystem::path(sourcePath.toStdWString()), &error)) {
        errors.push_back(QStringLiteral("%1：%2")
                             .arg(QFileInfo(sourcePath).fileName(),
                                  error.isEmpty() ? QStringLiteral("无法打开")
                                                  : error));
        continue;
      }

      etcap::PlaybackFrame frame = playback.representativeFrame(true, &error);
      if (!frame.scene.valid || frame.scene.image.isNull() ||
          !frame.eye.valid || frame.eye.image.isNull() ||
          !frame.rightEye.valid || frame.rightEye.image.isNull()) {
        errors.push_back(QStringLiteral("%1：%2")
                             .arg(QFileInfo(sourcePath).fileName(),
                                  error.isEmpty()
                                      ? QStringLiteral("缺少前视、左眼或右眼画面")
                                      : error));
        continue;
      }

      applyDemoVideoFrame(frame.scene, 0.0, &sceneSnapshot_,
                          &scenePreviewImage_);
      applyDemoVideoFrame(frame.eye, 0.0, &eyeSnapshot_, &eyePreviewImage_,
                          frame.tracking.nearEyeInputRotationDegrees);
      applyDemoVideoFrame(frame.rightEye, 0.0, &rightEyeSnapshot_,
                          &rightEyePreviewImage_,
                          frame.rightTracking.nearEyeInputRotationDegrees);
      scenePreviewSequence_ = sceneSnapshot_.sequence;
      nearEyeResult_ =
          etcap::demoNearEyePreviewResult(frame.tracking, eyePreviewImage_);
      rightNearEyeResult_ = etcap::demoNearEyePreviewResult(
          frame.rightTracking, rightEyePreviewImage_);
      eyePreviewSequence_ = eyeSnapshot_.sequence;
      rightEyePreviewSequence_ = rightEyeSnapshot_.sequence;
      demoPlaybackLoaded_ = sceneSnapshot_.hasFrame &&
                            eyeSnapshot_.hasFrame &&
                            rightEyeSnapshot_.hasFrame;
      if (demoPlaybackLoaded_) {
        qInfo("Demo mode is using recording: %s", qPrintable(sourcePath));
        return;
      }
    }

    qWarning("Demo recording candidates rejected: %s",
             qPrintable(errors.join(QStringLiteral("; "))));
  }

  void beginDeferredActivation() {
    if (!active_ || activationWorkStarted_) {
      return;
    }
    activationWorkStarted_ = true;
    if (demoMode_) {
      refresh();
      return;
    }
    beginBackgroundDeviceRefresh(false);
  }

  void beginBackgroundDeviceRefresh(bool manualRefresh) {
    if (!active_ || demoMode_ || deviceDiscoveryPaused() ||
        deviceRefreshFuture_.valid() || driverScanFuture_.valid()) {
      return;
    }
    if (manualRefresh) {
      // This is an internal restart, not a physical reconnect.  stopNearEyeProcessor()
      // cancels any in-flight round but preserves a successful connection-cycle latch.
      stopNearEyeProcessor();
      stopAllCameraStreams();
      capturePipelineStarted_ = false;
      clearCameraReadiness();
    }
    // A full refresh supersedes any older periodic PnP-only scan.  The old
    // future cannot be cancelled, so its generation prevents a late result
    // from overwriting the newer device state.
    ++driverScanGeneration_;
    const std::uint64_t generation = ++deviceRefreshGeneration_;
    deviceRefreshFutureGeneration_ = generation;
    deviceRefreshWasManual_ = manualRefresh;
    const bool useNativeDirectShow = usesNativeDirectShow();
    if (manualRefresh) {
      actionFeedback_ = QStringLiteral("正在重新检测设备…");
    }
    deviceRefreshFuture_ = std::async(std::launch::async, [useNativeDirectShow] {
      CameraDeviceRefreshResult result;
      try {
        if (useNativeDirectShow) {
          result.nativeDirectShow = true;
          result.driverScanComplete = true;
          result.cameraDevices = etcap::enumerateCameraDevices();
          // A visible scene camera does not rule out a blocked eye camera (or vice versa).
          auto driverResult = etcap::enumerateNativeCameraRecoveryDevices();
          if (driverResult.complete) {
            result.driverDevices = std::move(driverResult.devices);
          } else {
            result.nativeProbeError = driverResult.error.isEmpty()
                                          ? QStringLiteral("PnP scan incomplete")
                                          : std::move(driverResult.error);
          }
          return result;
        }
        etcap::CameraDriverEnumerationResult driverResult =
            etcap::enumerateSupportedCameraDriverDevices();
        result.driverDevices = std::move(driverResult.devices);
        result.driverScanComplete = driverResult.complete;
        result.error = std::move(driverResult.error);
        result.libuvcAccessBlocked =
            !result.driverScanComplete || cameraDriversBlockLibuvc(result.driverDevices);
        if (result.driverScanComplete && !result.libuvcAccessBlocked) {
          result.cameraDevices = etcap::enumerateCameraDevices();
        }
      } catch (const std::exception &error) {
        result.error = QString::fromUtf8(error.what());
      } catch (...) {
        result.error = QStringLiteral("未知的设备枚举错误");
      }
      return result;
    });
  }

  void stopAllCameraStreams() {
    ++captureStartGeneration_;
    if (masterFirstStartFuture_.valid()) {
      masterFirstStartFuture_.wait();
    }
    // Always stop IR eye slaves before RGB Scene master (Pro Master-First reverse order).
    rightEye_.stop();
    eye_.stop();
    scene_.stop();
  }

  void startAllCameraStreams() {
    ++captureStartGeneration_;
    if (masterFirstStartFuture_.valid()) {
      masterFirstStartFuture_.wait();
    }
    if (activeHardwareKit_ == etcap::HardwareKit::OneToThreePro) {
      // Master-First hard sync: start RGB Scene master, wait for first frame + settle,
      // then start IR CAM1 (Left), wait for first frame, then start IR CAM2 (Right).
      const std::uint64_t gen = captureStartGeneration_.load();
      const bool startLeft = eye_.enabled();
      const bool startRight = binocularMode_ && rightEye_.enabled();
      scene_.start();
      masterFirstStartFuture_ = std::async(
          std::launch::async, [this, gen, startLeft, startRight] {
            auto waitFirst = [&](CameraCapture &cap, int timeoutMs) {
              const auto deadline =
                  std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
              while (captureStartGeneration_.load() == gen &&
                     std::chrono::steady_clock::now() < deadline) {
                if (cap.snapshot().hasFrame) {
                  return true;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(25));
              }
              return cap.snapshot().hasFrame;
            };
            (void)waitFirst(scene_, 2000);
            const auto settleEnd =
                std::chrono::steady_clock::now() + std::chrono::milliseconds(350);
            while (captureStartGeneration_.load() == gen &&
                   std::chrono::steady_clock::now() < settleEnd) {
              std::this_thread::sleep_for(std::chrono::milliseconds(25));
            }
            if (captureStartGeneration_.load() != gen) {
              return;
            }
            if (startLeft) {
              eye_.start();
              (void)waitFirst(eye_, 1500);
            }
            if (captureStartGeneration_.load() != gen) {
              return;
            }
            if (startRight) {
              rightEye_.start();
            }
          });
      return;
    }
    scene_.start();
    eye_.start();
    rightEye_.start();
  }

  void startCapturePipeline() {
    if (!active_ || demoMode_ || streamsPausedForDriverInstall_ ||
        driverInstallAwaitingRefresh_ || captureBlockedByDriverMismatch_) {
      return;
    }
    startAllCameraStreams();
    capturePipelineStarted_ = true;
    startNearEyeProcessor();
  }

  void stopCapturePipelineForDriverSafety(const QString &feedback) {
    captureBlockedByDriverMismatch_ = true;
    stopNearEyeProcessor();
    stopAllCameraStreams();
    capturePipelineStarted_ = false;
    clearCameraReadiness();
    actionFeedback_ = feedback;
  }

  void pollBackgroundDeviceRefresh() {
    if (!deviceRefreshFuture_.valid() ||
        deviceRefreshFuture_.wait_for(std::chrono::milliseconds(0)) !=
            std::future_status::ready) {
      return;
    }
    CameraDeviceRefreshResult result;
    try {
      result = deviceRefreshFuture_.get();
    } catch (const std::exception &error) {
      result.error = QString::fromUtf8(error.what());
    } catch (...) {
      result.error = QStringLiteral("未知的设备后台任务错误");
    }
    const bool manualRefresh = deviceRefreshWasManual_;
    if (!active_) {
      return;
    }
    if (deviceRefreshFutureGeneration_ != deviceRefreshGeneration_) {
      beginBackgroundDeviceRefresh(false);
      return;
    }
    // Recording/calibration may have started while enumeration was in flight.
    if (deviceDiscoveryPaused()) {
      return;
    }
    if (!result.driverScanComplete || !result.error.isEmpty()) {
      qCWarning(kAppLog).noquote()
          << QStringLiteral("Device discovery failed (driverScanComplete=%1, error=%2)")
                 .arg(result.driverScanComplete ? 1 : 0)
                 .arg(result.error.isEmpty() ? QStringLiteral("<none>") : result.error);
      if (!capturePipelineStarted_) {
        discoveryFeedback_ = QStringLiteral("设备检测失败，软件将自动重试");
        setStickyActionFeedback(discoveryFeedback_);
      }
      return;
    }

    setCameraDevicesFromDiscovery(std::move(result.cameraDevices));
    if (result.nativeDirectShow) {
      setDriverDevices({}, false);
      setNativeRecoveryCandidates(std::move(result.driverDevices));
      if (!result.nativeProbeError.isEmpty()) {
        qCWarning(kAppLog).noquote() << "Native driver probe:" << result.nativeProbeError;
      }
    } else {
      setNativeRecoveryCandidates({});
      setDriverDevices(std::move(result.driverDevices), false);
    }
    if (result.libuvcAccessBlocked) {
      qCWarning(kAppLog).noquote()
          << QStringLiteral("Capture blocked by driver mismatch (libuvcAccessBlocked=1)");
      stopCapturePipelineForDriverSafety(
          QStringLiteral("相机驱动不兼容，请按提示安装驱动"));
      maybeGuideCameraDriverInstall(manualRefresh, false);
      return;
    }

    const bool currentKitStillBound = capturePipelineStarted_ && cameraBindingsStillPresent();
    const auto kit = hardwareKitPinnedByUser_ || cameraDevicesInjectedForTest_
        ? activeHardwareKit_
        : etcap::autoSelectHardwareKit(cameraDevices_,
              currentKitStillBound ? activeHardwareKit_ : etcap::HardwareKit::Unknown,
              preferredBinocularMode_);
    {
      const auto *matchedEye = etcap::selectBestProV1EyeDevice(cameraDevices_);
      const auto *matchedScene = etcap::selectBestProV1SceneDevice(cameraDevices_);
      QStringList sigParts;
      sigParts.push_back(QStringLiteral("kit=%1").arg(QString::fromLatin1(etcap::hardwareKitName(kit))));
      sigParts.push_back(QStringLiteral("pinned=%1").arg(hardwareKitPinnedByUser_ ? 1 : 0));
      sigParts.push_back(QStringLiteral("eye=%1").arg(
          matchedEye != nullptr
              ? QStringLiteral("%1:%2").arg(matchedEye->vid, 4, 16, QLatin1Char('0')).arg(matchedEye->pid, 4, 16, QLatin1Char('0'))
              : QStringLiteral("none")));
      sigParts.push_back(QStringLiteral("scene=%1").arg(
          matchedScene != nullptr
              ? QStringLiteral("%1:%2").arg(matchedScene->vid, 4, 16, QLatin1Char('0')).arg(matchedScene->pid, 4, 16, QLatin1Char('0'))
              : QStringLiteral("none")));
      for (const auto &dev : cameraDevices_) {
        sigParts.push_back(QStringLiteral("%1:%2:%3")
                               .arg(dev.vid, 4, 16, QLatin1Char('0'))
                               .arg(dev.pid, 4, 16, QLatin1Char('0'))
                               .arg(dev.mjpgProfiles.size()));
      }
      const QString discoverySig = sigParts.join(QLatin1Char('|'));
      if (manualRefresh || discoverySig != lastLoggedDiscoverySignature_) {
        lastLoggedDiscoverySignature_ = discoverySig;
        int builtInSkipped = 0;
        int liteEyeCount = 0;
        bool hasLiteScene = false;
        for (const auto &dev : cameraDevices_) {
          if (etcap::isBuiltInOrVirtualCamera(dev)) {
            ++builtInSkipped;
          }
          if (etcap::isAnyLiteSceneCamera(dev)) {
            hasLiteScene = true;
          }
          if (dev.vid == etcap::kLiteEyeCameraVid && dev.pid == etcap::kLiteEyeCameraPid) {
            ++liteEyeCount;
          }
        }
        qCInfo(kAppLog).noquote()
            << QStringLiteral("Discovery match: total=%1, kit=%2 (pinned=%3), proV1Eye=%4, proV1Scene=%5, liteScene=%6, liteEyes=%7, builtInFiltered=%8")
                   .arg(cameraDevices_.size())
                   .arg(QString::fromLatin1(etcap::hardwareKitName(kit)))
                   .arg(hardwareKitPinnedByUser_ ? 1 : 0)
                   .arg(matchedEye != nullptr
                            ? QStringLiteral("%1:%2 \"%3\"")
                                  .arg(matchedEye->vid, 4, 16, QLatin1Char('0'))
                                  .arg(matchedEye->pid, 4, 16, QLatin1Char('0'))
                                  .arg(QString::fromStdString(matchedEye->product))
                            : QStringLiteral("NONE"))
                   .arg(matchedScene != nullptr
                            ? QStringLiteral("%1:%2 \"%3\"")
                                  .arg(matchedScene->vid, 4, 16, QLatin1Char('0'))
                                  .arg(matchedScene->pid, 4, 16, QLatin1Char('0'))
                                  .arg(QString::fromStdString(matchedScene->product))
                            : QStringLiteral("NONE"))
                   .arg(hasLiteScene ? 1 : 0)
                   .arg(liteEyeCount)
                   .arg(builtInSkipped);
      }
    }
    if (kit == etcap::HardwareKit::Unknown ||
        (cameraDevices_.empty() && !cameraDevicesInjectedForTest_)) {
      if (capturePipelineStarted_) {
        qCWarning(kAppLog).noquote()
            << QStringLiteral("Stopping capture pipeline: kit became Unknown or 0 devices");
        stopNearEyeProcessor();
        stopAllCameraStreams();
        capturePipelineStarted_ = false;
        clearCameraReadiness();
        deactivateMappingForNewWearer();
        observeEyeChannelHardwareConnection();
      }
      if (!legacyLibusbBlockingDevices_.isEmpty()) {
        discoveryFeedback_ =
            QStringLiteral("检测到旧版驱动占用眼镜相机，可在软件内恢复 Windows 原生驱动。");
      } else if (!cameraDevices_.empty()) {
        bool hasLiteScene = false;
        int liteEyeCount = 0;
        QStringList ids;
        for (const auto &dev : cameraDevices_) {
          if (etcap::isAnyLiteSceneCamera(dev)) {
            hasLiteScene = true;
          }
          if (dev.vid == etcap::kLiteEyeCameraVid && dev.pid == etcap::kLiteEyeCameraPid) {
            ++liteEyeCount;
          }
          ids.push_back(QStringLiteral("%1:%2")
                            .arg(dev.vid, 4, 16, QLatin1Char('0'))
                            .arg(dev.pid, 4, 16, QLatin1Char('0'))
                            .toUpper());
        }
        if (hasLiteScene && liteEyeCount == 1 && preferredBinocularMode_) {
          discoveryFeedback_ =
              QStringLiteral("检测到 1 路 Lite 近眼相机，可在相机设置中关闭「双目模式」以单目连接");
        } else {
          discoveryFeedback_ = QStringLiteral("已检测到 %1 路相机 (%2)，请插齐 Pro 或 Lite 眼镜的全部摄像头")
                                   .arg(cameraDevices_.size())
                                   .arg(ids.join(QStringLiteral(", ")));
        }
      } else {
        discoveryFeedback_ = QStringLiteral("等待设备连接，请插好 Pro 或 Lite 眼镜的所有摄像头");
      }
      actionFeedback_ = discoveryFeedback_;
      return;
    }

    driverInstallAwaitingRefresh_ = false;
    streamsPausedForDriverInstall_ = false;
    captureBlockedByDriverMismatch_ = false;
    if (kit != activeHardwareKit_) {
      stopNearEyeProcessor();
      stopAllCameraStreams();
      capturePipelineStarted_ = false;
      const bool targetLiteHighFps =
          hardwareKitPinnedByUser_ ? liteHighFps_ : etcap::isLiteEyeHighFpsEnabled();
      setHardwareKitConfiguration(kit, targetLiteHighFps);
    } else if (currentKitStillBound) {
      // Never restart active cameras just because another kit or webcam appeared.
      return;
    }

    applyCameraConfiguration(true);
    observeEyeChannelHardwareConnection();
    if (!capturePipelineStarted_) {
      startCapturePipeline();
      discoveryFeedback_ = QStringLiteral("已识别 %1，正在启动预览…")
                               .arg(QString::fromLatin1(etcap::hardwareKitDisplayName(kit)));
      actionFeedback_ = discoveryFeedback_;
    }
  }

  void beginBackgroundDriverScan(bool guideAfterScan) {
    if (usesNativeDirectShow()) {
      return;
    }
    driverGuidanceAfterBackgroundScan_ =
        driverGuidanceAfterBackgroundScan_ || guideAfterScan;
    if (!active_ || demoMode_ || deviceDiscoveryPaused() || driverScanFuture_.valid() ||
        deviceRefreshFuture_.valid()) {
      return;
    }
    driverScanFutureGeneration_ = driverScanGeneration_;
    driverScanFuture_ = std::async(std::launch::async, [] {
      return etcap::enumerateSupportedCameraDriverDevices();
    });
  }

  void pollBackgroundDriverScan() {
    if (!driverScanFuture_.valid() ||
        driverScanFuture_.wait_for(std::chrono::milliseconds(0)) !=
            std::future_status::ready) {
      return;
    }
    etcap::CameraDriverEnumerationResult result;
    try {
      result = driverScanFuture_.get();
    } catch (const std::exception &) {
      actionFeedback_ = QStringLiteral("相机驱动检测失败，软件将自动重试");
      driverGuidanceAfterBackgroundScan_ = false;
      return;
    } catch (...) {
      actionFeedback_ = QStringLiteral("相机驱动检测失败，软件将自动重试");
      driverGuidanceAfterBackgroundScan_ = false;
      return;
    }
    const bool guideAfterScan = driverGuidanceAfterBackgroundScan_;
    driverGuidanceAfterBackgroundScan_ = false;
    if (!active_ || cameraConfigurationLocked() ||
        driverScanFutureGeneration_ != driverScanGeneration_) {
      return;
    }
    if (!result.complete) {
      stopCapturePipelineForDriverSafety(
          result.error.isEmpty()
              ? QStringLiteral("相机驱动检测未完成，软件将自动重试")
              : QStringLiteral("相机驱动检测失败，软件将自动重试"));
      return;
    }
    std::vector<etcap::CameraDriverDeviceInfo> devices =
        std::move(result.devices);
    const bool accessBlocked = cameraDriversBlockLibuvc(devices);
    setDriverDevices(std::move(devices));
    if (!accessBlocked &&
        (driverInstallAwaitingRefresh_ ||
         streamsPausedForDriverInstall_ ||
         captureBlockedByDriverMismatch_)) {
      beginBackgroundDeviceRefresh(false);
      return;
    }
    if (accessBlocked) {
      stopCapturePipelineForDriverSafety(
          QStringLiteral("相机驱动异常，预览已停止，请按提示处理"));
    }
    if (accessBlocked || guideAfterScan) {
      maybeGuideCameraDriverInstall(guideAfterScan, false);
    }
  }

  void resumeStreamsAfterDriverInstallPause() {
    if (!streamsPausedForDriverInstall_ || driverInstallAwaitingRefresh_ ||
        captureBlockedByDriverMismatch_) {
      return;
    }
    streamsPausedForDriverInstall_ = false;
    if (!active_ || demoMode_) {
      return;
    }
    startCapturePipeline();
  }

  void pauseStreamsForDriverInstall() {
    stopNearEyeProcessor();
    stopAllCameraStreams();
    clearCameraReadiness();
    capturePipelineStarted_ = false;
    streamsPausedForDriverInstall_ = true;
  }

  [[nodiscard]] const etcap::CameraDriverDeviceInfo *selectedDriverDevice() const {
    const auto selected = std::find_if(
        driverDevices_.cbegin(), driverDevices_.cend(), [this](const auto &device) {
          return etcap::cameraDriverDeviceKey(device) == selectedDriverDeviceKey_;
        });
    return selected == driverDevices_.cend() ? nullptr : &*selected;
  }

  [[nodiscard]] const etcap::CameraDriverPackage *selectedDriverPackage() const {
    const etcap::CameraDriverDeviceInfo *device = selectedDriverDevice();
    return device == nullptr ? nullptr : etcap::cameraDriverPackageFor(device->vid, device->pid);
  }

  [[nodiscard]] bool selectedDriverDeviceMatchesPackage() const {
    const etcap::CameraDriverDeviceInfo *device = selectedDriverDevice();
    return device != nullptr && etcap::cameraDriverDeviceMatchesPackageIdentity(*device);
  }

  [[nodiscard]] bool cameraDriverInstallAvailable() const {
    const etcap::CameraDriverDeviceInfo *device = selectedDriverDevice();
    return !usesNativeDirectShow() && !driverInstallAwaitingRefresh_ &&
           device != nullptr && !device->libusbKActive &&
           selectedDriverDeviceMatchesPackage();
  }

  [[nodiscard]] const etcap::CameraDriverDeviceInfo *cameraDriverDeviceNeedingGuidance() const {
    if (usesNativeDirectShow() || cameraConfigurationLocked() || driverInstallAwaitingRefresh_) {
      return nullptr;
    }
    const auto device = std::find_if(
        driverDevices_.cbegin(), driverDevices_.cend(), [](const auto &candidate) {
          const etcap::CameraDriverPackage *package =
              etcap::cameraDriverPackageFor(candidate.vid, candidate.pid);
          if (package == nullptr || candidate.libusbKActive ||
              !etcap::cameraDriverDeviceHasExpectedName(candidate)) {
            return false;
          }
          const QByteArray instanceId = candidate.instanceId.toLatin1();
          if (!etcap::isCompositeParentInstance(std::string_view(
                  instanceId.constData(), static_cast<std::size_t>(instanceId.size())))) {
            return false;
          }
          const QString hardwareId = QString::fromLatin1(
              package->hardwareId.data(), static_cast<int>(package->hardwareId.size()));
          return candidate.instanceId.startsWith(hardwareId + QLatin1Char('\\'),
                                                 Qt::CaseInsensitive) &&
                 etcap::cameraDriverDeviceBlocksLibuvcAccess(candidate);
        });
    return device == driverDevices_.cend() ? nullptr : &*device;
  }

  void scheduleCameraDriverGuidanceAfterRefresh() {
    driverGuidancePromptedDeviceKeys_.clear();
    QTimer::singleShot(kDriverGuidanceRefreshDelayMs, this, [this] {
      if (!active_ || demoMode_ || cameraConfigurationLocked()) {
        return;
      }
      beginBackgroundDriverScan(true);
    });
  }

  void maybeGuideCameraDriverInstall(bool manualRefresh, bool allowDemoForTest) {
    if ((!allowDemoForTest && (!active_ || demoMode_)) || driverGuidanceDialogOpen_) {
      return;
    }
    if (manualRefresh) {
      driverGuidancePromptedDeviceKeys_.clear();
    }

    const etcap::CameraDriverDeviceInfo *device = cameraDriverDeviceNeedingGuidance();
    if (device == nullptr) {
      return;
    }
    const QString key = etcap::cameraDriverDeviceKey(*device);
    if (driverGuidancePromptedDeviceKeys_.contains(key)) {
      return;
    }

    driverGuidancePromptedDeviceKeys_.insert(key);
    ++driverGuidancePromptCountForTest_;
    selectedDriverDeviceKey_ = key;
    if (driverGuidanceDialogsSuppressedForTest_) {
      return;
    }

    const etcap::CameraDriverPackage *package =
        etcap::cameraDriverPackageFor(device->vid, device->pid);
    if (package == nullptr) {
      return;
    }
    const QString role = package->role == etcap::CameraDriverRole::Scene
                             ? QStringLiteral("前视相机")
                             : QStringLiteral("近眼相机");
    driverGuidanceDialogOpen_ = true;
    QMessageBox guidance(this);
    guidance.setIcon(QMessageBox::Warning);
    guidance.setWindowTitle(QStringLiteral("相机需要安装驱动"));
    guidance.setText(QStringLiteral("已检测到%1，但暂时无法显示画面。")
                         .arg(role));
    guidance.setInformativeText(
        QStringLiteral("设备：%1\n\n"
                       "安装驱动需要 Windows 管理员权限。%2")
            .arg(device->description.isEmpty() ? QStringLiteral("USB Camera")
                                               : device->description,
                 cameraDriverPostInstallInstruction()));
    auto *installButton =
        guidance.addButton(QStringLiteral("安装驱动"), QMessageBox::AcceptRole);
    guidance.addButton(QStringLiteral("稍后"), QMessageBox::RejectRole);
    guidance.setDefaultButton(installButton);
    guidance.exec();
    const bool installRequested = guidance.clickedButton() == installButton;
    driverGuidanceDialogOpen_ = false;
    if (installRequested) {
      configureSelectedCameraDriver(false);
    }
  }

  [[nodiscard]] QString cameraDriverTargetVersion() const {
    const etcap::CameraDriverPackage *package = selectedDriverPackage();
    if (package == nullptr || !selectedDriverDeviceMatchesPackage()) {
      return {};
    }
    return QString::fromLatin1(
        package->driverVersion.data(), static_cast<int>(package->driverVersion.size()));
  }

  [[nodiscard]] QString cameraDriverStatusText() const {
    const etcap::CameraDriverDeviceInfo *device = selectedDriverDevice();
    const QString version = cameraDriverTargetVersion();
    if (device == nullptr) {
      return QStringLiteral("未检测到支持的设备");
    }
    if (version.isEmpty()) {
      return QStringLiteral("所选设备不受支持");
    }
    if (driverInstallAwaitingRefresh_) {
      return QStringLiteral("安装已启动，请重新插拔相机，等待软件自动检测");
    }
    if (!device->libusbKActive) {
      return QStringLiteral("需要安装专用驱动");
    }
    return QStringLiteral("驱动已就绪");
  }

  [[nodiscard]] QString friendlyDriverDeviceName(
      const etcap::CameraDriverDeviceInfo &device) const {
    const QString baseName = device.description.trimmed().isEmpty()
                                 ? QStringLiteral("相机")
                                 : device.description.trimmed();
    const QString targetKey = etcap::cameraDriverDeviceKey(device);
    int matchingCount = 0;
    int ordinal = 0;
    for (const etcap::CameraDriverDeviceInfo &candidate : driverDevices_) {
      const QString candidateName = candidate.description.trimmed().isEmpty()
                                        ? QStringLiteral("相机")
                                        : candidate.description.trimmed();
      if (candidateName.compare(baseName, Qt::CaseInsensitive) != 0) {
        continue;
      }
      ++matchingCount;
      if (etcap::cameraDriverDeviceKey(candidate) == targetKey) {
        ordinal = matchingCount;
      }
    }
    return matchingCount > 1 && ordinal > 0
               ? QStringLiteral("%1（%2）").arg(baseName).arg(ordinal)
               : baseName;
  }

  [[nodiscard]] QString driverDeviceSelectionLabel() const {
    const etcap::CameraDriverDeviceInfo *device = selectedDriverDevice();
    return device == nullptr ? QStringLiteral("未检测到支持的设备")
                             : friendlyDriverDeviceName(*device);
  }

  void selectDriverDevice(const QString &key) {
    const auto selected = std::find_if(
        driverDevices_.cbegin(), driverDevices_.cend(), [&key](const auto &device) {
          return etcap::cameraDriverDeviceKey(device) == key;
        });
    if (selected == driverDevices_.cend()) {
      return;
    }
    selectedDriverDeviceKey_ = etcap::cameraDriverDeviceKey(*selected);
    update();
  }

  [[nodiscard]] bool cameraBindingsStillPresent() const {
    const auto present = [this](const CameraCapture &camera) {
      if (!camera.enabled()) return true;
      const CameraSpec &spec = camera.spec();
      if (spec.dshowDevicePath.empty() && (spec.bus == 0 || spec.address == 0)) return false;
      return std::any_of(cameraDevices_.begin(), cameraDevices_.end(), [&spec](const auto &device) {
        return device.backend == spec.backend && etcap::cameraDeviceMatchesSpec(device, spec);
      });
    };
    return present(scene_) && present(eye_) && present(rightEye_);
  }

  void setHardwareKitConfiguration(etcap::HardwareKit kit, bool liteHighFps) {
    // Support Pro V1 (monocular right-eye 240fps) and 3-USB Lite (binocular/monocular 30/120fps).
    const etcap::HardwareKit normalizedKit =
        kit == etcap::HardwareKit::ThreeUsbLite ? etcap::HardwareKit::ThreeUsbLite
                                                : etcap::HardwareKit::ProV1;
    const bool changedKit = activeHardwareKit_ != normalizedKit;
    activeHardwareKit_ = normalizedKit;
    liteHighFps_ = (normalizedKit == etcap::HardwareKit::ThreeUsbLite) && liteHighFps;
    binocularMode_ =
        (normalizedKit != etcap::HardwareKit::ProV1) && preferredBinocularMode_;
    if (normalizedKit == etcap::HardwareKit::ProV1) {
      eyeChannelsSwapped_ = false;
    }
    sceneCameraKey_.clear();
    sceneCameraProfileKey_.clear();
    leftEyeCameraKey_.clear();
    leftEyeCameraProfileKey_.clear();
    rightEyeCameraKey_.clear();
    rightEyeCameraProfileKey_.clear();
    if (changedKit) {
      eyeChannelHardwareObservationInitialized_ = false;
      initializeEyeChannelAutoAssignmentSession();
    }
  }

  void selectHardwareKit(etcap::HardwareKit kit, bool liteHighFps) {
    if (cameraConfigurationLocked()) {
      actionFeedback_ = QStringLiteral("请先停止录制或校准，再切换硬件套件");
      update();
      return;
    }
    if (kit == etcap::HardwareKit::Unknown) {
      hardwareKitPinnedByUser_ = false;
      liteHighFps_ = etcap::isLiteEyeHighFpsEnabled();
      if (deviceRefreshFuture_.valid()) {
        ++deviceRefreshGeneration_;
      } else {
        beginBackgroundDeviceRefresh(false);
      }
      actionFeedback_ = QStringLiteral("已开启套件自动识别");
      refreshStatus();
      update();
      return;
    }
    hardwareKitPinnedByUser_ = true;
    const bool wasStarted = capturePipelineStarted_;
    stopNearEyeProcessor();
    stopAllCameraStreams();
    capturePipelineStarted_ = false;
    setHardwareKitConfiguration(kit, liteHighFps);
    applyCameraConfiguration(false);
    observeEyeChannelHardwareConnection();
    if (wasStarted && active_ && !demoMode_ && !streamsPausedForDriverInstall_ &&
        !driverInstallAwaitingRefresh_ && !captureBlockedByDriverMismatch_) {
      startCapturePipeline();
    }
    actionFeedback_ = QStringLiteral("已切换至 %1%2")
                          .arg(QString::fromLatin1(etcap::hardwareKitDisplayName(activeHardwareKit_)),
                               liteHighFps_ ? QStringLiteral(" (120fps)") : QString());
    refreshStatus();
    update();
  }

  [[nodiscard]] CameraSpec cameraSpecForRole(CameraRole role) const {
    if (role == CameraRole::RightEye &&
        (!binocularMode_ || activeHardwareKit_ == etcap::HardwareKit::ProV1)) {
      return disabledCameraSpec("Right Eye");
    }
    CameraSpec preset;
    if (activeHardwareKit_ == etcap::HardwareKit::OneToThreePro) {
      preset = role == CameraRole::Scene
                   ? proScene1080pCameraSpec()
                   : (role == CameraRole::LeftEye ? proLeftEyeCameraSpec()
                                                  : proRightEyeCameraSpec());
    } else if (activeHardwareKit_ == etcap::HardwareKit::ProV1) {
      preset = role == CameraRole::Scene ? proV1Scene1080pCameraSpec() : proV1RightEyeCameraSpec();
    } else {
      preset = role == CameraRole::Scene
                   ? scene1080pCameraSpec()
                   : (role == CameraRole::LeftEye
                          ? (liteHighFps_ ? liteLeftEye120CameraSpec() : leftEyeCameraSpec())
                          : (liteHighFps_ ? liteRightEye120CameraSpec() : rightEyeCameraSpec()));
      if (role != CameraRole::Scene) {
        preset.matchIndex = etcap::automaticEyeCameraMatchIndex(
            role == CameraRole::RightEye, eyeChannelsSwapped_);
      }
    }
    QString key = cameraSelectionKey(role);
    if (!hardwareKitPinnedByUser_ && !cameraDevicesInjectedForTest_ && !key.isEmpty()) {
      const auto *storedDevice = etcap::cameraDeviceForKey(cameraDevices_, key);
      const bool allowedSharedScene =
          role == CameraRole::Scene && storedDevice != nullptr &&
          etcap::isAnyLiteSceneCamera(*storedDevice) &&
          (activeHardwareKit_ == etcap::HardwareKit::ThreeUsbLite ||
           activeHardwareKit_ == etcap::HardwareKit::ProV1);
      if (storedDevice == nullptr ||
          (storedDevice->hardwareKit != activeHardwareKit_ && !allowedSharedScene)) {
        key.clear();
      }
    }
    if (key.isEmpty()) {
      const std::array<std::pair<CameraRole, QString>, 3> selections = {{
          {CameraRole::Scene, sceneCameraKey_}, {CameraRole::LeftEye, leftEyeCameraKey_},
          {CameraRole::RightEye, binocularMode_ ? rightEyeCameraKey_ : QString()}}};
      for (const auto &[otherRole, otherKey] : selections) {
        if (otherRole == role || otherKey.isEmpty()) {
          continue;
        }
        etcap::CameraDeviceInfo otherDevice;
        if (etcap::cameraDeviceFromKey(otherKey, &otherDevice)) {
          preset.excludedDevices.emplace_back(otherDevice.bus, otherDevice.address);
        }
      }
      if (activeHardwareKit_ != etcap::HardwareKit::OneToThreePro &&
          binocularMode_ && role == CameraRole::RightEye && !leftEyeCameraKey_.isEmpty()) {
        preset.matchIndex = 0;
      }
      const auto *matched = etcap::cameraDeviceForSpec(cameraDevices_, preset);
      if (matched == nullptr && !binocularMode_ && role == CameraRole::LeftEye &&
          activeHardwareKit_ == etcap::HardwareKit::ThreeUsbLite) {
        preset.matchIndex = 0;
        matched = etcap::cameraDeviceForSpec(cameraDevices_, preset);
      }
      if (matched != nullptr) {
        preset.dshowDevicePath = matched->dshowDevicePath;
        preset.backend = matched->backend;
        if (matched->backend == etcap::CaptureBackend::LibUvc) {
          preset.bus = matched->bus;
          preset.address = matched->address;
          preset.matchIndex = 0;
        }
        if (matched->hardwareKit != etcap::HardwareKit::Unknown) {
          preset.hardwareKit = matched->hardwareKit;
        }
        if (matched->cameraModel != etcap::CameraModel::Unknown) {
          preset.cameraModel = matched->cameraModel;
        }
      }
      return preset;
    }
    etcap::CameraDeviceInfo stored;
    const etcap::CameraDeviceInfo *selected = etcap::cameraDeviceForKey(cameraDevices_, key);
    if (selected == nullptr && !etcap::cameraDeviceFromKey(key, &stored)) {
      return preset;
    }
    const etcap::CameraDeviceInfo &device = selected == nullptr ? stored : *selected;
    CameraSpec selectedSpec;
    if (role == CameraRole::Scene) {
      selectedSpec = etcap::cameraSpecForDevice(std::move(preset), device, "Scene", false);
    } else {
      const bool rotateEye180 = preset.rotate180;
      selectedSpec = etcap::cameraSpecForDevice(std::move(preset), device,
                                                role == CameraRole::LeftEye ? "Left Eye" : "Right Eye",
                                                rotateEye180);
    }

    const auto available = cameraProfilesByDeviceKey_.constFind(key);
    etcap::CameraStreamProfile storedProfile;
    if (etcap::cameraStreamProfileFromKey(cameraProfileSelectionKey(role), &storedProfile) &&
        etcap::cameraStreamProfileAllowedForDevice(storedProfile, device)) {
      const QString storedProfileKey = etcap::cameraStreamProfileKey(storedProfile);
      const bool listedOrUnavailable =
          available == cameraProfilesByDeviceKey_.cend() || available->empty() ||
          std::any_of(available->begin(), available->end(), [&storedProfileKey](const auto &profile) {
            return etcap::cameraStreamProfileKey(profile) == storedProfileKey;
          });
      if (listedOrUnavailable) {
        return etcap::cameraSpecWithStreamProfile(std::move(selectedSpec), storedProfile);
      }
    }
    if (available != cameraProfilesByDeviceKey_.cend()) {
      if (const etcap::CameraStreamProfile *recommended =
              etcap::recommendedCameraStreamProfile(*available, selectedSpec)) {
        return etcap::cameraSpecWithStreamProfile(std::move(selectedSpec), *recommended);
      }
    }
    return selectedSpec;
  }

  void clearCameraReadiness() {
    eyeSnapshot_ = Snapshot{};
    rightEyeSnapshot_ = Snapshot{};
    sceneSnapshot_ = Snapshot{};
    eyePreviewImage_ = QImage();
    rightEyePreviewImage_ = QImage();
    scenePreviewImage_ = QImage();
    eyePreviewSequence_ = 0;
    rightEyePreviewSequence_ = 0;
    scenePreviewSequence_ = 0;
    mappedGazeValid_ = false;
    mappedGazeStatus_.clear();
    clearMappedGazeTrail();
    cyclopeanQuadraticPrediction_ = etcap::CyclopeanQuadraticLivePrediction{};
  }

  void applyCameraConfiguration(bool restartStreams) {
    const CameraSpec sceneSpec = cameraSpecForRole(CameraRole::Scene);
    const CameraSpec leftSpec = cameraSpecForRole(CameraRole::LeftEye);
    const CameraSpec rightSpec = cameraSpecForRole(CameraRole::RightEye);
    const bool sceneChanged = !etcap::cameraSpecsEquivalent(scene_.spec(), sceneSpec);
    const bool leftChanged = !etcap::cameraSpecsEquivalent(eye_.spec(), leftSpec);
    const bool rightChanged = !etcap::cameraSpecsEquivalent(rightEye_.spec(), rightSpec);
    if (!sceneChanged && !leftChanged && !rightChanged) {
      return;
    }

    const auto formatSpecForLog = [](const CameraSpec &s) {
      return QStringLiteral("%1=%2:%3 %4x%5@%6(act:%7) path=%8")
          .arg(QString::fromStdString(s.label))
          .arg(s.vid, 4, 16, QLatin1Char('0'))
          .arg(s.pid, 4, 16, QLatin1Char('0'))
          .arg(s.width)
          .arg(s.height)
          .arg(s.descriptorFps)
          .arg(s.actualFps)
          .arg(s.dshowDevicePath.empty() ? QStringLiteral("<auto>")
                                         : QString::fromStdString(s.dshowDevicePath));
    };
    qCInfo(kAppLog).noquote()
        << QStringLiteral("Applying camera config (restart=%1, kit=%2, manualSceneKey=%3): %4 | %5 | %6")
               .arg(restartStreams ? 1 : 0)
               .arg(QString::fromLatin1(etcap::hardwareKitName(activeHardwareKit_)))
               .arg(sceneCameraKey_.isEmpty() ? QStringLiteral("<auto>") : sceneCameraKey_)
               .arg(formatSpecForLog(sceneSpec),
                    formatSpecForLog(leftSpec),
                    formatSpecForLog(rightSpec));

    stopNearEyeProcessor();
    if (activeHardwareKit_ == etcap::HardwareKit::OneToThreePro) {
      stopAllCameraStreams();
    }
    if (sceneChanged) {
      scene_.setSpec(sceneSpec);
    }
    if (leftChanged) {
      eye_.setSpec(leftSpec);
    }
    if (rightChanged) {
      rightEye_.setSpec(rightSpec);
    }
    clearCameraReadiness();

    if (restartStreams && active_ && !demoMode_ && capturePipelineStarted_ &&
        !streamsPausedForDriverInstall_ && !driverInstallAwaitingRefresh_ &&
        !captureBlockedByDriverMismatch_) {
      if (activeHardwareKit_ == etcap::HardwareKit::OneToThreePro) {
        startAllCameraStreams();
      } else {
        if (sceneChanged) scene_.start();
        if (leftChanged) eye_.start();
        if (rightChanged) rightEye_.start();
      }
      startNearEyeProcessor();
    }
  }

  [[nodiscard]] bool cameraConfigurationLocked() const {
    return deviceDiscoveryPaused() || nativeRecoveryVerification_.isValid();
  }

  void setBinocularMode(bool enabled) {
    if (nativeRecoveryBusy()) {
      return;
    }
    // Before any kit pipeline starts (and when not pinned to Pro V1 or running in demo mode),
    // allow toggling the preferred binocular mode so a single-eye 3-USB Lite kit can connect.
    const bool waitingForAutoDetectKit =
        !demoMode_ && !capturePipelineStarted_ && !hardwareKitPinnedByUser_;
    if (waitingForAutoDetectKit) {
      if (preferredBinocularMode_ == enabled) {
        return;
      }
      preferredBinocularMode_ = enabled;
      binocularMode_ = activeHardwareKit_ != etcap::HardwareKit::ProV1 && preferredBinocularMode_;
      if (!settingsPersistenceDisabledForTest_) {
        applicationSettings()->setValue(QString::fromLatin1(kBinocularModeSetting),
                                        preferredBinocularMode_);
      }
      setStickyActionFeedback(preferredBinocularMode_
                                  ? QStringLiteral("双目模式已开启，正在重新检测设备…")
                                  : QStringLiteral("已切换为单近眼模式，正在重新检测设备…"));
      beginBackgroundDeviceRefresh(true);
      refreshStatus();
      update();
      return;
    }
    if (binocularMode_ == enabled) {
      return;
    }
    if (enabled && activeHardwareKit_ == etcap::HardwareKit::ProV1) {
      actionFeedback_ = QStringLiteral("Pro 仅配备单右眼相机，不支持双目模式");
      update();
      return;
    }
    if (cameraConfigurationLocked()) {
      actionFeedback_ = QStringLiteral("请先停止录制或校准，再切换双目模式");
      update();
      return;
    }
    if (enabled && (etcap::cameraSelectionConflicts(rightEyeCameraKey_, sceneCameraKey_) ||
                    etcap::cameraSelectionConflicts(rightEyeCameraKey_, leftEyeCameraKey_))) {
      persistCameraSelection(CameraRole::RightEye, {});
    }
    preferredBinocularMode_ = binocularMode_ = enabled;
    if (!settingsPersistenceDisabledForTest_) {
      applicationSettings()->setValue(QString::fromLatin1(kBinocularModeSetting), binocularMode_);
    }
    applyCameraConfiguration(true);
    applyEyeChannelSessionAction(
        eyeChannelAutoAssignmentSession_.setModeEnabled(binocularMode_ && !demoMode_));
    actionFeedback_ = binocularMode_ ? QStringLiteral("双目模式已开启")
                                    : QStringLiteral("已切换为单近眼模式");
    refreshStatus();
    update();
  }

  void swapEyeChannels(bool automatic = false) {
    if (cameraConfigurationLocked()) {
      actionFeedback_ = QStringLiteral("请先停止录制或校准，再交换左右眼通道");
      update();
      return;
    }

    eyeChannelClassifierWorker_.cancelRound();
    eyeChannelAssignmentDecider_.reset();
    if (!automatic) {
      eyeChannelAutoAssignmentSession_.markManualOverride();
    }
    eyeChannelAutoAssignmentFinished_ = eyeChannelAutoAssignmentSession_.finished();
    eyeChannelAutoAssignmentStatus_ = automatic
                                          ? QStringLiteral("自动识别已完成：左右通道已对调")
                                          : QStringLiteral("已采用手动左右眼通道设置");

    // Stop both near-eye pipelines before re-enumerating the cameras.  Their
    // next start resets the pye3d short/long/ultra-long-term model stores as
    // well as the ROI stability history, so no model learned for one physical
    // eye can leak into the newly swapped channel.
    stopNearEyeProcessor();
    persistCameraSelection(CameraRole::LeftEye, {});
    persistCameraSelection(CameraRole::RightEye, {});
    eyeChannelsSwapped_ = !eyeChannelsSwapped_;
    if (!settingsPersistenceDisabledForTest_) {
      applicationSettings()->setValue(QString::fromLatin1(kEyeChannelsSwappedSetting),
                                      eyeChannelsSwapped_);
    }

    driverInstallAwaitingRefresh_ = false;
    applyCameraConfiguration(true);
    resumeStreamsAfterDriverInstallPause();
    if (active_ && !demoMode_ && capturePipelineStarted_ &&
        !streamsPausedForDriverInstall_ &&
        !nearEyeProcessorRunning_) {
      // applyCameraConfiguration() is intentionally a no-op when the resolved
      // specs are unchanged; restart explicitly in that case so model reset is
      // still guaranteed for every swap action.
      startNearEyeProcessor();
    }
    if (automatic) {
      actionFeedback_ = QStringLiteral("已自动交换左右眼通道，请重新校准");
    } else {
      actionFeedback_ = QStringLiteral("左右眼通道已交换，请重新校准");
    }
    refreshStatus();
    update();
  }

  [[nodiscard]] bool cameraSelectionWouldConflict(CameraRole role, const QString &key) const {
    if (key.isEmpty()) {
      return false;
    }
    if (role != CameraRole::Scene && etcap::cameraSelectionConflicts(key, sceneCameraKey_)) {
      return true;
    }
    if (role != CameraRole::LeftEye && etcap::cameraSelectionConflicts(key, leftEyeCameraKey_)) {
      return true;
    }
    return binocularMode_ && role != CameraRole::RightEye &&
           etcap::cameraSelectionConflicts(key, rightEyeCameraKey_);
  }

  void selectCamera(CameraRole role, const QString &key, const QString &profileKey = {}) {
    if (cameraConfigurationLocked()) {
      actionFeedback_ = QStringLiteral("请先停止录制或校准，再更改相机");
      update();
      return;
    }
    if (cameraSelectionWouldConflict(role, key)) {
      actionFeedback_ = QStringLiteral("同一台相机不能同时用于多个画面");
      update();
      return;
    }
    etcap::CameraStreamProfile selectedProfile;
    if (!profileKey.isEmpty() && !etcap::cameraStreamProfileFromKey(profileKey, &selectedProfile)) {
      actionFeedback_ = QStringLiteral("所选画面规格无效");
      update();
      return;
    }
    if (!profileKey.isEmpty()) {
      etcap::CameraDeviceInfo selectedDevice;
      if (key.isEmpty() || !etcap::cameraDeviceFromKey(key, &selectedDevice) ||
          !etcap::cameraStreamProfileAllowedForDevice(selectedProfile, selectedDevice)) {
        actionFeedback_ = QStringLiteral("该相机不支持所选画面规格");
        update();
        return;
      }
      const auto available = cameraProfilesByDeviceKey_.constFind(key);
      if (available != cameraProfilesByDeviceKey_.cend() && !available->empty() &&
          std::none_of(available->begin(), available->end(), [&profileKey](const auto &profile) {
            return etcap::cameraStreamProfileKey(profile) == profileKey;
          })) {
        actionFeedback_ = QStringLiteral("该相机不支持所选画面规格");
        update();
        return;
      }
    }
    persistCameraSelection(role, key, profileKey);
    qCInfo(kAppLog).noquote()
        << QStringLiteral("User camera selection updated: role=%1, key=%2, profile=%3")
               .arg(static_cast<int>(role))
               .arg(key.isEmpty() ? QStringLiteral("<auto>") : key)
               .arg(profileKey.isEmpty() ? QStringLiteral("<default>") : profileKey);
    applyCameraConfiguration(true);
    setStickyActionFeedback(profileKey.isEmpty() ? QStringLiteral("相机选择已更新")
                                                 : QStringLiteral("画面规格已更新"));
    refreshStatus();
    update();
  }

  [[nodiscard]] QString friendlyCameraDeviceName(
      const etcap::CameraDeviceInfo &device) const {
    const QString rawName = QString::fromStdString(device.product).trimmed();
    const QString baseName = rawName.isEmpty() ? QStringLiteral("相机") : rawName;
    const QString targetKey = etcap::cameraDeviceKey(device);
    int matchingCount = 0;
    int ordinal = 0;
    for (const etcap::CameraDeviceInfo &candidate : cameraDevices_) {
      const QString candidateRaw =
          QString::fromStdString(candidate.product).trimmed();
      const QString candidateName =
          candidateRaw.isEmpty() ? QStringLiteral("相机") : candidateRaw;
      if (candidateName.compare(baseName, Qt::CaseInsensitive) != 0) {
        continue;
      }
      ++matchingCount;
      if (etcap::cameraDeviceKey(candidate) == targetKey) {
        ordinal = matchingCount;
      }
    }
    return matchingCount > 1 && ordinal > 0
               ? QStringLiteral("%1（%2）").arg(baseName).arg(ordinal)
               : baseName;
  }

  [[nodiscard]] QString cameraSelectionLabel(CameraRole role) const {
    const QString key = cameraSelectionKey(role);
    if (key.isEmpty()) {
      if (const etcap::CameraDeviceInfo *device =
              etcap::cameraDeviceForSpec(cameraDevices_, cameraSpecForRole(role))) {
        return friendlyCameraDeviceName(*device);
      }
      return QStringLiteral("自动匹配");
    }
    if (const etcap::CameraDeviceInfo *device = etcap::cameraDeviceForKey(cameraDevices_, key)) {
      return friendlyCameraDeviceName(*device);
    }
    etcap::CameraDeviceInfo stored;
    if (!etcap::cameraDeviceFromKey(key, &stored)) {
      return QStringLiteral("自动匹配");
    }
    const QString product = stored.product.empty() ? QStringLiteral("UVC Camera")
                                                   : QString::fromStdString(stored.product);
    return QStringLiteral("%1 · 未连接").arg(product);
  }

  [[nodiscard]] QString eyeCameraAssignmentLabel(CameraRole role) const {
    const CameraSpec spec = cameraSpecForRole(role);
    const etcap::CameraDeviceInfo *device = etcap::cameraDeviceForSpec(cameraDevices_, spec);
    if (device == nullptr) {
      return QStringLiteral("等待连接");
    }
    return friendlyCameraDeviceName(*device);
  }

  [[nodiscard]] QString cameraProfileSelectionLabel(CameraRole role) const {
    const CameraSpec spec = cameraSpecForRole(role);
    return etcap::cameraStreamProfileDisplayName(etcap::CameraStreamProfile{
        spec.width, spec.height, spec.descriptorFps, spec.actualFps, spec.overrideInterval});
  }

  [[nodiscard]] QString cameraSelectionSummary(CameraRole role) const {
    const QString profile = cameraProfileSelectionLabel(role);
    return profile.isEmpty() ? cameraSelectionLabel(role)
                             : cameraSelectionLabel(role) + QLatin1Char('\n') + profile;
  }

  void showCameraSelectionMenu(CameraRole role) {
    if (cameraConfigurationLocked()) {
      actionFeedback_ = QStringLiteral("请先停止录制或校准，再更改相机");
      update();
      return;
    }
    auto *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->setStyleSheet(QStringLiteral(
        "QMenu{background:#171719;color:#ededee;border:1px solid #3b3b3f;padding:4px;}"
        "QMenu::item{padding:7px 24px 7px 10px;}QMenu::item:selected{background:#ee2631;}"));
    const QString selectedKey = cameraSelectionKey(role);
    const QString automaticMatch = cameraSelectionLabel(role);
    QAction *automatic = menu->addAction(
        selectedKey.isEmpty() && automaticMatch != QStringLiteral("自动匹配")
            ? QStringLiteral("%1（自动）").arg(automaticMatch)
            : QStringLiteral("自动匹配"));
    automatic->setCheckable(true);
    automatic->setChecked(selectedKey.isEmpty());
    connect(automatic, &QAction::triggered, this, [this, role] { selectCamera(role, {}); });
    bool addedSeparator = false;
    const CameraSpec effectiveSpec = cameraSpecForRole(role);
    for (const etcap::CameraDeviceInfo &device : cameraDevices_) {
      if (role == CameraRole::Scene &&
          (etcap::isProV1EyeCamera(device) || etcap::isKnownOtherGlassesEyeCamera(device))) {
        continue;
      }
      if (!addedSeparator) {
        menu->addSeparator();
        addedSeparator = true;
      }
      const QString key = etcap::cameraDeviceKey(device);
      QString label = friendlyCameraDeviceName(device);
      if (device.vid != 0 || device.pid != 0) {
        label += QStringLiteral(" [%1:%2]")
                     .arg(device.vid, 4, 16, QChar('0'))
                     .arg(device.pid, 4, 16, QChar('0'))
                     .toUpper();
      }
      QMenu *deviceMenu = menu->addMenu(label);
      deviceMenu->menuAction()->setCheckable(true);
      deviceMenu->menuAction()->setChecked(key == selectedKey);
      const auto available = cameraProfilesByDeviceKey_.constFind(key);
      if (available == cameraProfilesByDeviceKey_.cend() || available->empty()) {
        QAction *empty = deviceMenu->addAction(QStringLiteral("无可用画面规格"));
        empty->setEnabled(false);
        continue;
      }
      for (const etcap::CameraStreamProfile &profile : *available) {
        const QString profileKey = etcap::cameraStreamProfileKey(profile);
        QAction *action = deviceMenu->addAction(etcap::cameraStreamProfileDisplayName(profile));
        action->setCheckable(true);
        const bool effectiveProfile = profile.width == effectiveSpec.width &&
                                      profile.height == effectiveSpec.height &&
                                      profile.descriptorFps == effectiveSpec.descriptorFps &&
                                      profile.actualFps == effectiveSpec.actualFps &&
                                      profile.overrideInterval == effectiveSpec.overrideInterval;
        action->setChecked(key == selectedKey && effectiveProfile);
        connect(action, &QAction::triggered, this, [this, role, key, profileKey] {
          selectCamera(role, key, profileKey);
        });
      }
    }
    menu->popup(QCursor::pos());
  }

  void showHardwareKitSelectionMenu() {
    if (cameraConfigurationLocked()) {
      actionFeedback_ = QStringLiteral("请先停止录制或校准，再切换硬件套件");
      update();
      return;
    }
    auto *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->setStyleSheet(QStringLiteral(
        "QMenu{background:#171719;color:#ededee;border:1px solid #3b3b3f;padding:4px;}"
        "QMenu::item{padding:7px 24px 7px 10px;}QMenu::item:selected{background:#ee2631;}"));
    QAction *autoKit = menu->addAction(QStringLiteral("自动识别（Pro > 3-USB Lite）"));
    autoKit->setCheckable(true);
    autoKit->setChecked(!hardwareKitPinnedByUser_);
    connect(autoKit, &QAction::triggered, this, [this] {
      selectHardwareKit(etcap::HardwareKit::Unknown, false);
    });
    QAction *proV1 = menu->addAction(QStringLiteral("Pro（单右眼 240fps）"));
    proV1->setCheckable(true);
    proV1->setChecked(hardwareKitPinnedByUser_ && activeHardwareKit_ == etcap::HardwareKit::ProV1);
    connect(proV1, &QAction::triggered, this, [this] {
      selectHardwareKit(etcap::HardwareKit::ProV1, false);
    });
    QAction *lite30 = menu->addAction(QStringLiteral("3-USB Lite（640×480 @ 30fps）"));
    lite30->setCheckable(true);
    lite30->setChecked(hardwareKitPinnedByUser_ &&
                       activeHardwareKit_ == etcap::HardwareKit::ThreeUsbLite && !liteHighFps_);
    connect(lite30, &QAction::triggered, this, [this] {
      selectHardwareKit(etcap::HardwareKit::ThreeUsbLite, false);
    });
    QAction *lite120 = menu->addAction(QStringLiteral("3-USB Lite（320×240 @ 120fps）"));
    lite120->setCheckable(true);
    lite120->setChecked(hardwareKitPinnedByUser_ &&
                        activeHardwareKit_ == etcap::HardwareKit::ThreeUsbLite && liteHighFps_);
    connect(lite120, &QAction::triggered, this, [this] {
      selectHardwareKit(etcap::HardwareKit::ThreeUsbLite, true);
    });
    menu->popup(QCursor::pos());
  }

  void showDriverDeviceSelectionMenu() {
    auto *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->setStyleSheet(QStringLiteral(
        "QMenu{background:#171719;color:#ededee;border:1px solid #3b3b3f;padding:4px;}"
        "QMenu::item{padding:7px 24px 7px 10px;}QMenu::item:selected{background:#ee2631;}"));
    if (driverDevices_.empty()) {
      QAction *empty = menu->addAction(QStringLiteral("未检测到支持的驱动设备"));
      empty->setEnabled(false);
    }
    for (const etcap::CameraDriverDeviceInfo &device : driverDevices_) {
      const QString key = etcap::cameraDriverDeviceKey(device);
      QAction *action = menu->addAction(friendlyDriverDeviceName(device));
      action->setCheckable(true);
      action->setChecked(key == selectedDriverDeviceKey_);
      connect(action, &QAction::triggered, this, [this, key] { selectDriverDevice(key); });
    }
    menu->popup(QCursor::pos());
  }

  void configureSelectedCameraDriver(bool requireDetailedConfirmation = true) {
    if (cameraConfigurationLocked()) {
      actionFeedback_ = QStringLiteral("请先停止录制或校准，再安装相机驱动");
      update();
      QMessageBox::warning(this, QStringLiteral("无法安装相机驱动"), actionFeedback_);
      return;
    }
    if (!cameraDriverInstallAvailable()) {
      actionFeedback_ = QStringLiteral("所选设备无需安装驱动，或暂不支持自动安装");
      refreshStatus();
      update();
      return;
    }

    const etcap::CameraDriverDeviceInfo device = *selectedDriverDevice();
    const std::filesystem::path installerScript = etcap::findCameraDriverInstallerScript();
    if (installerScript.empty()) {
      QMessageBox::warning(
          this, QStringLiteral("未找到驱动安装程序"),
          QStringLiteral("驱动安装组件缺失，请重新安装软件或联系技术支持。"));
      return;
    }

    if (requireDetailedConfirmation) {
      QMessageBox confirmation(this);
      confirmation.setIcon(QMessageBox::Warning);
      confirmation.setWindowTitle(QStringLiteral("安装相机驱动"));
      confirmation.setText(
          QStringLiteral(
              "即将为“%1”安装专用相机驱动。\n\n"
              "安装需要 Windows 管理员权限。安装后，该设备可能无法在普通相机软件中使用。\n\n"
              "%2")
              .arg(device.description.isEmpty() ? QStringLiteral("USB Camera") : device.description,
                   cameraDriverPostInstallInstruction()));
      auto *startButton =
          confirmation.addButton(QStringLiteral("开始安装"), QMessageBox::AcceptRole);
      confirmation.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
      confirmation.setDefaultButton(startButton);
      confirmation.exec();
      if (confirmation.clickedButton() != startButton) {
        return;
      }
    }

    pauseStreamsForDriverInstall();
    if (!etcap::launchCameraDriverInstaller(installerScript, device)) {
      streamsPausedForDriverInstall_ = false;
      captureBlockedByDriverMismatch_ = true;
      QMessageBox::warning(
          this, QStringLiteral("无法启动驱动安装"),
          QStringLiteral("驱动安装程序未启动，请重试或联系技术支持。"));
      return;
    }

    driverInstallAwaitingRefresh_ = true;
    actionFeedback_ = QStringLiteral("驱动安装已启动，请在 Windows 权限提示中选择“是”");
    refreshStatus();
    update();
    QMessageBox::information(
        this, QStringLiteral("驱动安装已启动"),
        QStringLiteral("请在 Windows 权限提示中选择“是”。\n\n%1")
            .arg(cameraDriverPostInstallInstruction()));
  }

  void refresh() {
    pollPackaging(false);
    pollNativeDriverRecovery();
    pollBackgroundDeviceRefresh();
    pollBackgroundDriverScan();
    pollNearEyeProcessorStartup();
    if (streamsPausedForDriverInstall_) {
      clearCameraReadiness();
    } else if (demoMode_) {
      eyeSnapshot_.error = "DEMO MODE";
      rightEyeSnapshot_.error = "DEMO MODE";
      sceneSnapshot_.error = "DEMO MODE";
      updateDemoFrameRate();
    } else {
      eyeSnapshot_ = eye_.snapshot();
      rightEyeSnapshot_ = rightEye_.snapshot();
      sceneSnapshot_ = scene_.snapshot();
      if (nativeRecoveryFrameFloor_ > 0.0) {
        for (Snapshot *snapshot : {&eyeSnapshot_, &rightEyeSnapshot_, &sceneSnapshot_}) {
          if (snapshot->hasFrame && snapshot->steadySeconds <= nativeRecoveryFrameFloor_) {
            *snapshot = Snapshot{};
          }
        }
      }
    }
    pollNativeRecoveryFrameVerification();
    refreshNearEyeResult();
    refreshEyeChannelAutoAssignment();
    refreshPreview();
    refreshCalibration();
    refreshMappedGazeAndTrail();
    recordAnalysisResultIfNew();
    refreshStatus();
    advancePanelFade();
    update();
  }

  // Demo playback presents representative frames on the UI refresh cycle.
  // Measure that actual presentation rate so the status bar reports a live
  // frame rate instead of a fixed nominal constant.
  void updateDemoFrameRate() {
    const bool demoFramesPresent =
        demoPlaybackLoaded_ && sceneSnapshot_.hasFrame &&
        eyeSnapshot_.hasFrame && rightEyeSnapshot_.hasFrame;
    if (!demoFramesPresent) {
      demoFrameRateWindow_.invalidate();
      demoFrameRateWindowCount_ = 0;
      demoFrameRate_ = 0.0;
      sceneSnapshot_.fps = 0.0;
      eyeSnapshot_.fps = 0.0;
      rightEyeSnapshot_.fps = 0.0;
      return;
    }
    if (!demoFrameRateWindow_.isValid()) {
      demoFrameRateWindow_.start();
      demoFrameRateWindowCount_ = 1;
      return;
    }
    ++demoFrameRateWindowCount_;
    const double windowSeconds = demoFrameRateWindow_.elapsed() / 1000.0;
    if (windowSeconds >= 1.0) {
      demoFrameRate_ = demoFrameRateWindowCount_ / windowSeconds;
      demoFrameRateWindowCount_ = 0;
      demoFrameRateWindow_.restart();
    } else if (demoFrameRate_ <= 0.0 && windowSeconds >= 0.1) {
      demoFrameRate_ = demoFrameRateWindowCount_ / windowSeconds;
    }
    if (demoFrameRate_ > 0.0) {
      sceneSnapshot_.fps = demoFrameRate_;
      eyeSnapshot_.fps = demoFrameRate_;
      rightEyeSnapshot_.fps = demoFrameRate_;
    }
  }

  [[nodiscard]] QString missingCameraBannerText() const {
    if (legacyDriverRestoreNeeded()) {
      return QStringLiteral("检测到旧版驱动占用眼镜相机，可一键恢复原生驱动");
    }
    return etcap::missingCameraBannerTextWithErrors(
        eyeSnapshot_.hasFrame, rightEyeSnapshot_.hasFrame,
        sceneSnapshot_.hasFrame, binocularMode_,
        eyeSnapshot_.error, rightEyeSnapshot_.error, sceneSnapshot_.error,
        activeHardwareKit_ == etcap::HardwareKit::ProV1);
  }

  [[nodiscard]] QString cameraRowErrorText(CameraRole role) const {
    const Snapshot *snap = nullptr;
    switch (role) {
    case CameraRole::Scene:
      snap = &sceneSnapshot_;
      break;
    case CameraRole::LeftEye:
      snap = &eyeSnapshot_;
      break;
    case CameraRole::RightEye:
      snap = &rightEyeSnapshot_;
      break;
    }
    if (snap == nullptr || snap->hasFrame) {
      return {};
    }
    const auto summary = etcap::summarizeCameraError(snap->error);
    return summary.hasError() ? summary.shortText : QString();
  }

  [[nodiscard]] bool nearEyeProcessorsReadyForOperation() const {
    return etcap::liteNearEyeProcessorsReady(
        binocularMode_, nearEyeProcessorRunning_, nearEyeProcessor_.backendName(),
        rightNearEyeProcessorRunning_, rightNearEyeProcessor_.backendName());
  }

  [[nodiscard]] bool camerasReadyForOperation() const {
    return !nativeRecoveryBusy() && eyeSnapshot_.hasFrame && sceneSnapshot_.hasFrame &&
           (!binocularMode_ || rightEyeSnapshot_.hasFrame) &&
           nearEyeProcessorsReadyForOperation();
  }

  void refreshPreview() {
    if (demoMode_) {
      return;
    }
    if (hasRenderableNearEyeResult()) {
      eyePreviewImage_ = nearEyeResult_.orientedFrame;
      eyePreviewSequence_ = nearEyeResult_.frame.sequence;
    } else {
      refreshPreviewImage(eyeSnapshot_, eyePreviewImage_, eyePreviewSequence_,
                          eye_.spec().rotate180);
    }
    if (binocularMode_ && rightNearEyeProcessorRunning_ &&
        etcap::nearEyeResultRenderable(rightNearEyeResult_.frame.hasFrame,
                                       !rightNearEyeResult_.orientedFrame.isNull())) {
      rightEyePreviewImage_ = rightNearEyeResult_.orientedFrame;
      rightEyePreviewSequence_ = rightNearEyeResult_.frame.sequence;
    } else if (binocularMode_) {
      refreshPreviewImage(rightEyeSnapshot_, rightEyePreviewImage_, rightEyePreviewSequence_,
                          rightEye_.spec().rotate180);
    } else {
      rightEyePreviewImage_ = QImage();
      rightEyePreviewSequence_ = 0;
    }
    refreshPreviewImage(sceneSnapshot_, scenePreviewImage_, scenePreviewSequence_, false);
  }

  void startNearEyeProcessor() {
    const bool invalidatesActiveCalibration = hasAnyCalibrationArtifact();
    stopNearEyeProcessor();
    if (invalidatesActiveCalibration) {
      deactivateMappingForNewWearer();
      calibrationRunState_ = CalibrationRunState::Idle;
      calibrationStatusText_ = QStringLiteral("近眼检测已重启，之前的校准已失效，请重新校准");
      actionFeedback_ = calibrationStatusText_;
    }
    nearEyeProcessorError_.clear();
    rightNearEyeProcessorError_.clear();
    submittedNearEyeSequence_ = std::numeric_limits<uint32_t>::max();
    submittedRightNearEyeSequence_ = std::numeric_limits<uint32_t>::max();
    if (demoMode_ || !eye_.enabled()) {
      return;
    }
    const std::uint64_t generation = ++nearEyeStartupGeneration_;
    const bool startRight = binocularMode_ && rightEye_.enabled();
    const etcap::EyeCameraRole primaryEyeRole =
        activeHardwareKit_ == etcap::HardwareKit::ProV1 ? etcap::EyeCameraRole::Right
                                                        : etcap::EyeCameraRole::Left;
    const etcap::CameraModel leftModel =
        eye_.spec().cameraModel != etcap::CameraModel::Unknown
            ? eye_.spec().cameraModel
            : ((activeHardwareKit_ == etcap::HardwareKit::OneToThreePro ||
                activeHardwareKit_ == etcap::HardwareKit::ProV1)
                   ? etcap::CameraModel::ProEye240
                   : etcap::CameraModel::LiteEye30);
    const int leftWidth = eye_.spec().width > 0 ? eye_.spec().width : 640;
    const int leftHeight = eye_.spec().height > 0 ? eye_.spec().height : 480;
    const etcap::CameraModel rightModel =
        rightEye_.spec().cameraModel != etcap::CameraModel::Unknown ? rightEye_.spec().cameraModel
                                                                    : leftModel;
    const int rightWidth = rightEye_.spec().width > 0 ? rightEye_.spec().width : leftWidth;
    const int rightHeight = rightEye_.spec().height > 0 ? rightEye_.spec().height : leftHeight;
    if (!retiredNearEyeStartupFutures_.empty()) {
      nearEyeStartupRestartPending_ = true;
      actionFeedback_ = QStringLiteral("正在重新启动近眼检测…");
      return;
    }
    actionFeedback_ = QStringLiteral("正在启动近眼检测…");
    nearEyeStartupFuture_ = std::async(
        std::launch::async,
        [generation, startRight, primaryEyeRole, leftModel, leftWidth, leftHeight, rightModel,
         rightWidth, rightHeight] {
          NearEyeProcessorStartupResult result;
          result.generation = generation;
          result.left = std::make_unique<etcap::NearEyePreviewProcessor>();
          if (!result.left->start(primaryEyeRole, leftModel, leftWidth, leftHeight,
                                  &result.leftError)) {
            result.left.reset();
            return result;
          }
          if (startRight) {
            result.right = std::make_unique<etcap::NearEyePreviewProcessor>();
            if (!result.right->start(etcap::EyeCameraRole::Right, rightModel, rightWidth, rightHeight,
                                     &result.rightError)) {
              result.right.reset();
            }
          }
          return result;
        });
  }

  void installEyeChannelRawFrameObserver(
      etcap::NearEyePreviewProcessor &processor, etcap::EyeChannelStream stream) {
    processor.setRawFrameObserver(
        [this, stream](std::uint32_t sequence, const QImage &rawFrame) {
          eyeChannelClassifierWorker_.submit(stream, sequence, rawFrame);
        });
  }

  void pollNearEyeProcessorStartup() {
    for (auto future = retiredNearEyeStartupFutures_.begin();
         future != retiredNearEyeStartupFutures_.end();) {
      if (future->wait_for(std::chrono::milliseconds(0)) ==
          std::future_status::ready) {
        try {
          (void)future->get();
        } catch (...) {
          // Retired startup work no longer owns UI state.  Reaping it must not
          // terminate the application if a runtime backend raised an error.
        }
        future = retiredNearEyeStartupFutures_.erase(future);
      } else {
        ++future;
      }
    }
    if (nearEyeStartupRestartPending_ &&
        retiredNearEyeStartupFutures_.empty() &&
        !nearEyeStartupFuture_.valid() && active_ && capturePipelineStarted_ &&
        !streamsPausedForDriverInstall_ && !captureBlockedByDriverMismatch_) {
      nearEyeStartupRestartPending_ = false;
      startNearEyeProcessor();
      return;
    }
    if (!nearEyeStartupFuture_.valid() ||
        nearEyeStartupFuture_.wait_for(std::chrono::milliseconds(0)) !=
            std::future_status::ready) {
      return;
    }

    NearEyeProcessorStartupResult result;
    try {
      result = nearEyeStartupFuture_.get();
    } catch (const std::exception &error) {
      nearEyeProcessorError_ = QString::fromUtf8(error.what());
      actionFeedback_ = QStringLiteral("近眼检测启动失败，软件将自动重试");
      return;
    } catch (...) {
      nearEyeProcessorError_ = QStringLiteral("未知错误");
      actionFeedback_ = QStringLiteral("近眼检测启动失败，软件将自动重试");
      return;
    }
    if (!active_ || streamsPausedForDriverInstall_ ||
        captureBlockedByDriverMismatch_ ||
        result.generation != nearEyeStartupGeneration_) {
      return;
    }
    if (result.left != nullptr) {
      nearEyeProcessor_ = std::move(*result.left);
      installEyeChannelRawFrameObserver(nearEyeProcessor_,
                                        etcap::EyeChannelStream::CurrentLeft);
      nearEyeProcessorRunning_ = true;
      qCInfo(kAppLog).noquote()
          << QStringLiteral("Near-eye processor ready: backend=%1")
                 .arg(nearEyeProcessor_.backendName());
    } else {
      nearEyeProcessorError_ =
          result.leftError.isEmpty()
              ? QStringLiteral("Near-eye processor could not start.")
              : result.leftError;
      qCWarning(kAppLog).noquote()
          << QStringLiteral("Near-eye processor startup FAILED: %1").arg(nearEyeProcessorError_);
      setStickyActionFeedback(QStringLiteral("近眼检测不可用，软件将自动重试"));
      return;
    }
    if (result.right != nullptr) {
      rightNearEyeProcessor_ = std::move(*result.right);
      installEyeChannelRawFrameObserver(rightNearEyeProcessor_,
                                        etcap::EyeChannelStream::CurrentRight);
      rightNearEyeProcessorRunning_ = true;
      qCInfo(kAppLog).noquote()
          << QStringLiteral("Right near-eye processor ready: backend=%1")
                 .arg(rightNearEyeProcessor_.backendName());
    } else if (binocularMode_ && rightEye_.enabled()) {
      rightNearEyeProcessorError_ =
          result.rightError.isEmpty()
              ? QStringLiteral("Right near-eye processor could not start.")
              : result.rightError;
      qCWarning(kAppLog).noquote()
          << QStringLiteral("Right near-eye processor startup FAILED: %1")
                 .arg(rightNearEyeProcessorError_);
      setStickyActionFeedback(QStringLiteral("右眼检测不可用，软件将自动重试"));
      return;
    }
    setStickyActionFeedback(QStringLiteral("近眼检测已就绪"));
  }

  void stopNearEyeProcessor() {
    applyEyeChannelSessionAction(
        eyeChannelAutoAssignmentSession_.cancelForPipelineRestart());
    resetEyeChannelPupilQualityGates();
    nearEyeStartupRestartPending_ = false;
    ++nearEyeStartupGeneration_;
    if (nearEyeStartupFuture_.valid()) {
      if (nearEyeStartupFuture_.wait_for(std::chrono::milliseconds(0)) ==
          std::future_status::ready) {
        try {
          (void)nearEyeStartupFuture_.get();
        } catch (...) {
          // The startup generation has already been invalidated.
        }
      } else {
        retiredNearEyeStartupFutures_.push_back(
            std::move(nearEyeStartupFuture_));
      }
    }
    nearEyeProcessor_.stop();
    rightNearEyeProcessor_.stop();
    nearEyeProcessorRunning_ = false;
    rightNearEyeProcessorRunning_ = false;
    submittedNearEyeSequence_ = std::numeric_limits<uint32_t>::max();
    submittedRightNearEyeSequence_ = std::numeric_limits<uint32_t>::max();
    nearEyeResult_ = etcap::NearEyePreviewResult{};
    rightNearEyeResult_ = etcap::NearEyePreviewResult{};
    resetPupilLabsBinocularTracking();
    lastMatchedEyeSequences_.fill(std::numeric_limits<uint32_t>::max());
  }

  void submitNearEyeSnapshot(const Snapshot &snapshot, uint32_t *submittedSequence,
                             etcap::NearEyePreviewProcessor *processor) {
    if (submittedSequence == nullptr || processor == nullptr || !snapshot.hasFrame ||
        snapshot.jpeg.isEmpty() || snapshot.sequence == *submittedSequence) {
      return;
    }
    etcap::NearEyePreviewFrame frame;
    frame.jpeg = snapshot.jpeg;
    frame.sequence = snapshot.sequence;
    frame.steadySeconds = snapshot.steadySeconds;
    frame.captureSeconds = snapshot.captureSeconds;
    frame.hasCaptureTime = snapshot.hasCaptureTime;
    frame.width = static_cast<int>(snapshot.width);
    frame.height = static_cast<int>(snapshot.height);
    frame.hasFrame = true;
    processor->submit(frame);
    *submittedSequence = snapshot.sequence;
  }

  void resetPupilLabsBinocularTracking() {
    pupilLabsBinocularPipeline_.reset();
    latestPupilLabsUpdate_ = etcap::PupilLabsGazeUpdate{};
  }

  void processPupilLabsUpdates(std::vector<etcap::PupilLabsGazeUpdate> updates) {
    for (etcap::PupilLabsGazeUpdate &update : updates) {
      latestPupilLabsUpdate_ = std::move(update);
    }
  }

  void matchBinocularResultIfNew(const etcap::NearEyePreviewResult &result, int eyeId) {
    if (!etcap::pupilLabsBinocularResultReady(binocularMode_, result, eyeId)) {
      return;
    }
    uint32_t &lastSequence = lastMatchedEyeSequences_[static_cast<std::size_t>(eyeId)];
    if (result.frame.sequence == lastSequence) {
      return;
    }
    lastSequence = result.frame.sequence;
    processPupilLabsUpdates(
        pupilLabsBinocularPipeline_.push(binocularObservation(result, eyeId)));
  }

  void refreshNearEyeResult() {
    if (nearEyeProcessorRunning_) {
      if (!eyeSnapshot_.hasFrame || eyeSnapshot_.jpeg.isEmpty()) {
        nearEyeResult_ = etcap::NearEyePreviewResult{};
      } else {
        submitNearEyeSnapshot(eyeSnapshot_, &submittedNearEyeSequence_, &nearEyeProcessor_);
        nearEyeResult_ = nearEyeProcessor_.result();
        // Pupil Labs IDs: eye 0 is right, eye 1 is left.
        matchBinocularResultIfNew(nearEyeResult_, 1);
      }
    }
    if (binocularMode_ && rightNearEyeProcessorRunning_) {
      if (!rightEyeSnapshot_.hasFrame || rightEyeSnapshot_.jpeg.isEmpty()) {
        rightNearEyeResult_ = etcap::NearEyePreviewResult{};
      } else {
        submitNearEyeSnapshot(rightEyeSnapshot_, &submittedRightNearEyeSequence_,
                              &rightNearEyeProcessor_);
        rightNearEyeResult_ = rightNearEyeProcessor_.result();
        matchBinocularResultIfNew(rightNearEyeResult_, 0);
      }
    }
  }

  [[nodiscard]] bool loadEyeChannelClassifier() {
    if (eyeChannelClassifierWorker_.running()) {
      return true;
    }
    if (eyeChannelClassifierLoadAttempted_) {
      return false;
    }
    eyeChannelClassifierLoadAttempted_ = true;
    const QString fileName =
        QString::fromLatin1(etcap::kLiteEyeChannelClassifierModelFileName);
    const QStringList candidates = {
        QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("config/") + fileName),
        QDir::current().filePath(QStringLiteral("config/") + fileName),
        QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("../config/") + fileName)};
    std::string loadError;
    for (const QString &candidate : candidates) {
      if (!QFileInfo::exists(candidate)) {
        continue;
      }
      if (eyeChannelClassifierWorker_.start(
              std::filesystem::path(candidate.toStdWString()), &loadError)) {
        return true;
      }
    }
    return false;
  }

  void initializeEyeChannelAutoAssignmentSession() {
    resetEyeChannelPupilQualityGates();
    eyeChannelAutoAssignmentSession_.beginApplicationSession(binocularMode_ && !demoMode_);
    eyeChannelAutoAssignmentFinished_ = eyeChannelAutoAssignmentSession_.finished();
    updateEyeChannelAutoAssignmentStatus();
  }

  void observeEyeChannelHardwareConnection() {
    if (demoMode_) {
      return;
    }
    if (activeHardwareKit_ == etcap::HardwareKit::OneToThreePro) {
      eyeChannelClassifierWorker_.cancelRound();
      eyeChannelAssignmentDecider_.reset();
      resetEyeChannelPupilQualityGates();
      eyeChannelAutoAssignmentSession_.markManualOverride();
      eyeChannelAutoAssignmentFinished_ = true;
      eyeChannelAutoAssignmentStatus_ =
          QStringLiteral("Pro V2 套件 (IR1=左 / IR2=右) · 点击切换套件");
      return;
    }
    if (activeHardwareKit_ == etcap::HardwareKit::ProV1) {
      eyeChannelClassifierWorker_.cancelRound();
      eyeChannelAssignmentDecider_.reset();
      resetEyeChannelPupilQualityGates();
      eyeChannelAutoAssignmentSession_.markManualOverride();
      eyeChannelAutoAssignmentFinished_ = true;
      eyeChannelAutoAssignmentStatus_ =
          QStringLiteral("Pro 套件 (单右眼 240fps) · 点击切换套件");
      return;
    }
    QString fingerprint = liteNearEyeHardwareFingerprint(driverDevices_);
    if (fingerprint.isEmpty() && etcap::preferNativeDirectShowCapture()) {
      QStringList keys;
      for (const etcap::CameraDeviceInfo &device : cameraDevices_) {
        if (device.vid == etcap::kLiteEyeCameraVid && device.pid == etcap::kLiteEyeCameraPid) {
          if (!device.dshowDevicePath.empty()) {
            keys.push_back(QString::fromStdString(
                etcap::canonicalDirectShowDevicePath(device.dshowDevicePath)));
          } else {
            keys.push_back(etcap::cameraDeviceKey(device));
          }
        }
      }
      keys.sort(Qt::CaseInsensitive);
      keys.removeDuplicates();
      fingerprint = keys.join(QLatin1Char('|'));
    }
    const bool connected = !fingerprint.isEmpty();
    bool newConnection = false;
    if (!eyeChannelHardwareObservationInitialized_) {
      eyeChannelHardwareObservationInitialized_ = true;
    } else if (connected) {
      newConnection = !eyeChannelHardwareConnected_ ||
                      fingerprint != eyeChannelHardwareFingerprint_;
    }
    eyeChannelHardwareConnected_ = connected;
    eyeChannelHardwareFingerprint_ = connected ? fingerprint : QString();
    if (!connected || newConnection) {
      resetEyeChannelPupilQualityGates();
    }
    applyEyeChannelSessionAction(
        eyeChannelAutoAssignmentSession_.setHardwareConnected(connected, newConnection));
  }

  void updateEyeChannelAutoAssignmentStatus() {
    eyeChannelAutoAssignmentFinished_ = eyeChannelAutoAssignmentSession_.finished();
    switch (eyeChannelAutoAssignmentSession_.phase()) {
    case etcap::EyeChannelAutoAssignmentPhase::Disabled:
      if (demoMode_) {
        eyeChannelAutoAssignmentStatus_ = QStringLiteral("演示模式不执行左右眼自动识别");
      } else if (!binocularMode_) {
        eyeChannelAutoAssignmentStatus_ = QStringLiteral("单近眼模式无需识别左右通道");
      } else if (eyeChannelClassifierLoadAttempted_ &&
                 !eyeChannelClassifierWorker_.running()) {
        eyeChannelAutoAssignmentStatus_ = QStringLiteral("无法自动识别左右眼，已保留当前设置");
      }
      return;
    case etcap::EyeChannelAutoAssignmentPhase::WaitingForHardware:
      eyeChannelAutoAssignmentStatus_ = QStringLiteral("等待左右近眼相机连接");
      return;
    case etcap::EyeChannelAutoAssignmentPhase::WaitingForStablePupils:
      eyeChannelAutoAssignmentStatus_ =
          QStringLiteral("请保持双眼清晰可见");
      return;
    case etcap::EyeChannelAutoAssignmentPhase::WaitingForNewStableEpisode:
      eyeChannelAutoAssignmentStatus_ =
          QStringLiteral("暂时无法识别左右眼，请调整佩戴并保持双眼清晰可见");
      return;
    case etcap::EyeChannelAutoAssignmentPhase::Collecting:
    case etcap::EyeChannelAutoAssignmentPhase::Completed:
      return;
    }
  }

  void applyEyeChannelSessionAction(
      etcap::EyeChannelAutoAssignmentSessionAction action) {
    if (action == etcap::EyeChannelAutoAssignmentSessionAction::CancelRound) {
      eyeChannelClassifierWorker_.cancelRound();
      eyeChannelAssignmentDecider_.reset();
    } else if (action == etcap::EyeChannelAutoAssignmentSessionAction::StartRound) {
      if (!loadEyeChannelClassifier()) {
        eyeChannelAutoAssignmentSession_.markUnavailable();
        updateEyeChannelAutoAssignmentStatus();
        return;
      }
      eyeChannelAssignmentDecider_.reset();
      eyeChannelClassifierWorker_.beginRound();
      eyeChannelAutoAssignmentStatus_ = QStringLiteral("正在识别左右眼，请保持双眼清晰可见");
    }
    updateEyeChannelAutoAssignmentStatus();
  }

  void resetEyeChannelPupilQualityGates() {
    eyeChannelLeftPupilQualityGate_.reset();
    eyeChannelRightPupilQualityGate_.reset();
  }

  [[nodiscard]] bool prepareEyeChannelQualityProbe() {
    const etcap::EyeChannelAutoAssignmentPhase phase =
        eyeChannelAutoAssignmentSession_.phase();
    if (phase != etcap::EyeChannelAutoAssignmentPhase::WaitingForStablePupils &&
        phase != etcap::EyeChannelAutoAssignmentPhase::WaitingForNewStableEpisode) {
      return true;
    }
    if (!loadEyeChannelClassifier()) {
      eyeChannelAutoAssignmentSession_.markUnavailable();
      updateEyeChannelAutoAssignmentStatus();
      return false;
    }
    if (!eyeChannelClassifierWorker_.enabled()) {
      eyeChannelClassifierWorker_.beginQualityProbe();
    }
    return eyeChannelClassifierWorker_.enabled();
  }

  void refreshEyeChannelAutoAssignment() {
    if (demoMode_ || !binocularMode_ || recording_ || calibrationRunning() ||
        !nearEyeProcessorRunning_ || !rightNearEyeProcessorRunning_) {
      return;
    }

    if (!prepareEyeChannelQualityProbe()) {
      return;
    }
    const bool collectingAssignmentVotes =
        eyeChannelAutoAssignmentSession_.phase() ==
        etcap::EyeChannelAutoAssignmentPhase::Collecting;
    for (const etcap::EyeChannelClassifiedFrame &classified :
         eyeChannelClassifierWorker_.takeResults()) {
      etcap::EyeChannelPupilQualityGate &qualityGate =
          classified.stream == etcap::EyeChannelStream::CurrentLeft
              ? eyeChannelLeftPupilQualityGate_
              : eyeChannelRightPupilQualityGate_;
      (void)qualityGate.observe(classified.sequence, classified.steadySeconds,
                                classified.prediction.pupilQualityAccepted);
      if (collectingAssignmentVotes) {
        eyeChannelAssignmentDecider_.observe(classified.stream,
                                              classified.prediction);
      }
    }

    applyEyeChannelSessionAction(
        eyeChannelAutoAssignmentSession_.observeStablePupils(
            eyeChannelLeftPupilQualityGate_.stable() &&
            eyeChannelRightPupilQualityGate_.stable()));
    if (eyeChannelAutoAssignmentSession_.phase() !=
            etcap::EyeChannelAutoAssignmentPhase::Collecting ||
        !eyeChannelClassifierWorker_.running() ||
        !eyeChannelClassifierWorker_.enabled()) {
      return;
    }

    const int leftSamples =
        eyeChannelAssignmentDecider_.validSamples(etcap::EyeChannelStream::CurrentLeft);
    const int rightSamples =
        eyeChannelAssignmentDecider_.validSamples(etcap::EyeChannelStream::CurrentRight);
    if (leftSamples > 0 || rightSamples > 0) {
      eyeChannelAutoAssignmentStatus_ =
          QStringLiteral("正在识别左右眼，请保持双眼清晰可见");
    }

    const etcap::EyeChannelAssignmentDecision decision =
        eyeChannelAssignmentDecider_.decision();
    switch (decision) {
    case etcap::EyeChannelAssignmentDecision::Collecting:
      return;
    case etcap::EyeChannelAssignmentDecision::Keep:
      eyeChannelAutoAssignmentSession_.markDecision(decision);
      eyeChannelClassifierWorker_.cancelRound();
      eyeChannelAssignmentDecider_.reset();
      eyeChannelAutoAssignmentFinished_ = true;
      eyeChannelAutoAssignmentStatus_ = QStringLiteral("左右眼识别完成，通道设置正确");
      actionFeedback_ = eyeChannelAutoAssignmentStatus_;
      return;
    case etcap::EyeChannelAssignmentDecision::Swap:
      eyeChannelAutoAssignmentSession_.markDecision(decision);
      eyeChannelClassifierWorker_.cancelRound();
      eyeChannelAssignmentDecider_.reset();
      eyeChannelAutoAssignmentFinished_ = true;
      swapEyeChannels(true);
      return;
    case etcap::EyeChannelAssignmentDecision::Inconclusive:
      eyeChannelAutoAssignmentSession_.markDecision(decision);
      eyeChannelClassifierWorker_.cancelRound();
      eyeChannelAssignmentDecider_.reset();
      updateEyeChannelAutoAssignmentStatus();
      actionFeedback_ = eyeChannelAutoAssignmentStatus_;
      return;
    }
  }

  void resetCalibrationStability() {
    nearEyeProcessor_.resetStabilityWindow();
    if (rightNearEyeProcessorRunning_) {
      rightNearEyeProcessor_.resetStabilityWindow();
    }
    nearEyeResult_ = etcap::NearEyePreviewResult{};
    rightNearEyeResult_ = etcap::NearEyePreviewResult{};
    resetPupilLabsBinocularTracking();
    lastMatchedEyeSequences_.fill(std::numeric_limits<uint32_t>::max());
  }

  [[nodiscard]] bool hasRenderableNearEyeResult() const {
    return nearEyeProcessorRunning_ &&
           etcap::nearEyeResultRenderable(nearEyeResult_.frame.hasFrame,
                                          !nearEyeResult_.orientedFrame.isNull());
  }

  [[nodiscard]] bool hasStableNearEyeRoi() const {
    return etcap::nearEyeRoiStabilityUsable(nearEyeResult_);
  }

  [[nodiscard]] bool hasUsableNearEyeGaze() const {
    return hasStableNearEyeRoi() && hasRealtimeNearEyeGaze();
  }

  [[nodiscard]] bool hasStableRightNearEyeRoi() const {
    return etcap::nearEyeRoiStabilityUsable(rightNearEyeResult_);
  }

  [[nodiscard]] bool hasRealtimeNearEyeGaze() const {
    return etcap::nearEyeRealtimeGazeQualityUsable(nearEyeResult_);
  }

  [[nodiscard]] bool hasRealtimeRightNearEyeGaze() const {
    return etcap::nearEyeRealtimeGazeQualityUsable(rightNearEyeResult_);
  }

  [[nodiscard]] bool pairedBinocularObservations(etcap::BinocularEyeObservation *eye0,
                                                  etcap::BinocularEyeObservation *eye1) const {
    if (eye0 == nullptr || eye1 == nullptr ||
        latestPupilLabsUpdate_.match.observations.size() != 2) {
      return false;
    }
    bool foundEye0 = false;
    bool foundEye1 = false;
    for (const etcap::BinocularEyeObservation &observation :
         latestPupilLabsUpdate_.match.observations) {
      if (observation.eyeId == 0) {
        *eye0 = observation;
        foundEye0 = true;
      } else if (observation.eyeId == 1) {
        *eye1 = observation;
        foundEye1 = true;
      }
    }
    return foundEye0 && foundEye1;
  }

  [[nodiscard]] bool hasCurrentBinocularCalibrationGaze() const {
    if (!binocularMode_ || (!hasStableNearEyeRoi() && !hasStableRightNearEyeRoi()) ||
        !hasRealtimeNearEyeGaze() || !hasRealtimeRightNearEyeGaze()) {
      return false;
    }
    return true;
  }

  [[nodiscard]] bool hasCalibrationRoiStability() const {
    return binocularMode_ ? hasStableNearEyeRoi() || hasStableRightNearEyeRoi()
                          : hasStableNearEyeRoi();
  }

  [[nodiscard]] bool hasCalibrationGaze() const {
    return binocularMode_ ? hasCurrentBinocularCalibrationGaze() : hasUsableNearEyeGaze();
  }

  void refreshMappedGaze() {
    if (mappedGazeSource_ == QStringLiteral("test") && mappedGazeValid_) {
      return;
    }
    mappedGazeValid_ = false;
    mappedGazeStatus_.clear();
    mappedGazeSource_ = QStringLiteral("none");
    cyclopeanQuadraticPrediction_ = etcap::CyclopeanQuadraticLivePrediction{};
    if (cxCy2UvModel_.valid()) {
      const bool leftDetected = nearEyeResult_.pupilDetected && nearEyeResult_.pupil.valid;
      const bool rightDetected =
          binocularMode_ && rightNearEyeResult_.pupilDetected && rightNearEyeResult_.pupil.valid;
      QPointF point;
      if (cxCy2UvModel_.predictLive(
              leftDetected, nearEyeResult_.pupil.cx, nearEyeResult_.pupil.cy,
              rightDetected, rightNearEyeResult_.pupil.cx, rightNearEyeResult_.pupil.cy,
              &point)) {
        mappedGazePoint_ = point;
        mappedGazeValid_ = true;
        mappedGazeSource_ = QStringLiteral("cxcy2uv_quadratic");
        mappedGazeStatus_ = QStringLiteral("2D二次 gaze：%1, %2")
                                .arg(point.x(), 0, 'f', 0)
                                .arg(point.y(), 0, 'f', 0);
      } else {
        mappedGazeStatus_ = QStringLiteral("2D二次：等待有效瞳孔检测");
      }
      return;
    }
    if (binocularMode_ &&
        binocularMappingMethod_ == BinocularMappingMethod::CyclopeanQuadratic) {
      const bool anyModelValid =
          cyclopeanQuadraticModel_.eyes[0].report.valid ||
          cyclopeanQuadraticModel_.eyes[1].report.valid ||
          cyclopeanQuadraticModel_.mapping.report.valid;
      if (!anyModelValid) {
        mappedGazeStatus_ = QStringLiteral("融合二次暂不可用：%1")
                                .arg(cyclopeanQuadraticModel_.failureReason.isEmpty()
                                         ? QStringLiteral("尚未完成双目标定")
                                         : cyclopeanQuadraticModel_.failureReason);
        return;
      }
      const etcap::BinocularEyeObservation eye0Right =
          binocularObservation(rightNearEyeResult_, 0);
      const etcap::BinocularEyeObservation eye1Left =
          binocularObservation(nearEyeResult_, 1);
      cyclopeanQuadraticPrediction_ = etcap::predictCyclopeanQuadraticLive(
          cyclopeanQuadraticModel_, eye0Right, eye1Left,
          kFusionQuadraticLiveMaxPairDeltaSeconds);
      if (cyclopeanQuadraticPrediction_.valid) {
        mappedGazePoint_ = cyclopeanQuadraticPrediction_.point;
        mappedGazeValid_ = true;
        mappedGazeSource_ = QStringLiteral("cyclopean_quadratic");
        mappedGazeStatus_ = QStringLiteral("融合二次 gaze：注视点已显示，中心 %1, %2")
                                .arg(mappedGazePoint_.x(), 0, 'f', 0)
                                .arg(mappedGazePoint_.y(), 0, 'f', 0);
      } else if (cyclopeanQuadraticPrediction_.eyeValid[0] &&
                 cyclopeanQuadraticPrediction_.eyeValid[1]) {
        mappedGazeStatus_ = QStringLiteral("融合二次：双眼结果有效，等待同步融合点");
      } else if (cyclopeanQuadraticPrediction_.eyeValid[0]) {
        mappedGazeStatus_ = QStringLiteral("融合二次：仅右眼结果有效");
      } else if (cyclopeanQuadraticPrediction_.eyeValid[1]) {
        mappedGazeStatus_ = QStringLiteral("融合二次：仅左眼结果有效");
      } else {
        mappedGazeStatus_ = QStringLiteral("融合二次：等待有效的双眼 pye3d 结果");
      }
      return;
    }
    if (binocularMode_ &&
        binocularMappingMethod_ == BinocularMappingMethod::PupilLabsGeometry) {
      QString geometryFailure;
      const etcap::BinocularGazeResult &geometryGaze =
          pupilLabsBinocularPipeline_.latestBinocularGaze();
      if (binocularGazeModel_.valid && activeSceneIntrinsics_.valid &&
          geometryGaze.valid) {
        if (sceneSnapshot_.hasFrame && std::isfinite(sceneSnapshot_.steadySeconds) &&
            std::isfinite(geometryGaze.timestampSeconds) &&
            std::abs(geometryGaze.timestampSeconds - sceneSnapshot_.steadySeconds) <=
                kGeometryLiveMaxAgeSeconds) {
          cv::Point2d pixel;
          if (etcap::projectBinocularGazeToScene(
                  geometryGaze, sceneCameraMatrix(activeSceneIntrinsics_),
                  sceneDistortion(activeSceneIntrinsics_), &pixel)) {
            mappedGazePoint_ = QPointF(pixel.x, pixel.y);
            mappedGazeValid_ = true;
            mappedGazeSource_ = QStringLiteral("pupil_labs_geometry");
            mappedGazeStatus_ =
                QStringLiteral("几何 gaze：%1, %2")
                    .arg(mappedGazePoint_.x(), 0, 'f', 0)
                    .arg(mappedGazePoint_.y(), 0, 'f', 0);
            return;
          }
          geometryFailure = QStringLiteral("几何结果无法投影到场景画面");
        } else {
          geometryFailure = QStringLiteral("最近双眼几何结果已过期");
        }
      } else if (!binocularGazeModel_.valid) {
        geometryFailure = QStringLiteral("几何模型尚未完成双目标定");
      } else if (!activeSceneIntrinsics_.valid) {
        geometryFailure = QStringLiteral("场景相机内参不可用");
      } else if (latestPupilLabsUpdate_.kind ==
                 etcap::PupilLabsGazeUpdateKind::MonocularFallback) {
        geometryFailure = QStringLiteral("matching.py 当前只匹配到单眼，拒绝几何输出");
      } else if (latestPupilLabsUpdate_.kind ==
                     etcap::PupilLabsGazeUpdateKind::Rejected &&
                 !latestPupilLabsUpdate_.gaze.status.empty()) {
        geometryFailure = QString::fromStdString(latestPupilLabsUpdate_.gaze.status);
      } else {
        geometryFailure = QStringLiteral("等待 matching.py 风格的同步双眼配对");
      }
      mappedGazeStatus_ =
          QStringLiteral("几何暂不可用：%1").arg(geometryFailure);
      return;
    }
    if (activeCalibrationModel_ == etcap::CalibrationModel::None || !hasRealtimeNearEyeGaze()) {
      return;
    }
    const pye3d::Pye3dResult &model = nearEyeResult_.eyeModel;
    QPointF point;
    if (!calibrationComparison_.predict(activeCalibrationModel_, model.sphereCenter, model.circleNormal,
                                        model.phi, model.theta, &point)) {
      mappedGazeStatus_ = QStringLiteral("实时 gaze 映射失败");
      return;
    }
    mappedGazePoint_ = point;
    mappedGazeValid_ = true;
    mappedGazeSource_ = QStringLiteral("monocular");
    mappedGazeStatus_ = QStringLiteral("实时 gaze：%1, %2")
                            .arg(point.x(), 0, 'f', 0)
                            .arg(point.y(), 0, 'f', 0);
  }

  [[nodiscard]] const etcap::ModelReport *activeCalibrationReport() const {
    switch (activeCalibrationModel_) {
    case etcap::CalibrationModel::MapT6:
      return &calibrationComparison_.mapT6.report;
    case etcap::CalibrationModel::GazeAnglesQuadratic:
      return &calibrationComparison_.quadratic.report;
    case etcap::CalibrationModel::None:
      return nullptr;
    }
    return nullptr;
  }

  [[nodiscard]] bool calibrationModelAvailable(etcap::CalibrationModel model) const {
    switch (model) {
    case etcap::CalibrationModel::MapT6:
      return calibrationComparison_.mapT6.report.valid;
    case etcap::CalibrationModel::GazeAnglesQuadratic:
      return calibrationComparison_.quadratic.report.valid;
    case etcap::CalibrationModel::None:
      return false;
    }
    return false;
  }

  void setActiveCalibrationModel(etcap::CalibrationModel model) {
    if (!calibrationModelAvailable(model)) {
      return;
    }
    activeCalibrationModel_ = model;
    refreshMappedGazeAndTrail();
    refreshStatus();
    update();
  }

  [[nodiscard]] QString activeCalibrationDiagnosticText() const {
    return hasActiveMappingForRecording() ? QStringLiteral("校准    可用")
                                          : QStringLiteral("校准    未完成");
  }

  void recordAnalysisResultIfNew() {
    if ((!recording_ && !calibrationRecordingActive_) || demoMode_ || analysisWriterFailed_ ||
        !analysisWriter_.isOpen() ||
        (binocularMode_ && !rightAnalysisWriter_.isOpen())) {
      return;
    }

    if (nearEyeResult_.frame.hasFrame &&
        nearEyeResult_.frame.sequence != lastObservedAnalysisSequence_ &&
        std::isfinite(nearEyeResult_.frame.steadySeconds) &&
        !(recordingAnalysisStartSteadySeconds_ > 0.0 &&
          nearEyeResult_.frame.steadySeconds <= recordingAnalysisStartSteadySeconds_)) {
      etcap::MappedGazeSample gaze;
      gaze.active = cxCy2UvModel_.valid() ||
                    activeCalibrationModel_ != etcap::CalibrationModel::None ||
                    binocularGazeModel_.valid ||
                    cyclopeanQuadraticModel_.valid;
      gaze.model = activeCalibrationModel_;
      gaze.valid = mappedGazeValid_;
      gaze.point = mappedGazePoint_;
      gaze.source = mappedGazeSource_;
      const bool currentObservationPair = etcap::binocularObservationPairMatchesLeftFrame(
          latestPupilLabsUpdate_, nearEyeResult_.frame);
      const bool currentBinocularPair = etcap::pupilLabsBinocularUpdateMatchesLeftFrame(
          latestPupilLabsUpdate_, nearEyeResult_.frame);
      etcap::BinocularEyeObservation eye0;
      etcap::BinocularEyeObservation eye1;
      if (currentObservationPair && pairedBinocularObservations(&eye0, &eye1)) {
        gaze.rightEyeValid = eye0.valid;
        gaze.rightEye = eye0;
      }
      gaze.binocularValid = mappedGazeValid_ &&
                            mappedGazeSource_ == QStringLiteral("pupil_labs_geometry") &&
                            currentBinocularPair &&
                            latestPupilLabsUpdate_.gaze.valid;
      if (gaze.binocularValid) {
        gaze.binocular = latestPupilLabsUpdate_.gaze;
      }
      pendingAnalysisResults_.push_back(PendingAnalysisResult{nearEyeResult_, gaze});
      lastObservedAnalysisSequence_ = nearEyeResult_.frame.sequence;
    }

    while (!pendingAnalysisResults_.empty()) {
      const PendingAnalysisResult &pending = pendingAnalysisResults_.front();
      const RecordingFrameWriteState frameState = eye_.recordingFrameWriteState(pending.result.frame.sequence);
      if (frameState == RecordingFrameWriteState::Pending) {
        break;
      }
      QString error;
      if (!analysisWriter_.append(pending.result, pending.gaze,
                                  rawEyeFrameStatus(frameState), &error)) {
        analysisWriterError_ = error;
        analysisWriterFailed_ = true;
        return;
      }
      pendingAnalysisResults_.pop_front();
    }

    if (binocularMode_ && rightNearEyeResult_.frame.hasFrame &&
        rightNearEyeResult_.frame.sequence != lastObservedRightAnalysisSequence_ &&
        std::isfinite(rightNearEyeResult_.frame.steadySeconds) &&
        !(recordingRightAnalysisStartSteadySeconds_ > 0.0 &&
          rightNearEyeResult_.frame.steadySeconds <= recordingRightAnalysisStartSteadySeconds_)) {
      pendingRightAnalysisResults_.push_back(
          PendingAnalysisResult{rightNearEyeResult_, etcap::MappedGazeSample{}});
      lastObservedRightAnalysisSequence_ = rightNearEyeResult_.frame.sequence;
    }

    while (!pendingRightAnalysisResults_.empty()) {
      const PendingAnalysisResult &pending = pendingRightAnalysisResults_.front();
      const RecordingFrameWriteState frameState =
          rightEye_.recordingFrameWriteState(pending.result.frame.sequence);
      if (frameState == RecordingFrameWriteState::Pending) {
        break;
      }
      QString error;
      if (!rightAnalysisWriter_.append(pending.result, pending.gaze,
                                       rawEyeFrameStatus(frameState), &error)) {
        analysisWriterError_ = error;
        analysisWriterFailed_ = true;
        return;
      }
      pendingRightAnalysisResults_.pop_front();
    }
  }

  [[nodiscard]] bool calibrationRunning() const {
    return calibrationRunState_ == CalibrationRunState::WaitingForTarget ||
           calibrationRunState_ == CalibrationRunState::CollectingSamples ||
           calibrationRunState_ == CalibrationRunState::Fitting;
  }

  void failCalibrationEyeModelFreeze(QString status) {
    resumeCalibrationEyeModels();
    deactivateMappingForNewWearer();
    calibrationRunState_ = CalibrationRunState::Failed;
    calibrationStatusText_ = std::move(status);
    actionFeedback_ = calibrationStatusText_;
  }

  void failCalibration(QString status) {
    stopCalibrationRawRecording();
    calibrationSessionDir_.clear();
    calibrationRunState_ = CalibrationRunState::Failed;
    calibrationStatusText_ = std::move(status);
    realWorldAwaitingConfirm_ = false;
    updateRealWorldCalibrationButtons();
    deactivateMappingForNewWearer();
    resumeCalibrationEyeModels();
  }

  void resumeCalibrationEyeModels() {
    if (calibrationStartAllowedForTest_) {
      return;
    }
    nearEyeProcessor_.resumeEyeModel();
    if (binocularMode_) {
      rightNearEyeProcessor_.resumeEyeModel();
    }
  }

  [[nodiscard]] bool stabilizeCalibrationEyeModels() {
    if (demoMode_ || calibrationStartAllowedForTest_) {
      return true;
    }
    const bool leftStabilized = nearEyeProcessor_.stabilizeEyeModel();
    const bool rightStabilized =
        !binocularMode_ || rightNearEyeProcessor_.stabilizeEyeModel();
    return leftStabilized && rightStabilized;
  }

  [[nodiscard]] QString calibrationModeName() const {
    return calibrationMode_ == CalibrationMode::RealWorld
               ? QStringLiteral("真实世界校准")
               : QStringLiteral("屏幕十六点");
  }

  [[nodiscard]] QString calibrationOutputModeName() const {
    return calibrationMode_ == CalibrationMode::RealWorld
               ? QStringLiteral("real-world")
               : QStringLiteral("screen-n16");
  }

  [[nodiscard]] int currentCalibrationPointId() const {
    if (calibrationMode_ == CalibrationMode::RealWorld) {
      return std::max(1, realWorldPointIndex_);
    }
    if (screenPointIndex_ < 0 || screenPointIndex_ >= etcap::kCalibrationPointCount) {
      return 1;
    }
    const int id = calibrationPointOrder_[static_cast<std::size_t>(screenPointIndex_)];
    return std::clamp(id, 1, etcap::kCalibrationPointCount);
  }

  [[nodiscard]] int calibrationSampleCountForPoint(int pointId) const {
    if (calibrationMode_ == CalibrationMode::RealWorld) {
      if (pointId < 1 || pointId > static_cast<int>(realWorldSamplesPerPoint_.size())) {
        return 0;
      }
      return realWorldSamplesPerPoint_[static_cast<std::size_t>(pointId - 1)];
    }
    return etcap::calibrationPointSampleCount(calibrationSamplesPerPoint_, pointId);
  }

  [[nodiscard]] int calibrationBinocularPairCountForPoint(int pointId) const {
    if (calibrationMode_ == CalibrationMode::RealWorld) {
      if (pointId < 1 || pointId > static_cast<int>(realWorldBinocularPairsPerPoint_.size())) {
        return 0;
      }
      return realWorldBinocularPairsPerPoint_[static_cast<std::size_t>(pointId - 1)];
    }
    return etcap::calibrationPointSampleCount(calibrationBinocularPairsPerPoint_, pointId);
  }

  [[nodiscard]] QPointF calibrationPointNormalizedForId(int pointId) const {
    const int idx = std::clamp(pointId - 1, 0, etcap::kCalibrationPointCount - 1);
    return calibrationGridPoints_[static_cast<std::size_t>(idx)];
  }

  bool startCalibration(QScreen *targetScreen = nullptr, CalibrationMode mode = CalibrationMode::Screen) {
    if (recording_) {
      actionFeedback_ = QStringLiteral("请先停止录制，再开始校准");
      return false;
    }
    if (!ensureCamerasReadyForOperation(QStringLiteral("无法开始校准"))) {
      return false;
    }
    if (!demoMode_ && !calibrationStartAllowedForTest_ &&
        (!sceneSnapshot_.hasFrame || !eyeSnapshot_.hasFrame ||
         !nearEyeProcessorRunning_ ||
         (binocularMode_ &&
          (!rightEyeSnapshot_.hasFrame || !rightNearEyeProcessorRunning_)))) {
      actionFeedback_ = QStringLiteral("设备尚未准备好，请确认前视和近眼画面正常后重试");
      return false;
    }

    activeSceneIntrinsics_ = etcap::SceneCameraIntrinsics{};
    activeBinocularRigExtrinsics_ = etcap::BinocularRigExtrinsics{};
    if (binocularMode_ && !demoMode_) {
      QString intrinsicsError;
      if (!loadActiveSceneIntrinsics(&activeSceneIntrinsics_, &intrinsicsError)) {
        actionFeedback_ = QStringLiteral("缺少场景相机配置，无法开始双目校准。请联系技术支持");
        return false;
      }
      QString rigError;
      if (!loadActiveBinocularRigExtrinsics(&activeBinocularRigExtrinsics_, &rigError)) {
        actionFeedback_ = QStringLiteral("缺少双目相机配置，无法开始校准。请联系技术支持");
        return false;
      }
    }

    if (!demoMode_ && !calibrationStartAllowedForTest_) {
      const etcap::NearEyePreviewResult leftResult = nearEyeProcessor_.result();
      const etcap::NearEyePreviewResult rightResult =
          binocularMode_ ? rightNearEyeProcessor_.result() : etcap::NearEyePreviewResult{};
      if (!etcap::nearEyeCalibrationGazeQualityUsable(leftResult) ||
          (binocularMode_ &&
           !etcap::nearEyeCalibrationGazeQualityUsable(rightResult))) {
        actionFeedback_ = QStringLiteral("暂未识别到眼睛，请保持眼睛清晰可见后重试");
        return false;
      }
      const bool leftFrozen = nearEyeProcessor_.freezeEyeModel();
      const bool rightFrozen =
          !binocularMode_ || rightNearEyeProcessor_.freezeEyeModel();
      if (!leftFrozen || !rightFrozen) {
        failCalibrationEyeModelFreeze(
            QStringLiteral("眼睛位置尚未稳定，请保持佩戴稳定后重试"));
        return false;
      }
    }

    if (!demoMode_ && !calibrationStartAllowedForTest_) {
      if (!startCalibrationRawRecording()) {
        failCalibrationEyeModelFreeze(
            QStringLiteral("无法创建校准录像文件，请检查保存位置后重试"));
        return false;
      }
    }

    calibrationMode_ = mode;
    calibrationSamples_.clear();
    binocularCalibrationSamples_.clear();
    calibrationSamplesPerPoint_.fill(0);
    calibrationBinocularPairsPerPoint_.fill(0);
    realWorldSamplesPerPoint_.assign(1, 0);
    realWorldBinocularPairsPerPoint_.assign(1, 0);
    realWorldPointIndex_ = 1;
    realWorldCompletedPoints_ = 0;
    realWorldAwaitingConfirm_ = false;
    calibrationTarget_ = etcap::CalibrationTarget{};
    screenPointIndex_ = 0;
    lastCalibrationEyeSequence_ = std::numeric_limits<uint32_t>::max();
    lastCalibrationBinocularEyeSequences_.fill(std::numeric_limits<uint32_t>::max());
    lastCalibrationSceneSequence_ = std::numeric_limits<uint32_t>::max();
    calibrationTargetSceneSequence_ = std::numeric_limits<uint32_t>::max();
    screenTargetDetectionGate_.reset();
    activeCalibrationModel_ = etcap::CalibrationModel::None;
    calibrationComparison_ = etcap::ModelComparison{};
    binocularGazeModel_ = etcap::BinocularGazeModel{};
    cyclopeanQuadraticModel_ = etcap::CyclopeanQuadraticModel{};
    cxCy2UvModel_ = etcap::BinocularCxCy2UvModel{};
    pupilLabsBinocularPipeline_.setModel(binocularGazeModel_);
    latestPupilLabsUpdate_ = etcap::PupilLabsGazeUpdate{};
    mappedGazeValid_ = false;
    mappedGazeStatus_.clear();
    resetCalibrationStability();
    ++calibrationTransitionGeneration_;
    calibrationGapActive_ = false;
    calibrationJudgingStarted_ = false;
    beginCalibrationGateLog();

    calibrationRunState_ = CalibrationRunState::WaitingForTarget;
    QScreen *screen = targetScreen;
    if (screen == nullptr && window() != nullptr) {
      screen = window()->screen();
    }
    if (screen == nullptr) {
      screen = QGuiApplication::primaryScreen();
    }
    const QSize screenSize = screen != nullptr ? screen->geometry().size() : QSize(1920, 1080);
    calibrationGridPoints_ = etcap::CalibrationGrid::screenSixteenPoints(screenSize);
    std::iota(calibrationPointOrder_.begin(), calibrationPointOrder_.end(), 1);
    if (!calibrationStartAllowedForTest_) {
      std::random_device rd;
      std::mt19937 rng(rd());
      std::shuffle(calibrationPointOrder_.begin(), calibrationPointOrder_.end(), rng);
    }
    if (calibrationMode_ == CalibrationMode::RealWorld) {
      calibrationPointElapsed_.restart();
      updateRealWorldCalibrationButtons();
      updateCalibrationStatus(1, 0,
                              QStringLiteral("请被试注视真实世界标定圆点卡片"));
    } else {
      const int firstPointId = currentCalibrationPointId();
      calibrationTargetWindow_.begin(screen);
      calibrationTargetWindow_.showProgress(0);
      calibrationTargetWindow_.showPoint(firstPointId, calibrationPointNormalizedForId(firstPointId));
      calibrationPointElapsed_.restart();
      updateRealWorldCalibrationButtons();
      updateCalibrationStatus(1, 0,
                              QStringLiteral("目标显示后等待 0.50 s 再开始稳定性判定"));
    }
    refreshStatus();
    update();
    return true;
  }

  void cancelCalibration() {
    if (!calibrationRunning()) {
      return;
    }
    const std::filesystem::path partialCalibrationDir = calibrationSessionDir_;
    stopCalibrationRawRecording();
    calibrationSessionDir_.clear();
    if (!partialCalibrationDir.empty()) {
      std::error_code removeErr;
      std::filesystem::remove_all(partialCalibrationDir, removeErr);
      if (removeErr) {
        qWarning("Failed to clean up cancelled calibration directory: %s",
                 removeErr.message().c_str());
      }
    }
    if (calibrationTargetWindow_.isVisible()) {
      calibrationTargetWindow_.finish();
    }
    calibrationRunState_ = CalibrationRunState::Cancelled;
    calibrationTarget_ = etcap::CalibrationTarget{};
    calibrationTargetSceneSequence_ = std::numeric_limits<uint32_t>::max();
    screenTargetDetectionGate_.reset();
    resetPupilLabsBinocularTracking();
    ++calibrationTransitionGeneration_;
    calibrationGapActive_ = false;
    calibrationJudgingStarted_ = false;
    calibrationPointElapsed_.invalidate();
    mappedGazeValid_ = false;
    mappedGazeStatus_.clear();
    resumeCalibrationEyeModels();
    realWorldAwaitingConfirm_ = false;
    updateRealWorldCalibrationButtons();
    calibrationStatusText_ = QStringLiteral("校准已取消");
    refreshStatus();
    update();
  }

  void confirmRealWorldNextPoint() {
    if (!calibrationRunning() || calibrationMode_ != CalibrationMode::RealWorld ||
        !realWorldAwaitingConfirm_) {
      return;
    }
    ++realWorldPointIndex_;
    if (static_cast<int>(realWorldSamplesPerPoint_.size()) < realWorldPointIndex_) {
      realWorldSamplesPerPoint_.resize(static_cast<std::size_t>(realWorldPointIndex_), 0);
    }
    if (static_cast<int>(realWorldBinocularPairsPerPoint_.size()) < realWorldPointIndex_) {
      realWorldBinocularPairsPerPoint_.resize(static_cast<std::size_t>(realWorldPointIndex_), 0);
    }
    realWorldAwaitingConfirm_ = false;
    calibrationTarget_ = etcap::CalibrationTarget{};
    calibrationTargetSceneSequence_ = std::numeric_limits<uint32_t>::max();
    screenTargetDetectionGate_.reset();
    resetCalibrationStability();
    calibrationJudgingStarted_ = false;
    calibrationPointElapsed_.restart();
    updateRealWorldCalibrationButtons();
    updateCalibrationStatus(realWorldPointIndex_, 0,
                            QStringLiteral("请被试注视下一个标定圆点位置"));
    update();
  }

  void finishRealWorldCalibration() {
    if (!calibrationRunning() || calibrationMode_ != CalibrationMode::RealWorld) {
      return;
    }
    if (realWorldCompletedPoints_ < etcap::kMinimumRealWorldCalibrationPoints) {
      actionFeedback_ = QStringLiteral("至少完成 %1 个校准点后才能结束校准")
                            .arg(etcap::kMinimumRealWorldCalibrationPoints);
      update();
      return;
    }
    const std::size_t completedSamples =
        static_cast<std::size_t>(realWorldCompletedPoints_) *
        static_cast<std::size_t>(etcap::kCalibrationSamplesRequiredPerPoint);
    if (calibrationSamples_.size() > completedSamples) {
      calibrationSamples_.resize(completedSamples);
    }
    if (binocularMode_ && binocularCalibrationSamples_.size() > completedSamples) {
      binocularCalibrationSamples_.resize(completedSamples);
    }
    finishCalibration();
    update();
  }

  void beginCalibrationGateLog() {
    lastCalibrationGateDiagnostic_.clear();
    QFile log(calibrationGateLogPath_);
    if (!log.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
      return;
    }
    const QString sessionStart =
        QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    const QString header =
        QStringLiteral("# XDCLAB-CAP lite calibration gate diagnostics\n"
                       "session_start=%1 mode=%2\n"
                       "# timestamp point block_reason detail target_valid target_current "
                       "left_roi_stable left_stable_seconds left_diff_max "
                       "right_roi_stable right_stable_seconds right_diff_max "
                       "left_3d_valid left_confidence left_model_confidence "
                       "right_3d_valid right_confidence right_model_confidence "
                       "latest_update_kind pair_current pair_count left_sequence "
                       "right_sequence left_scene_delta_ms right_scene_delta_ms\n")
            .arg(sessionStart,
                 binocularMode_ ? QStringLiteral("binocular")
                                : QStringLiteral("monocular"));
    log.write(header.toUtf8());
  }

  [[nodiscard]] QString calibrationSampleWaitReason(
      const etcap::CalibrationPointGateDecision &decision) const {
    if (decision.acceptSample) {
      return QStringLiteral("已采集有效样本，等待下一组新帧");
    }
    using Rejection = etcap::CalibrationPointGateRejection;
    switch (decision.rejection) {
    case Rejection::TargetUnavailable: return QStringLiteral("当前前视目标不可用于采样");
    case Rejection::EyeRoiUnstable: return QStringLiteral("等待近眼 ROI 稳定");
    case Rejection::LeftEyeInvalid:
      return binocularMode_ ? QStringLiteral("等待左侧近眼有效的 3D 结果")
                            : QStringLiteral("等待近眼有效的 3D 结果");
    case Rejection::RightEyeInvalid: return QStringLiteral("等待右侧近眼有效的 3D 结果");
    case Rejection::PairNotCurrent: return QStringLiteral("等待新双目样本");
    case Rejection::SequenceReused: return QStringLiteral("等待未采过的新帧");
    case Rejection::TimestampInvalid: return QStringLiteral("等待有效时间戳");
    case Rejection::EyeSceneTimeDeltaExceeded: return QStringLiteral("近眼和前视时间差过大");
    case Rejection::PointComplete: return QStringLiteral("当前点已采满");
    case Rejection::None: break;
    }
    return QStringLiteral("等待有效样本");
  }

  void appendCalibrationGateDiagnostic(int displayStep, const QString &detail) {
    etcap::BinocularEyeObservation eye0;
    etcap::BinocularEyeObservation eye1;
    if (binocularMode_) {
      eye0 = binocularObservation(rightNearEyeResult_, 0);
      eye1 = binocularObservation(nearEyeResult_, 1);
    }
    const bool hasPair = binocularMode_ && eye0.valid && eye1.valid;
    const bool pairCurrent = hasPair;
    const bool targetCurrent =
        calibrationTarget_.valid &&
        calibrationTargetSceneSequence_ == sceneSnapshot_.sequence;
    const bool leftEyeRoiStable = hasStableNearEyeRoi();
    const bool rightEyeRoiStable = hasStableRightNearEyeRoi();
    const bool leftEye3dValid =
        binocularMode_ ? eye1.valid : hasRealtimeNearEyeGaze();
    const bool rightEye3dValid = binocularMode_ && eye0.valid;
    const bool sceneTimestampAvailable =
        hasPair && sceneSnapshot_.hasFrame &&
        std::isfinite(sceneSnapshot_.steadySeconds) &&
        std::isfinite(eye0.timestampSeconds) &&
        std::isfinite(eye1.timestampSeconds);
    const double leftSceneDeltaMs =
        sceneTimestampAvailable
            ? (eye1.timestampSeconds - sceneSnapshot_.steadySeconds) * 1000.0
            : std::numeric_limits<double>::quiet_NaN();
    const double rightSceneDeltaMs =
        sceneTimestampAvailable
            ? (eye0.timestampSeconds - sceneSnapshot_.steadySeconds) * 1000.0
            : std::numeric_limits<double>::quiet_NaN();
    const int targetId = currentCalibrationPointId();
    const int pairCount = calibrationBinocularPairCountForPoint(targetId);
    const uint32_t leftEyeSequence =
        hasPair ? static_cast<uint32_t>(eye1.sequence) : nearEyeResult_.frame.sequence;
    const uint32_t rightEyeSequence =
        hasPair ? static_cast<uint32_t>(eye0.sequence) : rightNearEyeResult_.frame.sequence;
    QString oneLineDetail = detail;
    oneLineDetail.replace(QLatin1Char('\r'), QLatin1Char(' '));
    oneLineDetail.replace(QLatin1Char('\n'), QLatin1Char(' '));
    // Use the reason from the actual sampling path, not a second gate with
    // different inputs. Display order and grid target ID differ when shuffled.
    const QString diagnostic =
        QStringLiteral(
            "point=%1/16 target_id=%2 block_reason=%3 detail=%3 "
            "target_valid=%4 target_current=%5 "
            "left_roi_stable=%6 left_stable_seconds=%7 left_diff_max=%8 "
            "right_roi_stable=%9 right_stable_seconds=%10 right_diff_max=%11 "
            "left_3d_valid=%12 left_confidence=%13 left_model_confidence=%14 "
            "right_3d_valid=%15 right_confidence=%16 right_model_confidence=%17 "
            "latest_update_kind=%18 pair_current=%19 pair_count=%20/%21 "
            "left_sequence=%22 right_sequence=%23 "
            "left_scene_delta_ms=%24 right_scene_delta_ms=%25")
            .arg(displayStep)
            .arg(targetId)
            .arg(oneLineDetail)
            .arg(calibrationLogBoolean(calibrationTarget_.valid),
                 calibrationLogBoolean(targetCurrent),
                 calibrationLogBoolean(leftEyeRoiStable),
                 calibrationLogNumber(nearEyeResult_.stableSeconds),
                 calibrationLogNumber(nearEyeResult_.diffMaxNorm),
                 calibrationLogBoolean(rightEyeRoiStable),
                 calibrationLogNumber(rightNearEyeResult_.stableSeconds),
                 calibrationLogNumber(rightNearEyeResult_.diffMaxNorm),
                 calibrationLogBoolean(leftEye3dValid),
                 calibrationLogNumber(nearEyeResult_.eyeModel.confidence),
                 calibrationLogNumber(nearEyeResult_.eyeModel.modelConfidence),
                 calibrationLogBoolean(rightEye3dValid),
                 calibrationLogNumber(rightNearEyeResult_.eyeModel.confidence),
                 calibrationLogNumber(rightNearEyeResult_.eyeModel.modelConfidence),
                 pupilLabsUpdateKindName(latestPupilLabsUpdate_.kind),
                 calibrationLogBoolean(pairCurrent))
            .arg(pairCount)
            .arg(etcap::kCalibrationSamplesRequiredPerPoint)
            .arg(leftEyeSequence)
            .arg(rightEyeSequence)
            .arg(calibrationLogNumber(leftSceneDeltaMs),
                 calibrationLogNumber(rightSceneDeltaMs));
    if (diagnostic == lastCalibrationGateDiagnostic_) {
      return;
    }
    QFile log(calibrationGateLogPath_);
    if (!log.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
      return;
    }
    const QString entry =
        QStringLiteral("timestamp=%1 %2\n")
            .arg(QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs),
                 diagnostic);
    if (log.write(entry.toUtf8()) >= 0) {
      lastCalibrationGateDiagnostic_ = diagnostic;
    }
  }

  void updateCalibrationStatus(int pointIndex, int samplesForPoint, const QString &detail) {
    if (calibrationMode_ == CalibrationMode::RealWorld) {
      calibrationStatusText_ = detail.isEmpty()
          ? QStringLiteral("真实世界校准 第 %1 点（已采集 %2/%3）")
                .arg(pointIndex)
                .arg(samplesForPoint)
                .arg(etcap::kCalibrationSamplesRequiredPerPoint)
          : detail;
    } else {
      calibrationStatusText_ = QStringLiteral("校准点 %1/%2：请稳定注视圆点（已采集 %3/%4）")
                                   .arg(pointIndex)
                                   .arg(etcap::kCalibrationPointCount)
                                   .arg(samplesForPoint)
                                   .arg(etcap::kCalibrationSamplesRequiredPerPoint);
    }
    appendCalibrationGateDiagnostic(pointIndex, detail);
  }

  etcap::CalibrationPointGateDecision
  appendCalibrationSample(int pointIndex, const etcap::CalibrationTarget &target) {
    etcap::CalibrationPointGateDecision unavailable;
    unavailable.rejection = etcap::CalibrationPointGateRejection::TargetUnavailable;
    const bool realWorldMode = calibrationMode_ == CalibrationMode::RealWorld;
    if (pointIndex < 1 || (!realWorldMode && pointIndex > etcap::kCalibrationPointCount)) {
      return unavailable;
    }
    const std::size_t pointOffset = static_cast<std::size_t>(pointIndex - 1);
    if (realWorldMode) {
      if (realWorldSamplesPerPoint_.size() <= pointOffset) {
        realWorldSamplesPerPoint_.resize(pointOffset + 1, 0);
      }
      if (realWorldBinocularPairsPerPoint_.size() <= pointOffset) {
        realWorldBinocularPairsPerPoint_.resize(pointOffset + 1, 0);
      }
    }
    etcap::BinocularEyeObservation eye0;
    etcap::BinocularEyeObservation eye1;
    cv::Vec3d sceneRay;
    if (binocularMode_) {
      eye0 = binocularObservation(rightNearEyeResult_, 0);
      eye1 = binocularObservation(nearEyeResult_, 1);
    }
    const bool left2dValid = nearEyeResult_.pupilDetected && nearEyeResult_.pupil.valid;
    const bool right2dValid =
        binocularMode_ && rightNearEyeResult_.pupilDetected && rightNearEyeResult_.pupil.valid;
    const bool hasPair = binocularMode_ && ((eye0.valid && eye1.valid) || (left2dValid && right2dValid));
    const bool sceneRayValid =
        !binocularMode_ ||
        etcap::scenePixelToUnitRay(target.center, activeSceneIntrinsics_, &sceneRay);

    etcap::CalibrationPointGateInput gateInput;
    gateInput.binocularMode = binocularMode_;
    gateInput.targetValid = target.valid && sceneRayValid;
    gateInput.targetCurrent = calibrationTargetSceneSequence_ == sceneSnapshot_.sequence;
    gateInput.leftEyeRoiStable = hasStableNearEyeRoi();
    gateInput.leftEye3dValid = left2dValid || (binocularMode_ ? eye1.valid : hasRealtimeNearEyeGaze());
    gateInput.rightEyeRoiStable = hasStableRightNearEyeRoi();
    gateInput.rightEye3dValid = binocularMode_ && (right2dValid || eye0.valid);
    gateInput.pairCurrent = hasPair;
    gateInput.sceneSequence = sceneSnapshot_.sequence;
    gateInput.leftEyeSequence =
        binocularMode_ && hasPair ? static_cast<uint32_t>(eye1.sequence)
                                  : nearEyeResult_.frame.sequence;
    gateInput.rightEyeSequence =
        binocularMode_ && hasPair ? static_cast<uint32_t>(eye0.sequence)
                                  : rightNearEyeResult_.frame.sequence;
    gateInput.lastAcceptedSceneSequence = lastCalibrationSceneSequence_;
    gateInput.lastAcceptedLeftEyeSequence =
        binocularMode_ ? lastCalibrationBinocularEyeSequences_[1]
                       : lastCalibrationEyeSequence_;
    gateInput.lastAcceptedRightEyeSequence = lastCalibrationBinocularEyeSequences_[0];
    gateInput.sceneTimestampSeconds = sceneSnapshot_.steadySeconds;
    gateInput.leftEyeTimestampSeconds =
        binocularMode_ && hasPair ? eye1.timestampSeconds : nearEyeResult_.frame.steadySeconds;
    gateInput.rightEyeTimestampSeconds =
        binocularMode_ && hasPair ? eye0.timestampSeconds : rightNearEyeResult_.frame.steadySeconds;
    gateInput.acceptedMonocularSampleCount =
        realWorldMode ? realWorldSamplesPerPoint_[pointOffset]
                      : calibrationSamplesPerPoint_[pointOffset];
    gateInput.acceptedBinocularPairCount =
        realWorldMode ? realWorldBinocularPairsPerPoint_[pointOffset]
                      : calibrationBinocularPairsPerPoint_[pointOffset];
    const etcap::CalibrationPointGateDecision decision =
        etcap::evaluateCalibrationPointGate(gateInput);
    if (!decision.acceptSample) {
      return decision;
    }
    int &sampleCount = realWorldMode ? realWorldSamplesPerPoint_[pointOffset] : calibrationSamplesPerPoint_[pointOffset];
    const pye3d::Pye3dResult &model = nearEyeResult_.eyeModel;
    etcap::NinePointSample sample;
    sample.pointIndex = pointIndex;
    sample.sampleIndex = sampleCount + 1;
    sample.targetPx = target.center;
    sample.targetRadiusPx = target.radiusPx;
    sample.targetConfidence = target.confidence;
    sample.sphereCenterEye = binocularMode_ ? eye1.sphereCenter : model.sphereCenter;
    sample.circleNormalEye = binocularMode_ ? eye1.circleNormal : model.circleNormal;
    sample.phiRadians = binocularMode_ ? eye1.phiRadians : model.phi;
    sample.thetaRadians = binocularMode_ ? eye1.thetaRadians : model.theta;
    sample.gazeConfidence = binocularMode_ ? eye1.confidence : model.confidence;
    sample.gazeModelConfidence =
        binocularMode_ ? eye1.modelConfidence : model.modelConfidence;
    sample.leftNearEyeRoiStable = hasStableNearEyeRoi();
    sample.rightNearEyeRoiStable = binocularMode_ && hasStableRightNearEyeRoi();
    sample.nearEyeRoiGatePassed = sample.leftNearEyeRoiStable ||
                                  sample.rightNearEyeRoiStable;
    // Preserve the legacy field as a left-eye compatibility alias.
    sample.nearEye2dStable = sample.leftNearEyeRoiStable;
    sample.nearEyeStableSeconds = nearEyeResult_.stableSeconds;
    sample.nearEyeDiffMeanNorm = nearEyeResult_.diffMeanNorm;
    sample.nearEyeDiffMaxNorm = nearEyeResult_.diffMaxNorm;
    if (binocularMode_) {
      sample.rightNearEyeStableSeconds = rightNearEyeResult_.stableSeconds;
      sample.rightNearEyeDiffMeanNorm = rightNearEyeResult_.diffMeanNorm;
      sample.rightNearEyeDiffMaxNorm = rightNearEyeResult_.diffMaxNorm;
    }
    sample.leftPupilValid = left2dValid;
    sample.pupilCenterPx = QPointF(nearEyeResult_.pupil.cx, nearEyeResult_.pupil.cy);
    sample.rightPupilValid = right2dValid;
    if (right2dValid) {
      sample.rightPupilCenterPx = QPointF(rightNearEyeResult_.pupil.cx, rightNearEyeResult_.pupil.cy);
    }
    sample.pupilMajorRadiusPx = nearEyeResult_.pupil.majorRadius;
    sample.pupilMinorRadiusPx = nearEyeResult_.pupil.minorRadius;
    sample.pupilThetaRadians = nearEyeResult_.pupil.thetaRadians;
    sample.eyeSequence = gateInput.leftEyeSequence;
    sample.sceneSequence = sceneSnapshot_.sequence;
    sample.eyeSteadySeconds = gateInput.leftEyeTimestampSeconds;
    sample.sceneSteadySeconds = sceneSnapshot_.steadySeconds;
    calibrationSamples_.push_back(sample);
    if (binocularMode_) {
      etcap::BinocularCalibrationSample binocularSample;
      binocularSample.sceneRay = sceneRay;
      binocularSample.eye0 = eye0;
      binocularSample.eye1 = eye1;
      binocularCalibrationSamples_.push_back(binocularSample);
      lastCalibrationBinocularEyeSequences_[0] =
          static_cast<uint32_t>(eye0.sequence);
      lastCalibrationBinocularEyeSequences_[1] =
          static_cast<uint32_t>(eye1.sequence);
      if (realWorldMode) {
        ++realWorldBinocularPairsPerPoint_[pointOffset];
      } else {
        ++calibrationBinocularPairsPerPoint_[pointOffset];
      }
    }
    ++sampleCount;
    lastCalibrationEyeSequence_ = sample.eyeSequence;
    lastCalibrationSceneSequence_ = sceneSnapshot_.sequence;
    return decision;
  }

  bool loadActiveSceneIntrinsics(etcap::SceneCameraIntrinsics *intrinsics, QString *error) const {
    const QString fileName = QStringLiteral("scene_camera_intrinsics.json");
    const QStringList candidates = {
        QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("config/") + fileName),
        QDir::current().filePath(QStringLiteral("config/") + fileName),
        QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("../config/") + fileName)};
    for (const QString &candidate : candidates) {
      if (QFileInfo::exists(candidate) && etcap::loadSceneCameraIntrinsics(candidate, intrinsics, error)) {
        return true;
      }
    }
    if (error != nullptr && error->isEmpty()) {
      *error = QStringLiteral("未找到场景相机内参文件。");
    }
    return false;
  }

  bool loadActiveBinocularRigExtrinsics(etcap::BinocularRigExtrinsics *rig,
                                        QString *error) const {
    const QString fileName = QStringLiteral("eye_fisheye_calibration.yaml");
    const QStringList candidates = {
        QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("config/") + fileName),
        QDir::current().filePath(QStringLiteral("config/") + fileName),
        QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("../config/") + fileName)};
    std::string loadError;
    for (const QString &candidate : candidates) {
      if (!QFileInfo::exists(candidate)) {
        continue;
      }
      if (etcap::loadLiteBinocularRigExtrinsics(
              std::filesystem::path(candidate.toStdWString()), rig, &loadError)) {
        if (error != nullptr) {
          error->clear();
        }
        return true;
      }
    }
    if (error != nullptr) {
      *error = loadError.empty()
                   ? QStringLiteral("未找到 eye_fisheye_calibration.yaml")
                   : QString::fromStdString(loadError);
    }
    return false;
  }

  void finishCalibration() {
    stopCalibrationRawRecording();
    calibrationRunState_ = CalibrationRunState::Fitting;
    ++calibrationTransitionGeneration_;
    calibrationGapActive_ = false;
    calibrationJudgingStarted_ = false;
    calibrationPointElapsed_.invalidate();
    calibrationTargetWindow_.finish();
    realWorldAwaitingConfirm_ = false;
    updateRealWorldCalibrationButtons();
    const bool realWorldMode = calibrationMode_ == CalibrationMode::RealWorld;
    QString error;
    int resolvedPointCount = etcap::kCalibrationPointCount;
    const bool samplesValid = realWorldMode
        ? etcap::hasVariablePointCalibrationSampleSet(
              calibrationSamples_, etcap::kMinimumRealWorldCalibrationPoints,
              &resolvedPointCount, &error)
        : etcap::hasCompleteCalibrationSampleSet(calibrationSamples_, &error);
    if (!samplesValid) {
      failCalibration(error.isEmpty() ? QStringLiteral("校准数据不完整，请重新校准") : error);
      return;
    }
    const std::size_t requiredSampleCount =
        static_cast<std::size_t>(resolvedPointCount) *
        static_cast<std::size_t>(etcap::kCalibrationSamplesRequiredPerPoint);
    if (binocularMode_ && binocularCalibrationSamples_.size() != requiredSampleCount) {
      failCalibration(
          QStringLiteral("双目校准数据不完整，请重新校准"));
      return;
    }
    etcap::SceneCameraIntrinsics intrinsics;
    if (!loadActiveSceneIntrinsics(&intrinsics, &error)) {
      failCalibration(QStringLiteral("缺少场景相机配置，无法完成校准。请联系技术支持"));
      return;
    }
    activeSceneIntrinsics_ = intrinsics;
    cxCy2UvModel_ = etcap::fitBinocularCxCy2UvModel(
        calibrationSamples_, binocularMode_, intrinsics);
    calibrationComparison_ = etcap::fitAndSelectCalibrationModels(
        calibrationSamples_, intrinsics, realWorldMode);
    activeCalibrationModel_ = calibrationComparison_.selected;
    cyclopeanQuadraticModel_ =
        binocularMode_ ? etcap::fitCyclopeanQuadraticModel(
                             calibrationSamples_, binocularCalibrationSamples_, intrinsics,
                             activeBinocularRigExtrinsics_, realWorldMode)
                       : etcap::CyclopeanQuadraticModel{};
    std::string binocularError;
    const bool binocularFitSucceeded =
        !binocularMode_ || etcap::fitPupilLabsBinocularModel(
                               binocularCalibrationSamples_, activeBinocularRigExtrinsics_,
                               &binocularGazeModel_, &binocularError);
    if (binocularMode_ && binocularFitSucceeded) {
      updateBinocularPixelErrorReport(
          calibrationSamples_, binocularCalibrationSamples_, intrinsics,
          &binocularGazeModel_);
    }
    const bool hasValidMapping = cxCy2UvModel_.valid() ||
                                 etcap::hasRequiredCalibrationMapping(
                                     binocularMode_, activeCalibrationModel_,
                                     cyclopeanQuadraticModel_.valid);
    if (!hasValidMapping) {
      failCalibration(binocularMode_
                          ? QStringLiteral("双目校准质量不足，请调整佩戴后重试")
                          : QStringLiteral("校准质量不足，请调整佩戴后重试"));
      return;
    }
    // Best-effort 3D model freeze only; 2D cxcy2uv_quadratic does not fail if 3D pye3d is unconverged.
    if (!cxCy2UvModel_.valid() && !stabilizeCalibrationEyeModels()) {
      failCalibration(QStringLiteral("眼睛位置不稳定，请保持佩戴稳定后重新校准"));
      return;
    }
    const std::filesystem::path output =
        !calibrationSessionDir_.empty()
            ? std::exchange(calibrationSessionDir_, {})
            : createSessionOutputDirectory(etcap::SessionOutputKind::Calibration);
    if (output.empty() || !etcap::writeNinePointCalibrationResult(
            output, calibrationOutputModeName(), calibrationSamples_, calibrationComparison_,
            binocularMode_ ? &binocularGazeModel_ : nullptr, &error)) {
      failCalibration(QStringLiteral("无法保存校准结果，请检查保存位置后重试"));
      return;
    }
    QImage completionImage;
    {
      etcap::ActiveMappingSnapshotContext snapshotContext;
      etcap::CalibrationMappingReportContext reportContext;
      const int nearEyeInputRotationDegrees = eye_.spec().rotate180 ? 180 : 0;
      if (binocularMode_) {
        snapshotContext.rightNearEyeInputRotationDegrees =
            rightEye_.spec().rotate180 ? 180 : 0;
        reportContext.binocularSamples = &binocularCalibrationSamples_;
        reportContext.sceneIntrinsics = &activeSceneIntrinsics_;
        snapshotContext.sceneIntrinsics = &activeSceneIntrinsics_;
        if (binocularMappingMethod_ == BinocularMappingMethod::PupilLabsGeometry) {
          snapshotContext.kind = etcap::ActiveMappingSnapshotKind::PupilLabsGeometry;
          snapshotContext.binocularModel = &binocularGazeModel_;
          reportContext.binocularModel = &binocularGazeModel_;
        } else {
          snapshotContext.kind = etcap::ActiveMappingSnapshotKind::CyclopeanQuadratic;
          snapshotContext.cyclopeanModel = &cyclopeanQuadraticModel_;
          reportContext.cyclopeanModel = &cyclopeanQuadraticModel_;
        }
      }
      if (cxCy2UvModel_.valid()) {
        reportContext.cxCy2UvModel = &cxCy2UvModel_;
        reportContext.cxCy2UvBinocular = binocularMode_;
        reportContext.sceneIntrinsics = &activeSceneIntrinsics_;
        QString cxcyError;
        (void)etcap::writeCxCy2UvMappingJson(
            output, cxCy2UvModel_, binocularMode_,
            activeSceneIntrinsics_.valid ? activeSceneIntrinsics_.imageWidth : 1920,
            activeSceneIntrinsics_.valid ? activeSceneIntrinsics_.imageHeight : 1080,
            &cxcyError);
      }
      QString snapshotError;
      const bool mappingSaved = etcap::writeActiveMappingSnapshot(
          output, activeCalibrationModel_, calibrationComparison_,
          nearEyeInputRotationDegrees, snapshotContext, &snapshotError);
      QString reportError;
      const bool reportSaved =
          mappingSaved && etcap::writeCalibrationMappingReport(
                              output, activeCalibrationModel_, calibrationSamples_,
                              calibrationComparison_, reportContext, &reportError);
      if (reportSaved) {
        // The worker can remove the on-disk PNG after embedding it in the XDC.
        completionImage.load(QString::fromStdWString(
            (output / etcap::kCalibrationMappingReportFileName).wstring()), "PNG");
      }
      if (reportSaved && !demoMode_ && !calibrationStartAllowedForTest_ &&
          !lastCalibrationQualityStats_.empty()) {
        PackagingJob job;
        job.sessionDir = output;
        job.qualityStats = lastCalibrationQualityStats_;
        job.kitLabel = etcap::hardwareKitName(activeHardwareKit_);
        job.backendLabel = etcap::captureBackendName(scene_.spec().backend);
        job.calSummary = readCalibrationSummaryFromDir(output);
        job.isCalibration = true;
        enqueuePackagingJob(std::move(job));
      }
    }
    if (binocularMode_ && binocularFitSucceeded) {
      pupilLabsBinocularPipeline_.setModel(binocularGazeModel_);
      latestPupilLabsUpdate_ = etcap::PupilLabsGazeUpdate{};
    }
    calibrationRunState_ = CalibrationRunState::Completed;
    calibrationStatusText_.clear();
    updateRealWorldCalibrationButtons();
    if (active_ && !completionImage.isNull()) {
      etcap::createCalibrationCompletionDialog(this, completionImage)->show();
    }
  }

  void refreshCalibration() {
    if (!calibrationRunning() || scenePreviewImage_.isNull()) {
      return;
    }
    const bool realWorldMode = calibrationMode_ == CalibrationMode::RealWorld;
    const int pointIndex = currentCalibrationPointId();
    const int displayStep = realWorldMode ? realWorldPointIndex_ : (screenPointIndex_ + 1);
    int sampleCount = calibrationSampleCountForPoint(pointIndex);
    if (calibrationGapActive_ || (realWorldMode && realWorldAwaitingConfirm_)) {
      return;
    }
    if (!calibrationJudgingStarted_) {
      if (!calibrationPointElapsed_.isValid()) {
        calibrationPointElapsed_.restart();
      }
      if (calibrationPointElapsed_.elapsed() < kCalibrationJudgeDelayMs) {
        updateCalibrationStatus(displayStep, sampleCount,
                                QStringLiteral("目标显示后等待 0.50 s 再开始稳定性判定"));
        return;
      }
      calibrationJudgingStarted_ = true;
      resetCalibrationStability();
      calibrationTarget_ = etcap::CalibrationTarget{};
      calibrationTargetSceneSequence_ = std::numeric_limits<uint32_t>::max();
      screenTargetDetectionGate_.reset();
      updateCalibrationStatus(displayStep, sampleCount,
                              QStringLiteral("等待任一近眼 ROI 连续稳定 0.50 s"));
      return;
    }
    // Screen-target extraction is throttled to 10 Hz. Don't spend a slot on a
    // tick when the eye result is unusable or has already been sampled.
    if (!hasCalibrationRoiStability()) {
      calibrationTarget_ = etcap::CalibrationTarget{};
      calibrationTargetSceneSequence_ = std::numeric_limits<uint32_t>::max();
      screenTargetDetectionGate_.reset();
      updateCalibrationStatus(displayStep, sampleCount,
                              QStringLiteral("等待近眼 ROI 稳定，通过后识别屏幕圆点"));
      return;
    }
    const bool gazeReady = hasCalibrationGaze();
    const auto lastLeftSequence = binocularMode_ ? lastCalibrationBinocularEyeSequences_[1]
                                                : lastCalibrationEyeSequence_;
    const bool freshEyes = nearEyeResult_.frame.sequence != lastLeftSequence &&
        (!binocularMode_ || rightNearEyeResult_.frame.sequence != lastCalibrationBinocularEyeSequences_[0]);
    if (screenTargetDetectionGate_.shouldDetect(scenePreviewSequence_,
                                                sceneSnapshot_.steadySeconds,
                                                gazeReady && freshEyes)) {
      calibrationTarget_ = etcap::detectScreenTarget(scenePreviewImage_);
      calibrationTargetSceneSequence_ = scenePreviewSequence_;
    }
    if (!gazeReady) {
      updateCalibrationStatus(displayStep, sampleCount,
                              QStringLiteral("近眼 ROI 已稳定，等待有效的 3D 结果"));
      return;
    }
    if (!freshEyes) {
      updateCalibrationStatus(displayStep, sampleCount, QStringLiteral("等待未采过的近眼新帧"));
      return;
    }
    if (!calibrationTarget_.valid || pointIndex < 1 ||
        (!realWorldMode && pointIndex > etcap::kCalibrationPointCount)) {
      updateCalibrationStatus(displayStep, sampleCount,
                              calibrationTarget_.detail.isEmpty() ? QStringLiteral("等待目标识别")
                                                                  : calibrationTarget_.detail);
      return;
    }
    if (calibrationTargetSceneSequence_ != sceneSnapshot_.sequence) {
      updateCalibrationStatus(displayStep, sampleCount,
                              QStringLiteral("近眼 ROI 已稳定，等待前视目标检测帧"));
      return;
    }
    const etcap::CalibrationPointGateDecision gateDecision =
        appendCalibrationSample(pointIndex, calibrationTarget_);
    sampleCount = calibrationSampleCountForPoint(pointIndex);
    if (!gateDecision.advancePoint) {
      updateCalibrationStatus(displayStep, sampleCount, calibrationSampleWaitReason(gateDecision));
      return;
    }
    if (realWorldMode) {
      realWorldCompletedPoints_ = realWorldPointIndex_;
      realWorldAwaitingConfirm_ = true;
      updateRealWorldCalibrationButtons();
      updateCalibrationStatus(
          displayStep, sampleCount,
          QStringLiteral("第 %1 点校准完成，请确认进入下一校准点或结束校准")
              .arg(realWorldPointIndex_));
      update();
      return;
    }
    calibrationTargetWindow_.showProgress(displayStep);
    ++screenPointIndex_;
    if (screenPointIndex_ >= etcap::kCalibrationPointCount) {
      finishCalibration();
      return;
    }
    calibrationTarget_ = etcap::CalibrationTarget{};
    calibrationTargetSceneSequence_ = std::numeric_limits<uint32_t>::max();
    screenTargetDetectionGate_.reset();
    resetCalibrationStability();
    calibrationTargetWindow_.showGap();
    calibrationGapActive_ = true;
    calibrationJudgingStarted_ = false;
    calibrationPointElapsed_.invalidate();
    calibrationRunState_ = CalibrationRunState::WaitingForTarget;
    const std::uint64_t transitionGeneration = ++calibrationTransitionGeneration_;
    const int nextPointOffset = screenPointIndex_;
    QTimer::singleShot(kCalibrationPointGapMs, this,
                       [this, transitionGeneration, nextPointOffset] {
      if (!calibrationRunning() || !calibrationGapActive_ ||
          transitionGeneration != calibrationTransitionGeneration_ ||
          nextPointOffset != screenPointIndex_) {
        return;
      }
      calibrationGapActive_ = false;
      const int nextPointId = currentCalibrationPointId();
      calibrationTargetWindow_.showPoint(
          nextPointId, calibrationPointNormalizedForId(nextPointId));
      calibrationPointElapsed_.restart();
      updateCalibrationStatus(
          screenPointIndex_ + 1,
          etcap::calibrationPointSampleCount(calibrationSamplesPerPoint_, nextPointId),
          QStringLiteral("目标显示后等待 0.50 s 再开始稳定性判定"));
    });
    const int upcomingPointId = currentCalibrationPointId();
    updateCalibrationStatus(
        screenPointIndex_ + 1,
        etcap::calibrationPointSampleCount(calibrationSamplesPerPoint_, upcomingPointId),
        QStringLiteral("等待识别屏幕圆点"));
  }

  void refreshPreviewImage(const Snapshot &snapshot, QImage &image, uint32_t &sequence, bool flip) {
    if (!snapshot.hasFrame) {
      image = QImage();
      sequence = 0;
      return;
    }
    if (sequence == snapshot.sequence) {
      return;
    }
    image = QImage::fromData(snapshot.jpeg, "JPG");
    if (flip && !image.isNull()) {
      image = image.mirrored(true, true);
    }
    sequence = snapshot.sequence;
  }

  void refreshStatus() {
    const bool eyeLive = eyeSnapshot_.hasFrame;
    const bool sceneLive = sceneSnapshot_.hasFrame;
    const QString missingCameraBanner =
        demoMode_ ? QString() : missingCameraBannerText();
    if (nativeRecoveryBusy()) {
      banner_ = nativeRecoveryFuture_.valid()
                    ? QStringLiteral("正在恢复相机驱动，请完成管理员授权并保持 USB 连接")
                    : QStringLiteral("正在重新检测相机，等待各路新画面");
      stage_.clear();
      cameraState_ = QStringLiteral("相机驱动恢复");
      actionFeedback_ = banner_;
      return;
    }
    if (recording_) {
      const qint64 elapsedMs = recordingElapsed_.isValid() ? recordingElapsed_.elapsed() : 0;
      const bool cameraDisconnectedNow = !missingCameraBanner.isEmpty();
      if (cameraDisconnectedNow && !recordingDisconnectActive_) {
        recordingDisconnectActive_ = true;
        recordingDisconnectStartMs_ = elapsedMs;
        ++recordingDisconnectCount_;
      } else if (!cameraDisconnectedNow && recordingDisconnectActive_) {
        recordingDisconnectActive_ = false;
        const qint64 gapMs = qMax<qint64>(0, elapsedMs - recordingDisconnectStartMs_);
        recordingTotalDisconnectMs_ += gapMs;
        recordingDisconnectIntervals_.push_back(
            QStringLiteral("%1-%2")
                .arg(formatRecordingOffsetMmSs(recordingDisconnectStartMs_),
                     formatRecordingOffsetMmSs(elapsedMs)));
      }
      stage_ = QStringLiteral("正在录制眼动数据");
      cameraState_ = QStringLiteral("设备采集中");
      const std::uint64_t dropped = eye_.recordingStats().droppedByWriterQueue +
                                    scene_.recordingStats().droppedByWriterQueue +
                                    (binocularMode_
                                         ? rightEye_.recordingStats().droppedByWriterQueue
                                         : 0U) +
                                    droppedFramesForTest_;
      const std::uint64_t failedWrites = eye_.recordingStats().failedWrites +
                                         scene_.recordingStats().failedWrites +
                                         (binocularMode_
                                              ? rightEye_.recordingStats().failedWrites
                                              : 0U);
      const bool writeAnomaly = !analysisWriterError_.isEmpty() || failedWrites > 0;
      if (writeAnomaly) {
        banner_ = QStringLiteral("录像写入异常，请停止录制并检查保存位置");
      } else if (cameraDisconnectedNow) {
        banner_ = missingCameraBanner;
      } else if (dropped > 0) {
        banner_ = QStringLiteral("录制异常：已丢失 %1 帧，请检查磁盘写入负载").arg(dropped);
      } else {
        banner_.clear();
      }
      actionFeedback_ = writeAnomaly
                            ? QStringLiteral("录像写入异常，请停止录制并检查保存位置")
                            : dropped > 0
                                  ? QStringLiteral("正在录制，已丢失 %1 帧").arg(dropped)
                                  : QStringLiteral("正在录制，点击录制按钮停止");
      return;
    }
    if (!calibrationRunning() && nativeRecoveryNoticeActive()) {
      banner_ = missingCameraBanner;
      stage_.clear();
      cameraState_ = QStringLiteral("相机驱动恢复");
      actionFeedback_ = nativeRecoveryNotice_;
      return;
    }
    if (calibrationRunState_ != CalibrationRunState::Idle) {
      banner_ = missingCameraBanner;
      stage_ = calibrationRunning() ||
                       calibrationRunState_ == CalibrationRunState::Failed ||
                       calibrationRunState_ == CalibrationRunState::Completed
                   ? calibrationStatusText_
                   : QString();
      cameraState_ = calibrationRunning() ? QStringLiteral("校准进行中")
                   : calibrationRunState_ == CalibrationRunState::Cancelled ? QStringLiteral("校准已取消")
                                                                           : QStringLiteral("校准结果已生成");
      actionFeedback_.clear();
      return;
    }
    const std::size_t pendingPackaging = pendingPackagingCount();
    if (pendingPackaging > 0) {
      banner_ = missingCameraBanner;
      stage_.clear();
      cameraState_ = eyeLive ? QStringLiteral("近眼相机 · %1 FPS").arg(eyeSnapshot_.fps, 0, 'f', 0)
                             : QStringLiteral("设备连接中");
      actionFeedback_ = QStringLiteral("后台正在打包 %1 个会话（可随时开始下一次录制）")
                            .arg(pendingPackaging);
      return;
    }
    if (packagingFeedbackElapsed_.isValid() && packagingFeedbackElapsed_.elapsed() < 8000) {
      banner_ = missingCameraBanner;
      stage_.clear();
      cameraState_ = eyeLive ? QStringLiteral("近眼相机 · %1 FPS").arg(eyeSnapshot_.fps, 0, 'f', 0)
                             : QStringLiteral("设备连接中");
      actionFeedback_ = packagingFeedback_;
      return;
    }
    if (panel_ == Panel::Settings) {
      banner_ = missingCameraBanner;
      stage_.clear();
      cameraState_ = QStringLiteral("保持当前连接");
      actionFeedback_ = settingsFeedback_;
      return;
    }
    if (panel_ == Panel::Info) {
      banner_ = missingCameraBanner;
      stage_.clear();
      cameraState_ = softwareInformationText();
      actionFeedback_.clear();
      return;
    }
    if (panel_ == Panel::Device) {
      banner_ = missingCameraBanner;
      stage_.clear();
      cameraState_ = binocularMode_ ? QStringLiteral("双目设备设置") : QStringLiteral("单目设备设置");
      actionFeedback_.clear();
      return;
    }
    banner_ = missingCameraBanner;
    stage_.clear();
    const bool allCamerasLive =
        eyeLive && sceneLive && (!binocularMode_ || rightEyeSnapshot_.hasFrame);
    if (allCamerasLive) {
      discoveryFeedback_.clear();
    }
    cameraState_ = eyeLive ? QStringLiteral("近眼相机 · %1 FPS").arg(eyeSnapshot_.fps, 0, 'f', 0) :
                   (sceneLive ? QStringLiteral("前视相机 · %1 FPS").arg(sceneSnapshot_.fps, 0, 'f', 0) :
                    QStringLiteral("设备连接中"));
    if (stickyActionFeedbackActive()) {
      // Preserve recent explicit user/system feedback for a few seconds instead
      // of wiping it on the next 30Hz refresh tick.
    } else if (!allCamerasLive && !demoMode_ && !discoveryFeedback_.isEmpty()) {
      actionFeedback_ = discoveryFeedback_;
    } else {
      actionFeedback_.clear();
    }
  }

  void drawScenePreview(QPainter &painter) {
    const QRectF frame(0, 0, 1088, 700);
    painter.fillRect(frame, color("#000000"));

    if (!scenePreviewImage_.isNull()) {
      const QSize imageSize = scenePreviewImage_.size();
      const qreal scale = std::max(frame.width() / imageSize.width(), frame.height() / imageSize.height());
      const QSizeF scaled(imageSize.width() * scale, imageSize.height() * scale);
      const QRectF imageRect(frame.center() - QPointF(scaled.width() * 0.5, scaled.height() * 0.5), scaled);
      painter.save();
      painter.setClipRect(frame);
      painter.drawImage(imageRect, scenePreviewImage_);
      drawCalibrationSceneOverlay(painter, imageRect);
      drawMappedGazeOverlay(painter, imageRect, frame);
      painter.restore();
    }
  }

  void drawCalibrationSceneOverlay(QPainter &painter, const QRectF &imageRect) const {
    if (!calibrationRunning() || scenePreviewImage_.isNull() || imageRect.isEmpty()) {
      return;
    }
    const QSize sourceSize = scenePreviewImage_.size();
    const auto mapPoint = [&](const QPointF &source) {
      return QPointF(imageRect.left() + source.x() * imageRect.width() / sourceSize.width(),
                     imageRect.top() + source.y() * imageRect.height() / sourceSize.height());
    };
    painter.save();
    if (calibrationTarget_.valid) {
      const QPointF point = mapPoint(calibrationTarget_.center);
      const qreal radius = std::clamp<qreal>(
          calibrationTarget_.radiusPx * imageRect.width() / sourceSize.width(), 8.0, 28.0);
      painter.setBrush(Qt::NoBrush);
      painter.setPen(QPen(QColor("#101010"), 5.0));
      painter.drawEllipse(point, radius, radius);
      painter.setPen(QPen(color("#39d46a"), 2.0));
      painter.drawEllipse(point, radius, radius);
      painter.drawLine(point - QPointF(radius * 1.6, 0.0), point + QPointF(radius * 1.6, 0.0));
      painter.drawLine(point - QPointF(0.0, radius * 1.6), point + QPointF(0.0, radius * 1.6));
    }
    painter.restore();
  }

  [[nodiscard]] std::optional<QPointF> activeMappedGazePoint() const {
    if ((mappedGazeSource_ == QStringLiteral("test") ||
         mappedGazeSource_ == QStringLiteral("cxcy2uv_quadratic")) &&
        mappedGazeValid_ &&
        std::isfinite(mappedGazePoint_.x()) &&
        std::isfinite(mappedGazePoint_.y())) {
      return mappedGazePoint_;
    }
    if (binocularMode_ &&
        binocularMappingMethod_ == BinocularMappingMethod::CyclopeanQuadratic) {
      if (cyclopeanQuadraticPrediction_.valid &&
          std::isfinite(cyclopeanQuadraticPrediction_.point.x()) &&
          std::isfinite(cyclopeanQuadraticPrediction_.point.y())) {
        return cyclopeanQuadraticPrediction_.point;
      }
      return std::nullopt;
    }
    if (mappedGazeValid_ && std::isfinite(mappedGazePoint_.x()) &&
        std::isfinite(mappedGazePoint_.y())) {
      return mappedGazePoint_;
    }
    return std::nullopt;
  }

  void clearMappedGazeTrail() {
    mappedGazeTrail_.clear();
    mappedGazeHeatmapCache_.clear();
    mappedGazeTrailObservationValid_ = false;
  }

  [[nodiscard]] bool updateMappedGazeTrail(const QPointF &sourcePoint) {
    if (scenePreviewImage_.isNull()) {
      clearMappedGazeTrail();
      return false;
    }
    if (!gazeTrailElapsed_.isValid()) {
      gazeTrailElapsed_.start();
    }
    return mappedGazeTrail_.update(
        sourcePoint, gazeTrailElapsed_.elapsed(), scenePreviewImage_.size());
  }

  void refreshMappedGazeTrail() {
    if (!showGaze_ || scenePreviewImage_.isNull()) {
      clearMappedGazeTrail();
      return;
    }
    if (mappedGazeSource_ == QStringLiteral("test")) {
      return;
    }
    const std::optional<QPointF> gazePoint = activeMappedGazePoint();
    if (!gazePoint) {
      if (!mappedGazeTrail_.empty()) {
        if (!gazeTrailElapsed_.isValid()) {
          gazeTrailElapsed_.start();
        }
        mappedGazeTrail_.advanceMissingGaze(gazeTrailElapsed_.elapsed());
        if (mappedGazeTrail_.empty()) {
          clearMappedGazeTrail();
        }
      }
      return;
    }

    const std::uint32_t leftSequence = nearEyeResult_.frame.sequence;
    const std::uint32_t rightSequence = rightNearEyeResult_.frame.sequence;
    if (mappedGazeTrailObservationValid_ &&
        mappedGazeTrailObservationSource_ == mappedGazeSource_ &&
        mappedGazeTrailObservationLeftSequence_ == leftSequence &&
        mappedGazeTrailObservationRightSequence_ == rightSequence &&
        mappedGazeTrailObservationPoint_ == *gazePoint) {
      return;
    }
    if (!updateMappedGazeTrail(*gazePoint)) {
      return;
    }
    mappedGazeTrailObservationValid_ = true;
    mappedGazeTrailObservationSource_ = mappedGazeSource_;
    mappedGazeTrailObservationLeftSequence_ = leftSequence;
    mappedGazeTrailObservationRightSequence_ = rightSequence;
    mappedGazeTrailObservationPoint_ = *gazePoint;
  }

  void refreshMappedGazeAndTrail() {
    refreshMappedGaze();
    refreshMappedGazeTrail();
  }

  void drawMappedGazeOverlay(QPainter &painter, const QRectF &imageRect,
                             const QRectF &visibleViewport) {
    if (!showGaze_ || scenePreviewImage_.isNull() || imageRect.isEmpty()) {
      return;
    }
    const QSize sourceSize = scenePreviewImage_.size();
    if (sourceSize.width() <= 0 || sourceSize.height() <= 0) {
      return;
    }
    if (mappedGazeTrail_.empty()) {
      return;
    }
    const bool isSyntheticTest = mappedGazeSource_ == QStringLiteral("test");
    const std::int64_t nowMs =
        (!isSyntheticTest && gazeTrailElapsed_.isValid())
            ? gazeTrailElapsed_.elapsed()
            : mappedGazeTrail_.latestTimestampMs();
    const qreal fadeOpacity =
        isSyntheticTest ? 1.0 : mappedGazeTrail_.displayOpacityAt(nowMs);
    if (fadeOpacity <= 0.0) {
      return;
    }
    etcap::drawMappedOrganicGazeHeatmap(
        painter, imageRect, visibleViewport, sourceSize,
        mappedGazeTrail_.sourcePoints(), mappedGazeTrail_.generation(),
        &mappedGazeHeatmapCache_, mappedGazeTrail_.currentRawPoint(),
        fadeOpacity, gazeColor_,
        isSyntheticTest ? mappedGazeTrail_.sampleFreshness()
                        : mappedGazeTrail_.sampleFreshness(nowMs));
  }

  void drawCameraCard(QPainter &painter) {
    if (!showEyePreview_) {
      return;
    }
    const qreal previewScale = eyePreviewScalePercent_ / 100.0;
    const QRectF card(0, 0, 216 * previewScale, 162 * previewScale);
    const QRectF target = card;
    if (!eyePreviewImage_.isNull()) {
      painter.fillRect(card, QColor(15, 15, 15, 208));
      painter.setPen(QPen(color("#6e6e70"), 1));
      painter.drawLine(QPointF(card.right(), card.top()),
                       QPointF(card.right(), card.bottom()));
      painter.drawLine(QPointF(card.left(), card.bottom()),
                       QPointF(card.right(), card.bottom()));
      painter.setPen(QPen(color("#ee2631"), 1));
      painter.drawLine(card.topLeft(),
                       QPointF(card.left() + 34 * previewScale, card.top()));

      const QSize imageSize = eyePreviewImage_.size();
      const qreal scale =
          std::min(target.width() / imageSize.width(),
                   target.height() / imageSize.height());
      const QSizeF scaled(imageSize.width() * scale, imageSize.height() * scale);
      const QRectF imageRect(
          target.center() - QPointF(scaled.width() * 0.5, scaled.height() * 0.5),
          scaled);
      painter.drawImage(imageRect, eyePreviewImage_);
      drawNearEyeOverlay(painter, imageRect, eyePreviewImage_, nearEyeResult_,
                         demoMode_ || nearEyeProcessorRunning_);
    } else {
      painter.fillRect(card, color("#000000"));
    }
    if (binocularMode_) {
      const QRectF rightCard(card.right() + 1.0, card.top(), card.width(),
                             card.height());
      if (!rightEyePreviewImage_.isNull()) {
        painter.fillRect(rightCard, QColor(15, 15, 15, 208));
        painter.setPen(QPen(color("#6e6e70"), 1));
        painter.drawLine(rightCard.topRight(), rightCard.bottomRight());
        painter.drawLine(rightCard.bottomLeft(), rightCard.bottomRight());
        painter.setPen(QPen(color("#2ae6f7"), 1));
        painter.drawLine(
            rightCard.topLeft(),
            QPointF(rightCard.left() + 34 * previewScale, rightCard.top()));

        const QSize imageSize = rightEyePreviewImage_.size();
        const qreal scale =
            std::min(rightCard.width() / imageSize.width(),
                     rightCard.height() / imageSize.height());
        const QSizeF scaled(imageSize.width() * scale, imageSize.height() * scale);
        const QRectF imageRect(
            rightCard.center() -
                QPointF(scaled.width() * 0.5, scaled.height() * 0.5),
            scaled);
        painter.drawImage(imageRect, rightEyePreviewImage_);
        drawNearEyeOverlay(painter, imageRect, rightEyePreviewImage_,
                           rightNearEyeResult_,
                           demoMode_ || rightNearEyeProcessorRunning_);
      } else {
        painter.fillRect(rightCard, color("#000000"));
      }
      setPainterFont(painter, 9, QFont::DemiBold, 1.0);
      painter.setPen(QColor(245, 245, 246, 170));
      if (!eyePreviewImage_.isNull()) {
        painter.drawText(
            QRectF(card.left() + 8, card.top() + 6, 40, 18),
            Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("LEFT"));
      }
      if (!rightEyePreviewImage_.isNull()) {
        painter.drawText(
            QRectF(rightCard.left() + 8, rightCard.top() + 6, 48, 18),
            Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("RIGHT"));
      }
    } else if (activeHardwareKit_ == etcap::HardwareKit::ProV1 && !eyePreviewImage_.isNull()) {
      setPainterFont(painter, 9, QFont::DemiBold, 1.0);
      painter.setPen(QColor(245, 245, 246, 170));
      painter.drawText(
          QRectF(card.left() + 8, card.top() + 6, 48, 18),
          Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("RIGHT"));
    }
  }

  void drawNearEyeOverlay(QPainter &painter, const QRectF &imageRect, const QImage &previewImage,
                          const etcap::NearEyePreviewResult &result,
                          bool processorRunning) const {
    if (!processorRunning ||
        !etcap::nearEyeResultRenderable(result.frame.hasFrame, !result.orientedFrame.isNull()) ||
        previewImage.isNull() ||
        !etcap::nearEyeOverlayVisible(showEyePreview_, showEyeOverlay_)) {
      return;
    }
    const QRectF sourceRect(0.0, 0.0, previewImage.width(), previewImage.height());
    if (!etcap::nearEyeOverlayGeometryValid(sourceRect, imageRect)) {
      return;
    }

    // 2D pupil ellipse contour only (no 3D eyeball sphere circle overlay).
    if (result.pupilDetected) {
      const QColor pupilColor = nearEyeOverlayColor(etcap::kNearEyePupilOverlayColorHex);
      etcap::drawNearEyeSourceEllipse(
          painter, sourceRect, imageRect, result.pupil.valid, result.pupil.cx,
          result.pupil.cy, result.pupil.majorRadius, result.pupil.minorRadius,
          result.pupil.thetaRadians,
          etcap::nearEyePupilOverlayPen(pupilColor, sourceRect, imageRect));
    }
  }

  [[nodiscard]] QColor nearEyeOverlayColor(const char *value) const {
    QColor result = color(value);
    result.setAlphaF(result.alphaF() * static_cast<qreal>(overlayOpacity_) / 100.0);
    return result;
  }

  [[nodiscard]] QString nearEyeDetectionStatus() const {
    etcap::NearEyeDetectionStatusInput input;
    input.processorRunning = nearEyeProcessorRunning_;
    input.hasProcessedFrame = nearEyeResult_.frame.hasFrame;
    input.pupilDetected = nearEyeResult_.pupilDetected;
    input.eyeModelValid = nearEyeResult_.eyeModelValid;
    return etcap::nearEyeDetectionStatusText(input);
  }

  void drawNotificationBar(QPainter &painter) {
    const bool interactive = recordingWearerConfirmationPending_;
    const QString message = currentNotificationText();
    if (message.isEmpty()) {
      return;
    }

    const QRectF rect = notificationBarRect(interactive);
    painter.save();
    painter.setBrush(QColor(154, 46, 55, 146));
    painter.setPen(QPen(QColor(225, 94, 103, 128), 1));
    painter.drawRect(rect);

    setPainterFont(painter, interactive ? 13 : 14, QFont::DemiBold, 0.35);
    painter.setPen(color("#ffffff"));
    const QRectF textRect = interactive
                                ? QRectF(rect.left() + 12, rect.top(),
                                         278, rect.height())
                                : rect.adjusted(12, 0, -12, 0);
    const QString fittedMessage = QFontMetrics(painter.font()).elidedText(
        message, Qt::ElideRight, static_cast<int>(textRect.width()));
    painter.drawText(textRect, Qt::AlignHCenter | Qt::AlignVCenter,
                     fittedMessage);

    if (bannerFeedbackButtonVisible()) {
      const bool restoreMode = legacyDriverRestoreNeeded();
      const QRectF btnRect = activeBannerButtonRect();
      if (restoreMode) {
        painter.setBrush(bannerFeedbackHovered_ ? QColor(255, 65, 75, 240)
                                                : QColor(238, 38, 49, 228));
        painter.setPen(QPen(QColor(255, 160, 165, 220), 1));
      } else {
        painter.setBrush(bannerFeedbackHovered_ ? QColor(238, 38, 49, 215)
                                                : QColor(28, 28, 32, 224));
        painter.setPen(QPen(bannerFeedbackHovered_ ? QColor(255, 130, 136, 220)
                                                   : QColor(225, 94, 103, 150),
                            1));
      }
      painter.drawRoundedRect(btnRect, 3, 3);
      setPainterFont(painter, 11, QFont::DemiBold, 0.2);
      painter.setPen(color("#ffffff"));
      painter.drawText(btnRect, Qt::AlignHCenter | Qt::AlignVCenter,
                       restoreMode ? QStringLiteral("一键恢复驱动")
                                   : QStringLiteral("反馈问题"));
    }

    painter.restore();
  }

  [[nodiscard]] bool sceneStatusTextVisible() const {
    return !recording_ && panel_ == Panel::None &&
           renderedPanel_ == Panel::None && pendingPanel_ == Panel::None &&
           (!stage_.isEmpty() || !actionFeedback_.isEmpty());
  }

  void drawStatus(QPainter &painter) {
    drawNotificationBar(painter);
    if (!sceneStatusTextVisible()) {
      return;
    }
    const bool hasBanner = !currentNotificationText().isEmpty();
    if (!stage_.isEmpty()) {
      setPainterFont(painter, 15, QFont::Normal, 1.0);
      painter.setPen(color("#858588"));
      painter.drawText(QRectF(358, 566, 694, 24),
                       Qt::AlignHCenter | Qt::AlignVCenter, stage_);
    }
    if (!actionFeedback_.isEmpty()) {
      setPainterFont(painter, 11, QFont::Normal, 0.4);
      painter.setPen(hasBanner ? color("#b8b8be") : color("#8c8c92"));
      const QRectF feedbackRect =
          hasBanner ? QRectF(358, 638, 436, 22) : QRectF(358, 600, 694, 20);
      const QString fitted = QFontMetrics(painter.font()).elidedText(
          actionFeedback_, Qt::ElideRight, static_cast<int>(feedbackRect.width()));
      painter.drawText(feedbackRect, Qt::AlignHCenter | Qt::AlignVCenter, fitted);
    }
  }

  void drawApplicationLicenseWarning(QPainter &painter) {
    if (applicationLicenseWarningText_.isEmpty()) {
      return;
    }
    const QRectF rect(384, 16, 624, 36);
    painter.save();
    painter.setBrush(QColor(40, 31, 17, 224));
    painter.setPen(QPen(QColor(217, 153, 62, 170), 1));
    painter.drawRect(rect);
    setPainterFont(painter, 12, QFont::DemiBold, 0.25);
    painter.setPen(color("#ffd28a"));
    painter.drawText(rect.adjusted(14, 0, -14, 0),
                     Qt::AlignHCenter | Qt::AlignVCenter,
                     applicationLicenseWarningText_);
    painter.restore();
  }
  QString eyeStreamState(const QString &label,
                         const Snapshot &snapshot) const {
    const bool hasLiveRate = snapshot.hasFrame &&
                             std::isfinite(snapshot.fps) && snapshot.fps > 0.0;
    const double frequency = hasLiveRate ? snapshot.fps : 0.0;
    if (!snapshot.hasFrame) {
      const auto err = etcap::summarizeCameraError(snapshot.error);
      if (err.hasError()) {
        return QStringLiteral("%1: %2").arg(label, err.shortText);
      }
    }
    return QStringLiteral("%1: %2, Frequency: %3 fps")
        .arg(label,
             snapshot.hasFrame ? QStringLiteral("streaming")
                               : QStringLiteral("initialising"))
        .arg(frequency, 0, 'f', 1);
  }

  QString worldCameraState() const {
    const bool hasLiveRate = sceneSnapshot_.hasFrame &&
                             std::isfinite(sceneSnapshot_.fps) &&
                             sceneSnapshot_.fps > 0.0;
    const double frequency = hasLiveRate ? sceneSnapshot_.fps : 0.0;
    if (!sceneSnapshot_.hasFrame) {
      const auto err = etcap::summarizeCameraError(sceneSnapshot_.error);
      if (err.hasError()) {
        return QStringLiteral("World Camera: %1").arg(err.shortText);
      }
    }
    return QStringLiteral("World Camera: %1, Frequency: %2 fps")
        .arg(sceneSnapshot_.hasFrame ? QStringLiteral("streaming")
                                     : QStringLiteral("initialising"))
        .arg(frequency, 0, 'f', 1);
  }

  [[nodiscard]] QStringList diagnosticsLines() const {
    const bool demoFramesReady =
        demoMode_ && sceneSnapshot_.hasFrame && eyeSnapshot_.hasFrame &&
        (!binocularMode_ || rightEyeSnapshot_.hasFrame);
    const bool proV1SingleRight = activeHardwareKit_ == etcap::HardwareKit::ProV1;
    return {
        proV1SingleRight ? QStringLiteral("Left Eye: disabled (Pro V1)")
                         : eyeStreamState(QStringLiteral("Left Eye"), eyeSnapshot_),
        proV1SingleRight ? eyeStreamState(QStringLiteral("Right Eye"), eyeSnapshot_)
                         : eyeStreamState(QStringLiteral("Right Eye"), rightEyeSnapshot_),
        worldCameraState(),
        QStringLiteral("Eye Position: %1")
            .arg(demoFramesReady || hasCalibrationRoiStability()
                     ? QStringLiteral("ready")
                     : QStringLiteral("checking")),
        QStringLiteral("Model Loading: %1")
            .arg(demoFramesReady ||
                         (nearEyeProcessorRunning_ &&
                          (!binocularMode_ || rightNearEyeProcessorRunning_))
                     ? QStringLiteral("ready")
                     : QStringLiteral("initialising")),
        QStringLiteral("View Calibration: %1")
            .arg(demoFramesReady || hasActiveMappingForRecording()
                     ? QStringLiteral("ready")
                     : calibrationRunning() ? QStringLiteral("calibrating")
                                            : QStringLiteral("initialising"))};
  }

  void drawDiagnostics(QPainter &painter) {
    setPainterFont(painter, 10, QFont::Normal, 0.2);
    painter.setPen(color("#dedee0"));
    painter.drawText(diagnosticsRect(),
                     Qt::AlignLeft | Qt::AlignTop,
                     diagnosticsLines().join(QLatin1Char('\n')));
  }

  void drawControls(QPainter &painter) {
    painter.save();
    painter.translate(rightRailExtraDesignX(), 0.0);
    painter.fillRect(QRectF(1088, -1000, 64, 2700), color("#101010"));
    drawRecordingDuration(painter);
    for (const Action action : kAcquisitionActions) {
      painter.save();
      const bool hover = hoverValid_ && action == hoveredAction_;
      const bool record = action == Action::Record;
      drawToolbarButton(painter, action, recording_, hover);
      if (hover && panel_ == Panel::None) {
        setPainterFont(painter, 13, QFont::Normal, 0.2);
        const QString label = record && recording_ ? QStringLiteral("停止录制") : actionName(action);
        const QFontMetrics metrics(painter.font());
        const qreal width = std::clamp<qreal>(metrics.horizontalAdvance(label) + 26, 76, 170);
        const QRectF tooltip = actionTooltipRect(action, recording_, width);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(0, 0, 0, 92));
        painter.drawRect(tooltip.translated(2, 3));
        painter.setBrush(QColor(16, 16, 18, 220));
        painter.drawRect(tooltip);
        painter.setPen(QPen(QColor(255, 255, 255, 38), 1));
        painter.drawRect(tooltip);
        painter.setPen(color("#f3f3f4"));
        painter.drawText(tooltip, Qt::AlignHCenter | Qt::AlignVCenter, label);
      }
      painter.restore();
    }
    painter.restore();
  }

  void drawRecordingDuration(QPainter &painter) const {
    if (!recording_ || !recordingElapsed_.isValid()) {
      return;
    }
    const QRectF rect = recordingDurationRect();
    painter.save();
    setPainterFont(painter, recordingDurationFontPixelSize(),
                   QFont::DemiBold, 0.2,
                   recordingDurationFontFamily());
    painter.setPen(QColor(recordingDurationTextColorName()));
    painter.drawText(rect, Qt::AlignRight | Qt::AlignVCenter,
                     recordingElapsedText());
    painter.restore();
  }
  [[nodiscard]] QString recordingElapsedText() const {
    const qint64 elapsedSeconds = std::max<qint64>(0, recordingElapsed_.elapsed() / 1000);
    return QStringLiteral("%1:%2:%3")
        .arg(elapsedSeconds / 3600, 2, 10, QChar('0'))
        .arg((elapsedSeconds / 60) % 60, 2, 10, QChar('0'))
        .arg(elapsedSeconds % 60, 2, 10, QChar('0'));
  }

  void drawPanel(QPainter &painter) {
    if (renderedPanel_ == Panel::None || panelOpacity_ <= 0.0) {
      return;
    }
    painter.save();
    painter.translate(rightRailExtraDesignX(), 0.0);
    painter.setOpacity(panelOpacity_);
    const Panel panel = renderedPanel_;
    const int top = panelTop(panel);
    const QRectF rect(803, top, 272, panelHeight(panel));
    painter.fillRect(rect, QColor(17, 17, 19, 250));
    painter.setPen(QPen(QColor(255, 255, 255, 34), 1));
    painter.drawRect(rect);
    painter.setPen(QPen(color("#ee2631"), 1));
    painter.drawLine(QPointF(803, top),
                     QPointF(803, top + rect.height()));
    painter.setPen(QPen(QColor(255, 255, 255, 28), 1));
    painter.drawLine(QPointF(803, top + 46),
                     QPointF(1075, top + 46));
    setPainterFont(painter, 15, QFont::Normal, 1.2);
    painter.setPen(color("#f0f0f1"));
    painter.drawText(QRectF(819, top + 10, 240, 25),
                     Qt::AlignLeft | Qt::AlignVCenter,
                     panelTitle(panel));
    if (panel == Panel::Settings) {
      drawSettingsPanel(painter, top);
      painter.restore();
      return;
    }
    if (panel == Panel::Device) {
      drawDevicePanel(painter, top);
      painter.restore();
      return;
    }
    setPainterFont(painter, 11, QFont::Medium, 0.2);
    painter.setPen(color("#f2f2f3"));
    painter.drawText(QRectF(819, top + 46, 240, 22),
                     Qt::AlignLeft | Qt::AlignVCenter,
                     softwareInformationText());
    setPainterFont(painter, 9.0, QFont::Normal, 0.1);
    painter.setPen(color("#9e9ea6"));
    const QString buildText = QFontMetrics(painter.font()).elidedText(
        softwareBuildSummaryText(), Qt::ElideRight, 240);
    painter.drawText(QRectF(819, top + 70, 240, 18), Qt::AlignLeft | Qt::AlignVCenter, buildText);
    const QString deviceSummary = QFontMetrics(painter.font()).elidedText(
        connectedDeviceSummaryText(), Qt::ElideRight, 240);
    painter.setPen(color("#d0d0d6"));
    painter.drawText(QRectF(819, top + 92, 240, 18), Qt::AlignLeft | Qt::AlignVCenter, deviceSummary);
    setPainterFont(painter, 9.5, QFont::Normal, 0.1);
    painter.setPen(color("#b8b8be"));
    const QString activationText =
        applicationLicenseStatus_.notBeforeUtc.isValid()
            ? QStringLiteral("激活时间：%1")
                  .arg(applicationLicenseStatus_.notBeforeUtc.toLocalTime().toString(
                      QStringLiteral("yyyy-MM-dd HH:mm")))
            : QStringLiteral("激活时间：未激活");
    const QString expiryText =
        applicationLicenseStatus_.expiresAtUtc.isValid()
            ? QStringLiteral("过期时间：%1")
                  .arg(applicationLicenseStatus_.expiresAtUtc.toLocalTime().toString(
                      QStringLiteral("yyyy-MM-dd HH:mm")))
            : QStringLiteral("过期时间：—");
    const QString licenseKind =
        applicationLicenseStatus_.licenseId.startsWith(QStringLiteral("TRIAL-"))
            ? QStringLiteral("7天试用")
            : QStringLiteral("正式授权");
    const QString remainText =
        applicationLicenseStatus_.expiresAtUtc.isValid() && !applicationLicenseStatus_.locked()
            ? QStringLiteral("授权状态：%1（剩余 %2 天）")
                  .arg(licenseKind)
                  .arg(applicationLicenseStatus_.daysRemaining)
            : QStringLiteral("授权状态：%1")
                  .arg(applicationLicenseStatus_.locked() ? QStringLiteral("已过期")
                                                          : QStringLiteral("有效"));
    painter.drawText(QRectF(819, top + 120, 240, 20), Qt::AlignLeft | Qt::AlignVCenter, activationText);
    painter.drawText(QRectF(819, top + 144, 240, 20), Qt::AlignLeft | Qt::AlignVCenter, expiryText);
    painter.setPen(color("#22c997"));
    painter.drawText(QRectF(819, top + 168, 240, 20), Qt::AlignLeft | Qt::AlignVCenter, remainText);

    painter.setPen(QPen(QColor(255, 255, 255, 25), 1));
    painter.drawLine(QPointF(819, top + 196), QPointF(1059, top + 196));
    const QRectF feedbackRect = infoFeedbackButtonRect(top);
    painter.setBrush(infoFeedbackHovered_ ? QColor(238, 38, 49, 48) : QColor(34, 34, 38, 235));
    painter.setPen(QPen(infoFeedbackHovered_ ? color("#ee2631") : QColor(255, 255, 255, 48), 1));
    painter.drawRoundedRect(feedbackRect, 2, 2);
    setPainterFont(painter, 11, QFont::Medium, 0.3);
    painter.setPen(infoFeedbackHovered_ ? color("#ffffff") : color("#e6e6e8"));
    painter.drawText(feedbackRect, Qt::AlignHCenter | Qt::AlignVCenter,
                     QStringLiteral("反馈问题（导出诊断包）"));
    painter.restore();
  }

  void drawDeviceSelectionRow(QPainter &painter, int top, const QString &label, CameraRole role,
                              bool selectable = true) {
    setPainterFont(painter, 11, QFont::Normal, 0.2);
    painter.setPen(color("#dedee0"));
    painter.drawText(QRectF(819, top, 105, 39), Qt::AlignLeft | Qt::AlignVCenter, label);
    setPainterFont(painter, 9, QFont::Normal, 0.1);
    painter.setPen(color("#929297"));
    QFontMetrics metrics(painter.font());
    const QString assignment = role == CameraRole::Scene ? cameraSelectionLabel(role)
                                                         : eyeCameraAssignmentLabel(role);
    const QString deviceValue = metrics.elidedText(assignment, Qt::ElideMiddle, 115);
    painter.drawText(QRectF(924, top + 5, 125, 14), Qt::AlignRight | Qt::AlignVCenter, deviceValue);
    setPainterFont(painter, 8, QFont::Normal, 0.0);
    const QString rowError = cameraRowErrorText(role);
    const bool showError = !rowError.isEmpty();
    painter.setPen(showError ? color("#ff6b72") : color("#6f6f75"));
    QFontMetrics profileMetrics(painter.font());
    const QString subText = showError ? rowError : cameraProfileSelectionLabel(role);
    const QString profileValue =
        profileMetrics.elidedText(subText, showError ? Qt::ElideRight : Qt::ElideMiddle, 125);
    painter.drawText(QRectF(924, top + 20, 125, 13), Qt::AlignRight | Qt::AlignVCenter, profileValue);
    if (selectable) {
      painter.setPen(color("#68686d"));
      painter.drawText(QRectF(1052, top, 13, 39), Qt::AlignHCenter | Qt::AlignVCenter,
                       QStringLiteral("›"));
    }
  }


  void drawDevicePanel(QPainter &painter, int top) {
    painter.save();
    painter.setPen(QPen(QColor(255, 255, 255, 28),
                        kDevicePanelSeparatorWidth));
    for (const int offset : kDevicePanelSeparatorOffsets) {
      painter.drawLine(QPointF(819, top + offset),
                       QPointF(1059, top + offset));
    }
    painter.restore();
    // Order from top to bottom: 双目模式 -> 切换硬件套件/帧率档位 -> 前视相机 -> 近眼相机（左） -> 近眼相机（右）
    const bool isProV1 = activeHardwareKit_ == etcap::HardwareKit::ProV1;
    const bool waitingForAutoDetectKit =
        !demoMode_ && !capturePipelineStarted_ && !hardwareKitPinnedByUser_;
    const bool binocularToggleEnabled = !isProV1 || waitingForAutoDetectKit;
    const bool binocularToggleChecked =
        waitingForAutoDetectKit ? preferredBinocularMode_ : (isProV1 ? false : binocularMode_);
    drawSettingsToggle(painter, top + 52, QStringLiteral("双目模式"),
                       binocularToggleChecked, binocularToggleEnabled);
    {
      setPainterFont(painter, 11.5, QFont::Normal, 0.2);
      painter.setPen(color("#ededef"));
      painter.drawText(QRectF(819, top + 91, 226, 39),
                       Qt::AlignLeft | Qt::AlignVCenter,
                       QStringLiteral("切换硬件套件 / 帧率档位"));
      painter.setPen(color("#8c8c92"));
      painter.drawText(QRectF(1050, top + 91, 15, 39),
                       Qt::AlignHCenter | Qt::AlignVCenter,
                       QStringLiteral("›"));
    }
    drawDeviceSelectionRow(painter, top + 130, QStringLiteral("前视相机"),
                           CameraRole::Scene);
    if (isProV1) {
      setPainterFont(painter, 11, QFont::Normal, 0.2);
      painter.setPen(color("#5b5b5f"));
      painter.drawText(QRectF(819, top + 169, 115, 39),
                       Qt::AlignLeft | Qt::AlignVCenter,
                       QStringLiteral("近眼相机（左）"));
      setPainterFont(painter, 9, QFont::Normal, 0.1);
      painter.setPen(color("#66666b"));
      painter.drawText(QRectF(934, top + 169, 115, 39),
                       Qt::AlignRight | Qt::AlignVCenter,
                       QStringLiteral("Pro 未配备"));
      drawDeviceSelectionRow(painter, top + 208,
                             QStringLiteral("近眼相机（右）"),
                             CameraRole::LeftEye, false);
    } else {
      drawDeviceSelectionRow(painter, top + 169,
                             QStringLiteral("近眼相机（左）"),
                             CameraRole::LeftEye, false);
      if (binocularMode_) {
        drawDeviceSelectionRow(painter, top + 208,
                               QStringLiteral("近眼相机（右）"),
                               CameraRole::RightEye, false);
      } else {
        setPainterFont(painter, 10, QFont::Normal, 0.2);
        painter.setPen(color("#66666b"));
        painter.drawText(QRectF(819, top + 208, 240, 39),
                         Qt::AlignLeft | Qt::AlignVCenter,
                         QStringLiteral("开启双目模式后启用右近眼通道"));
      }
    }
  }

  void drawSettingsPanel(QPainter &painter, int top) {
    for (int index = 0; index < 4; ++index) {
      const bool available = index != 2 || showEyePreview_;
      drawSettingsToggle(painter, top + 53 + index * 39, settingLabel(index), displaySetting(index), available);
    }
    painter.setPen(QPen(QColor(255, 255, 255, 25), 1));
    painter.drawLine(QPointF(819, top + 209), QPointF(1059, top + 209));
    drawGazeColorRow(painter, top);
    painter.setPen(QPen(QColor(255, 255, 255, 25), 1));
    painter.drawLine(QPointF(819, top + 253), QPointF(1059, top + 253));
    drawSettingsSlider(painter, top + 262, eyeImageSizeSettingLabel(),
                       QStringLiteral("%1%").arg(eyePreviewScalePercent_),
                       (eyePreviewScalePercent_ - kEyePreviewScaleMinPercent) /
                           static_cast<qreal>(kEyePreviewScaleMaxPercent - kEyePreviewScaleMinPercent));
    painter.setPen(QPen(QColor(255, 255, 255, 25), 1));
    painter.drawLine(QPointF(819, top + 308), QPointF(1059, top + 308));
    drawSettingsSlider(painter, top + 317,
                       nearEyeDetectionOpacitySettingLabel(),
                       QStringLiteral("%1%").arg(overlayOpacity_), (overlayOpacity_ - 10) / 90.0);
    drawSettingsLabel(painter, saveLocationLabelRect(top),
                      saveLocationSettingLabel());
    setPainterFont(painter, 10, QFont::Normal, 0.2);
    painter.setPen(QColor(
        saveLocationAddressColorName(saveLocationHovered_)));
    QFontMetrics metrics(painter.font());
    painter.drawText(saveLocationAddressRect(top),
                     Qt::AlignLeft | Qt::AlignVCenter,
                     metrics.elidedText(outputRoot_, Qt::ElideMiddle, 235));
  }

  void drawGazeColorRow(QPainter &painter, int top) {
    drawSettingsLabel(painter, QRectF(819, top + 210, 96, 40),
                      gazeColorSettingLabel());
    bool matchesPreset = false;
    for (int i = 0; i < static_cast<int>(kGazeColorPresets.size()); ++i) {
      if (gazeColor_.rgb() == kGazeColorPresets[static_cast<std::size_t>(i)]) {
        matchesPreset = true;
        break;
      }
    }
    painter.save();
    for (int i = 0; i < kGazeColorSwatchCount; ++i) {
      const QRectF hit = gazeColorSwatchRect(top, i);
      const QPointF center = hit.center();
      const bool isCustom = (i == kGazeColorCustomSwatchIndex);
      const QColor swatchColor =
          isCustom ? (matchesPreset ? QColor(42, 42, 46) : gazeColor_)
                   : QColor::fromRgb(kGazeColorPresets[static_cast<std::size_t>(i)]);
      const bool selected =
          isCustom ? !matchesPreset
                   : (gazeColor_.rgb() == kGazeColorPresets[static_cast<std::size_t>(i)]);

      if (selected) {
        painter.setPen(QPen(QColor(255, 255, 255, 235), 1.5));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(center, 9.0, 9.0);
      }

      if (isCustom && matchesPreset) {
        QConicalGradient ringGrad(center, 0.0);
        ringGrad.setColorAt(0.00, QColor("#ee2631"));
        ringGrad.setColorAt(0.25, QColor("#d4e137"));
        ringGrad.setColorAt(0.50, QColor("#39d46a"));
        ringGrad.setColorAt(0.75, QColor("#2ae6f7"));
        ringGrad.setColorAt(1.00, QColor("#ee2631"));
        painter.setPen(QPen(QBrush(ringGrad), 1.8));
        painter.setBrush(QColor(28, 28, 31));
        painter.drawEllipse(center, 6.5, 6.5);
        painter.setPen(QPen(QColor(235, 235, 240), 1.2));
        painter.drawLine(center - QPointF(2.8, 0.0), center + QPointF(2.8, 0.0));
        painter.drawLine(center - QPointF(0.0, 2.8), center + QPointF(0.0, 2.8));
      } else {
        painter.setPen(QPen(QColor(255, 255, 255, 90), 1.0));
        painter.setBrush(swatchColor);
        painter.drawEllipse(center, 6.5, 6.5);
      }
    }
    painter.restore();
  }

  [[nodiscard]] int gazeColorSwatchAt(const QPointF &point, int panelTop) const {
    for (int i = 0; i < kGazeColorSwatchCount; ++i) {
      if (gazeColorSwatchRect(panelTop, i).adjusted(-2, -2, 2, 2).contains(point)) {
        return i;
      }
    }
    return -1;
  }

  void drawSettingsSlider(QPainter &painter, int top, const QString &label, const QString &value, qreal ratio) {
    drawSettingsLabel(painter, QRectF(819, top, 170, 15), label);
    setPainterFont(painter, 10, QFont::Normal, 0.3, QStringLiteral("Courier New"));
    painter.setPen(color("#85858a"));
    painter.drawText(QRectF(990, top, 69, 15), Qt::AlignRight | Qt::AlignVCenter, value);
    const QRectF sliderTrack(819, top + 24, 240, 3);
    painter.fillRect(sliderTrack, color("#49494d"));
    painter.fillRect(QRectF(sliderTrack.x(), sliderTrack.y(), sliderTrack.width() * ratio, sliderTrack.height()),
                     color("#ee2631"));
    const QPointF sliderHandle(sliderTrack.x() + sliderTrack.width() * ratio, sliderTrack.center().y());
    painter.setPen(QPen(color("#f04a51"), 1));
    painter.setBrush(color("#f04a51"));
    painter.drawEllipse(sliderHandle, 5, 5);
  }

  void drawSettingsToggle(QPainter &painter, int top, const QString &label, bool enabled, bool available = true) {
    setPainterFont(painter, 12, QFont::Normal, 0.2);
    painter.setPen(available ? color("#dedee0") : color("#5b5b5f"));
    painter.drawText(QRectF(819, top, 186, 39), Qt::AlignLeft | Qt::AlignVCenter, label);
    const QRectF toggleRect(1031, top + 12, 28, 14);
    painter.setPen(QPen(available && enabled ? color("#ee2631") : color("#555559"), 1));
    painter.setBrush(available && enabled ? QColor(238, 38, 49, 59) : color("#101011"));
    painter.drawRoundedRect(toggleRect, 8, 8);
    painter.setPen(Qt::NoPen);
    painter.setBrush(available && enabled ? color("#f04a51") : (available ? color("#767679") : color("#4b4b4e")));
    painter.drawEllipse(QPointF(enabled ? toggleRect.right() - 5 : toggleRect.left() + 5, toggleRect.center().y()), 4, 4);
  }

  [[nodiscard]] QString settingLabel(int settingIndex) const {
    switch (settingIndex) {
    case 0: return QStringLiteral("显示注视点");
    case 1: return QStringLiteral("显示近眼画面");
    case 2: return QStringLiteral("显示眼部检测结果");
    case 3: return QStringLiteral("免校准直录（原始模式）");
    default: return {};
    }
  }

  [[nodiscard]] bool displaySetting(int settingIndex) const {
    switch (settingIndex) {
    case 0: return showGaze_;
    case 1: return showEyePreview_;
    case 2: return showEyeOverlay_;
    case 3: return rawRecordingAllowed_;
    default: return false;
    }
  }

  void setDisplaySetting(int settingIndex, bool enabled) {
    switch (settingIndex) {
    case 0:
      showGaze_ = enabled;
      if (!showGaze_) {
        clearMappedGazeTrail();
        gazeTrailElapsed_.invalidate();
      }
      break;
    case 1:
      showEyePreview_ = enabled;
      if (!showEyePreview_) {
        showEyeOverlay_ = false;
      }
      break;
    case 2: showEyeOverlay_ = enabled; break;
    case 3: rawRecordingAllowed_ = enabled; break;
    default: return;
    }
    if (!settingsPersistenceDisabledForTest_) {
      auto settings = applicationSettings();
      settings->setValue(QString::fromLatin1(kShowGazeSetting), showGaze_);
      settings->setValue(QString::fromLatin1(kShowEyePreviewSetting), showEyePreview_);
      settings->setValue(QString::fromLatin1(kShowEyeOverlaySetting), showEyeOverlay_);
      settings->setValue(QString::fromLatin1(kRawRecordingAllowedSetting), rawRecordingAllowed_);
    }
    settingsFeedback_ = QStringLiteral("%1：%2").arg(settingLabel(settingIndex), enabled ? QStringLiteral("开启") : QStringLiteral("关闭"));
  }

  void setOverlayOpacity(int opacity) {
    overlayOpacity_ = std::clamp(opacity, 10, 100);
    if (!settingsPersistenceDisabledForTest_) {
      applicationSettings()->setValue(QString::fromLatin1(kOverlayOpacitySetting), overlayOpacity_);
    }
    settingsFeedback_ =
        QStringLiteral("%1：%2%")
            .arg(nearEyeDetectionOpacitySettingLabel())
            .arg(overlayOpacity_);
  }

  void setOverlayOpacityFromPoint(const QPointF &point) {
    const qreal normalized = clamp01((point.x() - 819.0) / 240.0);
    setOverlayOpacity(static_cast<int>(std::lround(10.0 + normalized * 90.0)));
  }

  void setEyePreviewScale(int percent) {
    eyePreviewScalePercent_ = std::clamp(percent, kEyePreviewScaleMinPercent, kEyePreviewScaleMaxPercent);
    if (!settingsPersistenceDisabledForTest_) {
      applicationSettings()->setValue(QString::fromLatin1(kEyePreviewScaleSetting), eyePreviewScalePercent_);
    }
    settingsFeedback_ =
        QStringLiteral("%1：%2%")
            .arg(eyeImageSizeSettingLabel())
            .arg(eyePreviewScalePercent_);
  }

  void setEyePreviewScaleFromPoint(const QPointF &point) {
    const qreal normalized = clamp01((point.x() - 819.0) / 240.0);
    setEyePreviewScale(static_cast<int>(std::lround(kEyePreviewScaleMinPercent +
                                                    normalized * (kEyePreviewScaleMaxPercent - kEyePreviewScaleMinPercent))));
  }

  [[nodiscard]] int settingsToggleAt(const QPointF &point, int panelTop) const {
    for (int index = 0; index < 4; ++index) {
      if ((index != 2 || showEyePreview_) && QRectF(805, panelTop + 53 + index * 39, 268, 39).contains(point)) {
        return index;
      }
    }
    return -1;
  }

  [[nodiscard]] QRectF overlaySliderHitRect(int panelTop) const {
    return QRectF(811, panelTop + 330, 256, 24);
  }

  [[nodiscard]] QRectF eyePreviewSizeSliderHitRect(int panelTop) const {
    return QRectF(811, panelTop + 275, 256, 24);
  }

  [[nodiscard]] QRectF saveLocationRect(int panelTop) const {
    return QRectF(819, panelTop + 360, 240, 45);
  }

  void refreshInteractiveCursor() {
    setCursor(hoverValid_ || saveLocationHovered_ || gazeColorHovered_ ||
                      infoFeedbackHovered_ || bannerFeedbackHovered_
                  ? Qt::PointingHandCursor
                  : Qt::ArrowCursor);
  }

  Action hitAction(const QPointF &point) const {
    for (const Action action : kAcquisitionActions) {
      if (QLineF(point, actionCenter(action)).length() <= 23.0) {
        return action;
      }
    }
    return Action::Info;
  }

  bool isActionHit(const QPointF &point, Action action) const {
    return QLineF(point, actionCenter(action)).length() <= 23.0;
  }

  bool handlePanelClick(const QPointF &point) {
    if (panel_ == Panel::None) {
      return false;
    }
    const int top = panelTop(panel_);
    const QRectF rect(803, top, 272, panelHeight(panel_));
    if (!rect.contains(point)) {
      return false;
    }
    if (panel_ == Panel::Settings) {
      const int settingIndex = settingsToggleAt(point, top);
      if (settingIndex >= 0) {
        setDisplaySetting(settingIndex, !displaySetting(settingIndex));
        refreshStatus();
        update();
        return true;
      }
      const int swatchIndex = gazeColorSwatchAt(point, top);
      if (swatchIndex >= 0) {
        if (swatchIndex < static_cast<int>(kGazeColorPresets.size())) {
          setGazeColor(QColor::fromRgb(
              kGazeColorPresets[static_cast<std::size_t>(swatchIndex)]));
        } else {
          QColorDialog colorDialog(gazeColor_, this);
          colorDialog.setWindowTitle(QStringLiteral("选择注视点颜色"));
          colorDialog.setOption(QColorDialog::DontUseNativeDialog, true);
          colorDialog.setStyleSheet(QStringLiteral(
              "QColorDialog, QWidget{background-color:#1c1c20;color:#ececf0;}"
              "QLineEdit, QSpinBox{background-color:#2a2a30;color:#f5f5f7;border:1px solid #44444d;padding:2px 6px;border-radius:3px;}"
              "QPushButton{background-color:#2d2d34;color:#f2f2f5;border:1px solid #4b4b54;padding:5px 14px;border-radius:3px;}"
              "QPushButton:hover{background-color:#3b3b44;}"
              "QPushButton:default{background-color:#c22f36;border:none;color:#ffffff;}"));
          if (colorDialog.exec() == QDialog::Accepted) {
            const QColor picked = colorDialog.selectedColor();
            if (picked.isValid()) {
              setGazeColor(picked);
            }
          }
        }
        refreshStatus();
        update();
        return true;
      }
      if (eyePreviewSizeSliderHitRect(top).contains(point)) {
        draggingEyePreviewSize_ = true;
        setEyePreviewScaleFromPoint(point);
        refreshStatus();
        update();
        return true;
      }
      if (overlaySliderHitRect(top).contains(point)) {
        draggingOverlayOpacity_ = true;
        setOverlayOpacityFromPoint(point);
        refreshStatus();
        update();
        return true;
      }
    }
    if (panel_ == Panel::Settings && saveLocationRect(top).contains(point)) {
      const QString selected = chooseApplicationDirectory(
          this, QStringLiteral("选择录制保存位置"), outputRoot_);
      if (!selected.isEmpty()) {
        outputRoot_ = QDir::toNativeSeparators(selected);
        if (!settingsPersistenceDisabledForTest_) {
          applicationSettings()->setValue(QString::fromLatin1(kOutputRootSetting), outputRoot_);
        }
        setStickyActionFeedback(QStringLiteral("保存位置：%1").arg(outputRoot_));
      }
      update();
      return true;
    }
    if (panel_ == Panel::Device) {
      // Order: top+52 双目模式, top+91 切换硬件套件/帧率档位, top+130 前视相机, top+169 近眼左, top+208 近眼右
      if (QRectF(805, top + 52, 268, 39).contains(point)) {
        const bool waitingForAutoDetectKit =
            !demoMode_ && !capturePipelineStarted_ && !hardwareKitPinnedByUser_;
        setBinocularMode(waitingForAutoDetectKit ? !preferredBinocularMode_
                                                 : !binocularMode_);
        return true;
      }
      if (QRectF(805, top + 91, 268, 39).contains(point)) {
        showHardwareKitSelectionMenu();
        return true;
      }
      if (QRectF(805, top + 130, 268, 39).contains(point)) {
        showCameraSelectionMenu(CameraRole::Scene);
        return true;
      }
    }
    if (panel_ == Panel::Info && infoFeedbackButtonRect(top).contains(point)) {
      exportDiagnosticFeedbackInteractive(false);
      return true;
    }
    return true;
  }

  void execute(Action action) {
    if (action == Action::Record) {
      if (recording_) {
        stopRecording();
      } else {
        requestStartRecording();
      }
      refreshStatus();
      update();
      return;
    }
    if (action == Action::Playback) {
      closePanel();
      if (playbackRequestedHandler_) {
        playbackRequestedHandler_();
      }
      refreshStatus();
      update();
      return;
    }
    if (action == Action::Calibration) {
      showCalibrationPreparation(true);
      refreshStatus();
      update();
      return;
    }
    const Panel next = panelForAction(action);
    if (panel_ == next && pendingPanel_ == Panel::None) {
      closePanel();
    } else {
      showPanel(next);
    }
    refreshStatus();
    update();
  }

  bool ensureCamerasReadyForOperation(const QString &dialogTitle) {
    if (demoMode_) {
      return true;
    }
    if (nativeRecoveryBusy()) {
      showTransientNotification(QStringLiteral("请等相机驱动恢复和重新检测完成后再操作。"));
      return false;
    }
    if (!camerasReadyForOperation()) {
      const QString missingCameraText = missingCameraBannerText();
      const QString readinessText = missingCameraText.isEmpty()
                                        ? QStringLiteral("近眼检测未就绪")
                                        : missingCameraText;
      QMessageBox dialog(QMessageBox::Warning, dialogTitle, readinessText,
                         QMessageBox::NoButton, this);
      dialog.addButton(QStringLiteral("确定"), QMessageBox::AcceptRole);
      dialog.exec();
      return false;
    }
    if (binocularMode_ && !eyeChannelAutoAssignmentFinished_) {
      QMessageBox dialog(
          QMessageBox::Information, dialogTitle,
          QStringLiteral("正在识别左右眼，请保持双眼清晰可见，稍后再试。"),
          QMessageBox::NoButton, this);
      dialog.addButton(QStringLiteral("确定"), QMessageBox::AcceptRole);
      dialog.exec();
      return false;
    }
    return true;
  }

  CalibrationPreparationDialog *ensureCalibrationPreparationDialog() {
    if (calibrationPreparationDialog_ != nullptr) {
      return calibrationPreparationDialog_;
    }
    auto *dialog = new CalibrationPreparationDialog(this);
    dialog->setStartHandler([this, dialog](CalibrationMode mode) {
      if (mode == CalibrationMode::RealWorld) {
        selectedCalibrationScreen_ = nullptr;
        return startCalibration(nullptr, CalibrationMode::RealWorld);
      }
      QScreen *chosenScreen = nullptr;
      if (!promptCalibrationScreenSelection(&chosenScreen)) {
        actionFeedback_ = QStringLiteral("已取消屏幕选择");
        update();
        return false;
      }
      selectedCalibrationScreen_ = chosenScreen;
      QScreen *target = chosenScreen != nullptr ? chosenScreen : dialog->screen();
      return startCalibration(target, CalibrationMode::Screen);
    });
    calibrationPreparationDialog_ = dialog;
    return dialog;
  }

  bool promptCalibrationScreenSelection(QScreen **chosenScreen) {
    if (chosenScreen == nullptr) {
      return false;
    }
    const QList<QScreen *> screens = QGuiApplication::screens();
    QScreen *defaultScreen = window() != nullptr ? window()->screen() : nullptr;
    if (defaultScreen == nullptr) {
      defaultScreen = QGuiApplication::primaryScreen();
    }
    if (screens.size() <= 1) {
      *chosenScreen = screens.isEmpty() ? defaultScreen : screens.front();
      return true;
    }

    // Show floating screen-number identification badges on every physical monitor
    // (like Windows Display Settings "Identify") and highlight the currently selected monitor.
    class ScreenIdentifyBadge final : public QWidget {
    public:
      ScreenIdentifyBadge(int number, bool isPrimary, const QSize &res)
          : QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint |
                                 Qt::WindowStaysOnTopHint |
                                 Qt::WindowDoesNotAcceptFocus |
                                 Qt::WindowTransparentForInput),
            number_(number), isPrimary_(isPrimary), res_(res) {
        setAttribute(Qt::WA_TranslucentBackground, true);
        setAttribute(Qt::WA_ShowWithoutActivating, true);
        setFixedSize(260, 146);
      }

      void setHighlighted(bool highlighted) {
        if (highlighted_ != highlighted) {
          highlighted_ = highlighted;
          update();
        }
      }

    protected:
      void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const QRectF r = rect().adjusted(4, 4, -4, -4);
        p.setBrush(highlighted_ ? QColor(20, 20, 24, 232) : QColor(16, 16, 20, 195));
        p.setPen(QPen(highlighted_ ? QColor("#ee2631") : QColor(255, 255, 255, 95),
                      highlighted_ ? 4.0 : 2.0));
        p.drawRoundedRect(r, 12, 12);

        QFont numFont(QStringLiteral("Noto Sans CJK SC"));
        numFont.setPixelSize(46);
        numFont.setWeight(QFont::Bold);
        p.setFont(numFont);
        p.setPen(highlighted_ ? QColor("#ffffff") : QColor("#d0d0d6"));
        p.drawText(QRectF(r.left(), r.top() + 14, r.width(), 58),
                   Qt::AlignCenter, QString::number(number_));

        QFont subFont(QStringLiteral("Noto Sans CJK SC"));
        subFont.setPixelSize(14);
        subFont.setWeight(highlighted_ ? QFont::DemiBold : QFont::Normal);
        p.setFont(subFont);
        p.setPen(highlighted_ ? QColor("#ff7b82") : QColor("#a0a0aa"));
        const QString title = QStringLiteral("显示器 %1%2")
                                  .arg(number_)
                                  .arg(isPrimary_ ? QStringLiteral("（主屏）") : QString());
        p.drawText(QRectF(r.left(), r.top() + 78, r.width(), 24),
                   Qt::AlignCenter, title);

        QFont resFont(QStringLiteral("Consolas"));
        resFont.setPixelSize(12);
        p.setFont(resFont);
        p.setPen(QColor("#92929c"));
        p.drawText(QRectF(r.left(), r.top() + 104, r.width(), 22),
                   Qt::AlignCenter,
                   QStringLiteral("%1 × %2%3")
                       .arg(res_.width())
                       .arg(res_.height())
                       .arg(highlighted_ ? QStringLiteral("  [当前已选]") : QString()));
      }

    private:
      int number_ = 1;
      bool isPrimary_ = false;
      bool highlighted_ = false;
      QSize res_;
    };

    std::vector<std::unique_ptr<ScreenIdentifyBadge>> badges;
    badges.reserve(static_cast<std::size_t>(screens.size()));
    QScreen *primary = QGuiApplication::primaryScreen();
    int defaultIndex = 0;

    QDialog selector(this);
    selector.setWindowTitle(QStringLiteral("选择校准屏幕"));
    selector.setModal(true);
    selector.setFixedSize(460, 210);
    selector.setStyleSheet(QStringLiteral(
        "QDialog{background:#121214;color:#f2f2f3;font-family:'Noto Sans CJK SC','Microsoft YaHei UI';}"
        "QLabel{color:#dcdce0;font-size:13px;background:transparent;}"
        "QComboBox{background:#1f1f24;color:#f4f4f5;border:1px solid #484850;padding:8px 10px;font-size:13px;}"
        "QComboBox QAbstractItemView{background:#1f1f24;color:#f4f4f5;selection-background-color:#ee2631;}"
        "QPushButton{background:#2d2d33;color:#f4f4f5;border:1px solid #4d4d55;padding:7px 20px;font-size:13px;}"
        "QPushButton:hover{background:#3a3a42;}"
        "QPushButton#confirmScreenBtn{background:#d52b31;border:none;font-weight:600;}"
        "QPushButton#confirmScreenBtn:hover{background:#e23a40;}"));
    auto *layout = new QVBoxLayout(&selector);
    layout->setContentsMargins(22, 18, 22, 18);
    layout->setSpacing(10);
    auto *title = new QLabel(
        QStringLiteral("检测到 %1 台显示器（各屏幕左上角已弹出对应编号标识），请选择校准屏幕：")
            .arg(screens.size()),
        &selector);
    title->setWordWrap(true);
    layout->addWidget(title);

    auto *combo = new QComboBox(&selector);
    for (int i = 0; i < screens.size(); ++i) {
      QScreen *s = screens.at(i);
      const QRect g = s->geometry();
      const QString label =
          QStringLiteral("显示器 %1%2 · %3 × %4 (%5)")
              .arg(i + 1)
              .arg(s == primary ? QStringLiteral("（主屏）") : QString())
              .arg(g.width())
              .arg(g.height())
              .arg(s->name());
      combo->addItem(label, i);
      if (s == defaultScreen) {
        defaultIndex = i;
      }
      auto badge = std::make_unique<ScreenIdentifyBadge>(i + 1, s == primary, g.size());
      const QRect avail = s->availableGeometry();
      // Place badge in top-left corner of each screen so it never obscures the centered selector dialog.
      badge->move(avail.topLeft() + QPoint(32, 32));
      badge->show();
      badges.push_back(std::move(badge));
    }
    const auto syncHighlight = [&badges](int activeIndex) {
      for (int i = 0; i < static_cast<int>(badges.size()); ++i) {
        badges[static_cast<std::size_t>(i)]->setHighlighted(i == activeIndex);
      }
    };
    combo->setCurrentIndex(defaultIndex);
    syncHighlight(defaultIndex);
    connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), &selector, syncHighlight);
    layout->addWidget(combo);

    auto *btnRow = new QHBoxLayout();
    btnRow->addStretch(1);
    auto *cancelBtn = new QPushButton(QStringLiteral("取消"), &selector);
    auto *confirmBtn = new QPushButton(QStringLiteral("确认并继续"), &selector);
    confirmBtn->setObjectName(QStringLiteral("confirmScreenBtn"));
    confirmBtn->setDefault(true);
    btnRow->addWidget(cancelBtn);
    btnRow->addWidget(confirmBtn);
    layout->addLayout(btnRow);
    connect(cancelBtn, &QPushButton::clicked, &selector, &QDialog::reject);
    connect(confirmBtn, &QPushButton::clicked, &selector, &QDialog::accept);

    const int execResult = selector.exec();
    badges.clear();
    if (execResult != QDialog::Accepted) {
      return false;
    }
    const int idx = combo->currentIndex();
    *chosenScreen = (idx >= 0 && idx < screens.size()) ? screens.at(idx) : defaultScreen;
    return true;
  }

  [[nodiscard]] bool promptSubjectIdDialog() {
    class SubjectIdPromptDialog final : public QDialog {
    public:
      explicit SubjectIdPromptDialog(QWidget *parent)
          : QDialog(parent, Qt::Dialog | Qt::FramelessWindowHint) {
        setAttribute(Qt::WA_TranslucentBackground, true);
        setModal(true);
      }

    protected:
      void mousePressEvent(QMouseEvent *event) override {
        if (event->button() == Qt::LeftButton && event->position().y() <= 44.0) {
          dragging_ = true;
          dragOffset_ = event->globalPosition().toPoint() - frameGeometry().topLeft();
          event->accept();
          return;
        }
        QDialog::mousePressEvent(event);
      }

      void mouseMoveEvent(QMouseEvent *event) override {
        if (dragging_ && (event->buttons() & Qt::LeftButton)) {
          move(event->globalPosition().toPoint() - dragOffset_);
          event->accept();
          return;
        }
        QDialog::mouseMoveEvent(event);
      }

      void mouseReleaseEvent(QMouseEvent *event) override {
        dragging_ = false;
        QDialog::mouseReleaseEvent(event);
      }

    private:
      bool dragging_ = false;
      QPoint dragOffset_;
    };

    SubjectIdPromptDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("被试编号 - XDCLAB Eye Tracking"));
    dialog.setFixedWidth(576);

    auto *outerLayout = new QVBoxLayout(&dialog);
    outerLayout->setContentsMargins(10, 10, 10, 14);
    outerLayout->setSpacing(0);

    auto *card = new QWidget(&dialog);
    card->setObjectName(QStringLiteral("subjectCard"));
    auto *shadow = new QGraphicsDropShadowEffect(card);
    shadow->setBlurRadius(22);
    shadow->setOffset(0, 6);
    shadow->setColor(QColor(0, 0, 0, 165));
    card->setGraphicsEffect(shadow);
    card->setStyleSheet(QStringLiteral(
        "QWidget#subjectCard{"
        "  background-color:#2b2b2e;"
        "  border:1px solid #4c4c52;"
        "  border-radius:6px;"
        "  font-family:'Noto Sans CJK SC','Microsoft YaHei UI';"
        "}"
        "QLabel#headerTitle{"
        "  color:#d6d6da;"
        "  font-size:13px;"
        "  background:transparent;"
        "}"
        "QPushButton#closeBtn{"
        "  background:transparent;"
        "  color:#c8c8cd;"
        "  border:none;"
        "  font-size:18px;"
        "  padding:0px;"
        "  min-width:24px;"
        "  max-width:24px;"
        "  min-height:24px;"
        "  max-height:24px;"
        "}"
        "QPushButton#closeBtn:hover{color:#ffffff;}"
        "QLabel#fieldLabel{"
        "  color:#f2f2f5;"
        "  font-size:20px;"
        "  font-weight:400;"
        "  background:transparent;"
        "}"
        "QLineEdit#subjectInput{"
        "  background-color:#dcdcdf;"
        "  color:#18181b;"
        "  border:1px solid #c6c6cb;"
        "  border-radius:2px;"
        "  padding:0 12px;"
        "  font-size:16px;"
        "  selection-background-color:#c22f36;"
        "  selection-color:#ffffff;"
        "}"
        "QLineEdit#subjectInput:focus{"
        "  background-color:#e5e5e8;"
        "  border:1px solid #f0f0f2;"
        "}"
        "QPushButton#confirmBtn{"
        "  background-color:#c22f36;"
        "  color:#ffffff;"
        "  border:none;"
        "  border-radius:3px;"
        "  font-size:16px;"
        "  font-weight:500;"
        "  padding:0 20px;"
        "}"
        "QPushButton#confirmBtn:hover{background-color:#d93a42;}"
        "QPushButton#confirmBtn:pressed{background-color:#a32329;}"
        "QLabel#errorLbl{"
        "  color:#ff7b82;"
        "  font-size:12px;"
        "  background:transparent;"
        "}"));
    outerLayout->addWidget(card);

    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(24, 14, 18, 28);
    layout->setSpacing(18);

    auto *headerRow = new QHBoxLayout();
    headerRow->setContentsMargins(0, 0, 0, 0);
    headerRow->setSpacing(8);
    auto *headerTitle = new QLabel(QStringLiteral("被试编号 - XDCLAB Eye Tracking"), card);
    headerTitle->setObjectName(QStringLiteral("headerTitle"));
    auto *closeBtn = new QPushButton(QStringLiteral("×"), card);
    closeBtn->setObjectName(QStringLiteral("closeBtn"));
    closeBtn->setCursor(Qt::PointingHandCursor);
    closeBtn->setFocusPolicy(Qt::NoFocus);
    headerRow->addWidget(headerTitle);
    headerRow->addStretch(1);
    headerRow->addWidget(closeBtn);
    layout->addLayout(headerRow);

    auto *formRow = new QHBoxLayout();
    formRow->setContentsMargins(0, 4, 6, 0);
    formRow->setSpacing(12);

    auto *fieldLbl = new QLabel(QStringLiteral("被试编号："), card);
    fieldLbl->setObjectName(QStringLiteral("fieldLabel"));

    auto *input = new QLineEdit(card);
    input->setObjectName(QStringLiteral("subjectInput"));
    input->setFixedHeight(40);
    input->setPlaceholderText(QStringLiteral("例如：001 或 S01"));
    input->setText(currentSubjectId_);
    input->selectAll();

    auto *confirmBtn = new QPushButton(QStringLiteral("确认"), card);
    confirmBtn->setObjectName(QStringLiteral("confirmBtn"));
    confirmBtn->setFixedSize(84, 40);
    confirmBtn->setCursor(Qt::PointingHandCursor);
    confirmBtn->setDefault(true);

    formRow->addWidget(fieldLbl);
    formRow->addWidget(input, 1);
    formRow->addWidget(confirmBtn);
    layout->addLayout(formRow);

    auto *errorLbl = new QLabel(card);
    errorLbl->setObjectName(QStringLiteral("errorLbl"));
    errorLbl->setVisible(false);
    layout->addWidget(errorLbl);

    QString acceptedId;
    const auto tryAccept = [&] {
      QString cleaned;
      QString validationError;
      if (!etcap::validateSubjectIdInput(input->text(), &cleaned, &validationError)) {
        errorLbl->setText(validationError);
        errorLbl->setVisible(true);
        dialog.adjustSize();
        input->setFocus();
        return;
      }
      acceptedId = cleaned;
      dialog.accept();
    };
    connect(confirmBtn, &QPushButton::clicked, &dialog, tryAccept);
    connect(input, &QLineEdit::returnPressed, &dialog, tryAccept);
    connect(closeBtn, &QPushButton::clicked, &dialog, &QDialog::reject);

    dialog.adjustSize();
    if (QWidget *topWin = window(); topWin != nullptr && topWin->isVisible()) {
      const QRect hostRect = topWin->frameGeometry();
      dialog.move(hostRect.center() - QPoint(dialog.width() / 2, dialog.height() / 2));
    }

    input->setFocus();
    if (dialog.exec() != QDialog::Accepted || acceptedId.isEmpty()) {
      return false;
    }
    currentSubjectId_ = acceptedId;
    qCInfo(kAppLog).noquote()
        << QStringLiteral("Subject ID set for calibration/recording: %1").arg(currentSubjectId_);
    return true;
  }

  void showCalibrationPreparation(bool promptSubjectIdIfInactive = false) {
    cancelRecordingWearerConfirmation();
    if (!ensureCamerasReadyForOperation(QStringLiteral("无法进入校准"))) {
      return;
    }
    if (promptSubjectIdIfInactive && !hasActiveMappingForRecording() &&
        !demoMode_ && !subjectIdPromptSuppressedForTest_) {
      if (!promptSubjectIdDialog()) {
        setStickyActionFeedback(QStringLiteral("已取消输入被试编号"));
        update();
        return;
      }
    }
    selectedCalibrationScreen_ = nullptr;
    actionFeedback_ = QStringLiteral("请选择校准模式并点击“开始”");
    closePanel();
    CalibrationPreparationDialog *dialog = ensureCalibrationPreparationDialog();
    QScreen *hostScreen = window() != nullptr ? window()->screen() : QGuiApplication::primaryScreen();
    if (hostScreen != nullptr) {
      const QRect area = hostScreen->availableGeometry();
      dialog->move(area.center() - QPoint(dialog->width() / 2, dialog->height() / 2));
    }
    dialog->open();
    dialog->raise();
    dialog->activateWindow();
  }

  [[nodiscard]] bool recordingStartPreflight() {
    pollPackaging(false);
    // Background XDC packaging runs on a dedicated low-priority FIFO queue and never blocks
    // starting the next recording (each session writes to its own unique directory).
    if (calibrationRunning()) {
      actionFeedback_ = QStringLiteral("请先停止校准，再开始录制");
      return false;
    }
    if (!ensureCamerasReadyForOperation(QStringLiteral("无法开始录制"))) {
      return false;
    }
    return true;
  }

  [[nodiscard]] bool hasActiveMappingForRecording() const {
    if (cxCy2UvModel_.valid()) {
      return true;
    }
    if (binocularMode_) {
      return binocularMappingMethod_ == BinocularMappingMethod::PupilLabsGeometry
                 ? binocularGazeModel_.valid
                 : cyclopeanQuadraticModel_.valid;
    }
    return activeCalibrationModel_ != etcap::CalibrationModel::None &&
           calibrationModelAvailable(activeCalibrationModel_);
  }

  [[nodiscard]] bool hasAnyCalibrationArtifact() const {
    return cxCy2UvModel_.valid() ||
           activeCalibrationModel_ != etcap::CalibrationModel::None ||
           calibrationComparison_.mapT6.report.valid ||
           calibrationComparison_.quadratic.report.valid ||
           binocularGazeModel_.valid || cyclopeanQuadraticModel_.valid ||
           cyclopeanQuadraticModel_.eyes[0].report.valid ||
           cyclopeanQuadraticModel_.eyes[1].report.valid ||
           cyclopeanQuadraticModel_.mapping.report.valid;
  }

  void cancelRecordingWearerConfirmation() {
    const bool confirmationButtonHadFocus =
        (recordingConfirmButton_ != nullptr && recordingConfirmButton_->hasFocus()) ||
        (recordingRecalibrateButton_ != nullptr &&
         recordingRecalibrateButton_->hasFocus());
    recordingWearerConfirmationPending_ = false;
    setRecordingConfirmationButtonsVisible(false);
    if (confirmationButtonHadFocus) {
      setFocus(Qt::OtherFocusReason);
    }
  }

  void showRecordingWearerConfirmation() {
    clearTransientNotification();
    recordingWearerConfirmationPending_ = true;
    closePanel();
    actionFeedback_.clear();
    setRecordingConfirmationButtonsVisible(true);
    update();
  }

  void resolveRecordingWearerConfirmation(bool sameWearer) {
    cancelRecordingWearerConfirmation();
    setCursor(Qt::ArrowCursor);
    if (!sameWearer) {
      deactivateMappingForNewWearer();
      actionFeedback_ = QStringLiteral("已清除之前的校准，请为当前佩戴者重新校准");
      showCalibrationPreparation(true);
      refreshStatus();
      update();
      return;
    }
    if (!recordingStartPreflight()) {
      showRecordingFailureNotification(
          QStringLiteral("无法开始录制，请检查设备状态后重试"));
      refreshStatus();
      update();
      return;
    }
    if (etcap::recordingMappingRequired(demoMode_,
                                        hasActiveMappingForRecording())) {
      actionFeedback_ = QStringLiteral("当前校准已失效，请重新校准");
      showCalibrationPreparation(true);
      refreshStatus();
      update();
      return;
    }
    if (!startRecording()) {
      showRecordingFailureNotification(
          QStringLiteral("无法开始录制，请检查保存位置和设备状态后重试"));
      refreshStatus();
      update();
      return;
    }
    clearTransientNotification();
    refreshStatus();
    update();
  }

  void deactivateMappingForNewWearer() {
    cancelRecordingWearerConfirmation();
    activeCalibrationModel_ = etcap::CalibrationModel::None;
    calibrationComparison_ = etcap::ModelComparison{};
    binocularGazeModel_ = etcap::BinocularGazeModel{};
    cyclopeanQuadraticModel_ = etcap::CyclopeanQuadraticModel{};
    cxCy2UvModel_ = etcap::BinocularCxCy2UvModel{};
    pupilLabsBinocularPipeline_.setModel(binocularGazeModel_);
    latestPupilLabsUpdate_ = etcap::PupilLabsGazeUpdate{};
    lastMatchedEyeSequences_.fill(std::numeric_limits<uint32_t>::max());
    mappedGazeValid_ = false;
    mappedGazeStatus_.clear();
    clearMappedGazeTrail();
    gazeTrailElapsed_.invalidate();
  }

  void resetNearEyeModels() {
    nearEyeProcessor_.resetEyeModel();
    rightNearEyeProcessor_.resetEyeModel();
    submittedNearEyeSequence_ = std::numeric_limits<uint32_t>::max();
    submittedRightNearEyeSequence_ = std::numeric_limits<uint32_t>::max();
    nearEyeResult_ = etcap::NearEyePreviewResult{};
    rightNearEyeResult_ = etcap::NearEyePreviewResult{};
    deactivateMappingForNewWearer();
    resetPupilLabsBinocularTracking();
    cyclopeanQuadraticPrediction_ = etcap::CyclopeanQuadraticLivePrediction{};
    mappedGazeSource_ = QStringLiteral("none");
    calibrationRunState_ = CalibrationRunState::Idle;
    calibrationStatusText_ = QStringLiteral("眼部检测已重置，请重新校准");
  }

  static etcap::CalibrationSummaryStats readCalibrationSummaryFromDir(
      const std::filesystem::path &sessionDir) {
    etcap::CalibrationSummaryStats out;
    const std::filesystem::path jsonPath = sessionDir / "calibration_report.json";
    QFile f(QString::fromStdWString(jsonPath.wstring()));
    if (!f.open(QIODevice::ReadOnly)) {
      return out;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject()) {
      return out;
    }
    const QJsonObject obj = doc.object();
    out.valid = true;
    out.model_id = obj.value(QStringLiteral("model_id")).toString().toStdString();
    out.fit_mean_px = obj.value(QStringLiteral("fit_mean_error_px")).toDouble(0.0);
    out.fit_rms_px = obj.value(QStringLiteral("fit_rms_error_px")).toDouble(0.0);
    out.fit_max_px = obj.value(QStringLiteral("fit_max_error_px")).toDouble(0.0);
    const QJsonObject loocv = obj.value(QStringLiteral("loocv")).toObject();
    if (!loocv.isEmpty()) {
      out.loocv_mean_px = loocv.value(QStringLiteral("mean_error_px")).toDouble(0.0);
      out.loocv_p95_px = loocv.value(QStringLiteral("p95_error_px")).toDouble(0.0);
      out.loocv_mean_deg = loocv.value(QStringLiteral("mean_angular_error_deg")).toDouble(0.0);
      out.loocv_p95_deg = loocv.value(QStringLiteral("p95_angular_error_deg")).toDouble(0.0);
    }
    return out;
  }

  static QString formatSessionQualitySummary(
      const std::vector<etcap::ChannelQualityStats> &channels,
      const etcap::SessionUsabilityStats &usability,
      const etcap::CalibrationSummaryStats &cal,
      bool rawOnly) {
    const QString grade = QString::fromStdString(etcap::computeOverallSessionGrade(channels));
    double sceneFps = 0.0;
    double eyeFps = 0.0;
    for (const auto &c : channels) {
      if (c.channel == "Scene") {
        sceneFps = c.effective_fps;
      } else if (eyeFps <= 0.0) {
        eyeFps = c.effective_fps;
      }
    }
    QString text = QStringLiteral("%1 [%2] · 前视 %3 / 眼 %4 fps")
                       .arg(rawOnly ? QStringLiteral("原始录像已保存") : QStringLiteral("录像已保存"),
                            grade)
                       .arg(sceneFps, 0, 'f', 1)
                       .arg(eyeFps, 0, 'f', 1);
    if (usability.available) {
      text += QStringLiteral(" · 瞳孔 %1%").arg(usability.pupil_detected_ratio * 100.0, 0, 'f', 0);
      if (!rawOnly) {
        text += QStringLiteral(" · 注视 %1%").arg(usability.mapped_gaze_valid_ratio * 100.0, 0, 'f', 0);
      }
    }
    if (cal.valid && cal.loocv_mean_deg > 0.0) {
      text += QStringLiteral(" · 标定 %1°").arg(cal.loocv_mean_deg, 0, 'f', 2);
    } else if (cal.valid && cal.fit_rms_px > 0.0) {
      text += QStringLiteral(" · RMS %1px").arg(cal.fit_rms_px, 0, 'f', 1);
    }
    if (rawOnly) {
      text += QStringLiteral(" · 已生成 quality_report.html");
    } else {
      text += QStringLiteral(" · 已打包为 .xdc");
    }
    return text;
  }

  void requestStartRecording() {
    cancelRecordingWearerConfirmation();
    if (!recordingStartPreflight()) {
      showRecordingFailureNotification(
          QStringLiteral("无法开始录制，请检查设备状态后重试"));
      return;
    }
    if (etcap::recordingMappingRequired(demoMode_,
                                        hasActiveMappingForRecording())) {
      if (rawRecordingAllowed_) {
        if (!startRecording()) {
          showRecordingFailureNotification(
              QStringLiteral("无法开始原始录制，请检查保存位置和设备状态"));
        }
        return;
      }
      setStickyActionFeedback(QStringLiteral("录制前，请先完成校准"));
      showCalibrationPreparation(true);
      return;
    }
    if (!startRecording()) {
      showRecordingFailureNotification(
          QStringLiteral("无法开始录制，请检查保存位置和设备状态后重试"));
      refreshStatus();
      update();
      return;
    }
    clearTransientNotification();
    refreshStatus();
    update();
  }

  [[nodiscard]] std::filesystem::path createSessionOutputDirectory(
      etcap::SessionOutputKind kind) const {
    QString prefix;
    switch (activeHardwareKit_) {
    case etcap::HardwareKit::ProV1:
    case etcap::HardwareKit::OneToThreePro:
      prefix = QStringLiteral("Pro");
      break;
    case etcap::HardwareKit::ThreeUsbLite:
      prefix = QStringLiteral("Lite");
      break;
    default: {
      const auto leftModel =
          eye_.enabled() ? eye_.spec().cameraModel : etcap::CameraModel::Unknown;
      const auto rightModel =
          rightEye_.enabled() ? rightEye_.spec().cameraModel : etcap::CameraModel::Unknown;
      const bool hasLiteEye =
          leftModel == etcap::CameraModel::LiteEye30 || rightModel == etcap::CameraModel::LiteEye30;
      const bool hasProEye =
          leftModel == etcap::CameraModel::ProEye240 || rightModel == etcap::CameraModel::ProEye240;
      auto model = scene_.spec().cameraModel;
      if (hasLiteEye) {
        model = etcap::CameraModel::LiteEye30;
      } else if (hasProEye) {
        model = etcap::CameraModel::ProEye240;
      }
      prefix = hasLiteEye && hasProEye
                   ? QStringLiteral("litepro")
                   : QString::fromLatin1(etcap::cameraModelOutputPrefix(model));
      break;
    }
    }
    return etcap::makeUniqueSessionOutputPath(
        std::filesystem::path(outputRoot_.toStdWString()), prefix,
        QDateTime::currentDateTime(), kind, currentSubjectId_);
  }

  void writeSessionMetaForDirectory(const std::filesystem::path &session,
                                    bool rawOnly) const {
    auto makeMeta = [](const std::string &name, const CameraSpec &spec) {
      etcap::SessionChannelMeta m;
      m.channel = name;
      m.vid = spec.vid;
      m.pid = spec.pid;
      m.width = spec.width;
      m.height = spec.height;
      m.expected_fps = spec.actualFps > 0 ? static_cast<double>(spec.actualFps) : 30.0;
      m.rotate180 = spec.rotate180;
      m.sequence_authoritative = (spec.backend == etcap::CaptureBackend::LibUvc);
      m.backend = etcap::captureBackendName(spec.backend);
      return m;
    };
    std::vector<etcap::SessionChannelMeta> channelMetas;
    channelMetas.push_back(makeMeta("Scene", scene_.spec()));
    channelMetas.push_back(makeMeta("Left Eye", eye_.spec()));
    if (binocularMode_) {
      channelMetas.push_back(makeMeta("Right Eye", rightEye_.spec()));
    }
    const std::string pupilModel =
        etcap::pupilDetectorModelFileName(eye_.spec().cameraModel);
    (void)etcap::writeSessionMetaJson(
        session, etcap::hardwareKitName(activeHardwareKit_),
        etcap::captureBackendName(scene_.spec().backend), pupilModel,
        binocularMode_, rawOnly, channelMetas);
  }

  [[nodiscard]] bool startCalibrationRawRecording() {
    stopCalibrationRawRecording();
    calibrationSessionDir_.clear();
    lastCalibrationQualityStats_.clear();
    const std::filesystem::path session =
        createSessionOutputDirectory(etcap::SessionOutputKind::Calibration);
    if (session.empty()) {
      return false;
    }
    const std::filesystem::path rawDir = session / etcap::kRawStreamsDirectoryName;
    std::error_code rawDirError;
    std::filesystem::create_directories(rawDir, rawDirError);
    if (rawDirError) {
      return false;
    }
    QString analysisError;
    const int nearEyeInputRotationDegrees = eye_.spec().rotate180 ? 180 : 0;
    if (!analysisWriter_.start(session / "eye_tracking.csv",
                               nearEyeInputRotationDegrees, &analysisError)) {
      return false;
    }
    writeSessionMetaForDirectory(session, false);
    const bool sceneOpened = scene_.startRecording(rawDir / "Scene.mjpeg");
    const bool eyeOpened = eye_.startRecording(rawDir / "Left Eye.mjpeg");
    const bool rightEyeOpened =
        !binocularMode_ || rightEye_.startRecording(rawDir / "Right Eye.mjpeg");
    if (!sceneOpened || !eyeOpened || !rightEyeOpened) {
      scene_.stopRecording();
      eye_.stopRecording();
      rightEye_.stopRecording();
      QString ignored;
      (void)analysisWriter_.stop(&ignored);
      return false;
    }
    analysisWriterFailed_ = false;
    analysisWriterError_.clear();
    lastObservedAnalysisSequence_ = std::numeric_limits<uint32_t>::max();
    pendingAnalysisResults_.clear();
    recordingAnalysisStartSteadySeconds_ =
        eyeSnapshot_.hasFrame && std::isfinite(eyeSnapshot_.steadySeconds)
            ? eyeSnapshot_.steadySeconds
            : 0.0;
    calibrationSessionDir_ = session;
    calibrationRecordingActive_ = true;
    return true;
  }

  void stopCalibrationRawRecording() {
    if (!calibrationRecordingActive_) {
      return;
    }
    scene_.finishRecordingInput();
    eye_.finishRecordingInput();
    if (binocularMode_) {
      rightEye_.finishRecordingInput();
    }
    scene_.stopRecording();
    eye_.stopRecording();
    if (binocularMode_) {
      rightEye_.stopRecording();
    }
    recordAnalysisResultIfNew();
    QString closeError;
    (void)analysisWriter_.stop(&closeError);
    lastCalibrationQualityStats_.clear();
    lastCalibrationQualityStats_.push_back(scene_.lastQualityStats());
    lastCalibrationQualityStats_.push_back(eye_.lastQualityStats());
    if (binocularMode_) {
      lastCalibrationQualityStats_.push_back(rightEye_.lastQualityStats());
    }
    lastObservedAnalysisSequence_ = std::numeric_limits<uint32_t>::max();
    pendingAnalysisResults_.clear();
    recordingAnalysisStartSteadySeconds_ = 0.0;
    calibrationRecordingActive_ = false;
  }

  [[nodiscard]] bool startRecording() {
    if (nativeRecoveryBusy()) {
      actionFeedback_ = QStringLiteral("请等相机驱动恢复和重新检测完成后再录制");
      return false;
    }
    cancelRecordingWearerConfirmation();
    if (recordingStartFailureForTest_) {
      recordingStartFailureForTest_ = false;
      actionFeedback_ = QStringLiteral("无法创建录像文件，请检查保存位置后重试");
      return false;
    }
    recordingDisconnectActive_ = false;
    recordingDisconnectStartMs_ = 0;
    recordingDisconnectCount_ = 0;
    recordingTotalDisconnectMs_ = 0;
    recordingDisconnectIntervals_.clear();
    droppedFramesForTest_ = 0;
    analysisWriterError_.clear();
    analysisWriterFailed_ = false;
    if (demoMode_) {
      recording_ = true;
      recordingRawOnly_ = false;
      recordingPath_ = QStringLiteral("DEMO MODE");
      recordingElapsed_.restart();
      return true;
    }
    const std::filesystem::path session =
        createSessionOutputDirectory(etcap::SessionOutputKind::Recording);
    if (session.empty()) {
      actionFeedback_ = QStringLiteral("无法创建录像文件夹，请检查保存位置后重试");
      return false;
    }
    QString error;
    const bool rawOnly = !hasActiveMappingForRecording() && rawRecordingAllowed_;
    recordingRawOnly_ = rawOnly;
    const int nearEyeInputRotationDegrees = eye_.spec().rotate180 ? 180 : 0;
    const int rightNearEyeInputRotationDegrees = rightEye_.spec().rotate180 ? 180 : 0;
    bool mappingSaved = true;
    bool reportSaved = true;
    if (!rawOnly) {
      etcap::ActiveMappingSnapshotContext snapshotContext;
      etcap::CalibrationMappingReportContext reportContext;
      if (binocularMode_) {
        snapshotContext.rightNearEyeInputRotationDegrees =
            rightNearEyeInputRotationDegrees;
        reportContext.binocularSamples = &binocularCalibrationSamples_;
        reportContext.sceneIntrinsics = &activeSceneIntrinsics_;
        snapshotContext.sceneIntrinsics = &activeSceneIntrinsics_;
        if (binocularMappingMethod_ == BinocularMappingMethod::PupilLabsGeometry) {
          snapshotContext.kind =
              etcap::ActiveMappingSnapshotKind::PupilLabsGeometry;
          snapshotContext.binocularModel = &binocularGazeModel_;
          reportContext.binocularModel = &binocularGazeModel_;
        } else {
          snapshotContext.kind =
              etcap::ActiveMappingSnapshotKind::CyclopeanQuadratic;
          snapshotContext.cyclopeanModel = &cyclopeanQuadraticModel_;
          reportContext.cyclopeanModel = &cyclopeanQuadraticModel_;
        }
      }
      if (cxCy2UvModel_.valid()) {
        reportContext.cxCy2UvModel = &cxCy2UvModel_;
        reportContext.cxCy2UvBinocular = binocularMode_;
        reportContext.sceneIntrinsics = &activeSceneIntrinsics_;
        (void)etcap::writeCxCy2UvMappingJson(
            session, cxCy2UvModel_, binocularMode_,
            activeSceneIntrinsics_.valid ? activeSceneIntrinsics_.imageWidth : 1920,
            activeSceneIntrinsics_.valid ? activeSceneIntrinsics_.imageHeight : 1080,
            &error);
      }
      mappingSaved = etcap::writeActiveMappingSnapshot(
          session, activeCalibrationModel_, calibrationComparison_,
          nearEyeInputRotationDegrees, snapshotContext, &error);
      reportSaved = mappingSaved && etcap::writeCalibrationMappingReport(
                                        session, activeCalibrationModel_,
                                        calibrationSamples_,
                                        calibrationComparison_,
                                        reportContext, &error);
    }
    const bool analysisOpened =
        reportSaved && analysisWriter_.start(session / "eye_tracking.csv",
                                              nearEyeInputRotationDegrees, &error);
    const bool rightAnalysisOpened =
        !binocularMode_ ||
        (analysisOpened &&
         rightAnalysisWriter_.start(session / "right_eye_tracking.csv",
                                    rightNearEyeInputRotationDegrees,
                                    etcap::RecordedEyeRole::Right, &error));
    if (!mappingSaved || !reportSaved || !analysisOpened || !rightAnalysisOpened) {
      QString closeError;
      if (!analysisWriter_.stop(&closeError) && error.isEmpty()) {
        error = closeError;
      }
      closeError.clear();
      if (!rightAnalysisWriter_.stop(&closeError) && error.isEmpty()) {
        error = closeError;
      }
      scene_.stopRecording();
      eye_.stopRecording();
      rightEye_.stopRecording();
      recordingRawOnly_ = false;
      actionFeedback_ = QStringLiteral("无法创建录像文件，请检查保存位置后重试");
      return false;
    }

    // Write standardized session_meta.json for dual-end & Python quality tooling.
    writeSessionMetaForDirectory(session, rawOnly);

    const std::filesystem::path rawDir = session / etcap::kRawStreamsDirectoryName;
    std::error_code rawDirError;
    std::filesystem::create_directories(rawDir, rawDirError);
    if (rawDirError) {
      QString closeError;
      (void)analysisWriter_.stop(&closeError);
      closeError.clear();
      (void)rightAnalysisWriter_.stop(&closeError);
      recordingRawOnly_ = false;
      actionFeedback_ = QStringLiteral("无法创建原始录像子目录，请检查保存位置后重试");
      return false;
    }

    const bool sceneOpened = scene_.startRecording(rawDir / "Scene.mjpeg");
    const bool eyeOpened = eye_.startRecording(rawDir / "Left Eye.mjpeg");
    const bool rightEyeOpened =
        !binocularMode_ || rightEye_.startRecording(rawDir / "Right Eye.mjpeg");
    if (!sceneOpened || !eyeOpened || !rightEyeOpened) {
      scene_.stopRecording();
      eye_.stopRecording();
      rightEye_.stopRecording();
      QString closeError;
      (void)analysisWriter_.stop(&closeError);
      closeError.clear();
      (void)rightAnalysisWriter_.stop(&closeError);
      recordingRawOnly_ = false;
      actionFeedback_ = QStringLiteral("录像未能开始，请检查相机连接和保存位置后重试");
      return false;
    }
    lastObservedAnalysisSequence_ = std::numeric_limits<uint32_t>::max();
    lastObservedRightAnalysisSequence_ = std::numeric_limits<uint32_t>::max();
    pendingAnalysisResults_.clear();
    pendingRightAnalysisResults_.clear();
    recordingAnalysisStartSteadySeconds_ = eyeSnapshot_.hasFrame ? eyeSnapshot_.steadySeconds : 0.0;
    recordingRightAnalysisStartSteadySeconds_ =
        rightEyeSnapshot_.hasFrame ? rightEyeSnapshot_.steadySeconds : 0.0;
    analysisWriterError_.clear();
    analysisWriterFailed_ = false;
    recording_ = true;
    recordingPath_ = QString::fromStdWString(session.wstring());
    recordingElapsed_.restart();
    return true;
  }

  void stopRecording(bool showCompletion = true) {
    cancelRecordingWearerConfirmation();
    if (!recording_) {
      return;
    }
    if (!demoMode_) {
      const qint64 durationMs = recordingElapsed_.isValid() ? recordingElapsed_.elapsed() : 0;
      const bool rawOnly = recordingRawOnly_;
      recordingRawOnly_ = false;
      scene_.finishRecordingInput();
      eye_.finishRecordingInput();
      if (binocularMode_) {
        rightEye_.finishRecordingInput();
      }
      scene_.stopRecording();
      eye_.stopRecording();
      if (binocularMode_) {
        rightEye_.stopRecording();
      }
      std::vector<etcap::ChannelQualityStats> qualityStats;
      qualityStats.push_back(scene_.lastQualityStats());
      qualityStats.push_back(eye_.lastQualityStats());
      if (binocularMode_) {
        qualityStats.push_back(rightEye_.lastQualityStats());
      }
      const std::string kitLabel = etcap::hardwareKitName(activeHardwareKit_);
      const std::string backendLabel = etcap::captureBackendName(scene_.spec().backend);
      lastRecordingQualityStats_ = qualityStats;
      lastRecordingKitLabel_ = kitLabel;
      lastRecordingBackendLabel_ = backendLabel;
      const std::filesystem::path sessionDir(recordingPath_.toStdWString());
      etcap::CalibrationSummaryStats calSummary;
      if (!recordingPath_.isEmpty()) {
        calSummary = readCalibrationSummaryFromDir(sessionDir);
        (void)etcap::writeSessionQualityReportJson(
            sessionDir, kitLabel, backendLabel, qualityStats, nullptr,
            calSummary.valid ? &calSummary : nullptr);
        (void)etcap::writeSessionQualityReportHtml(
            sessionDir, kitLabel, backendLabel, qualityStats, nullptr,
            calSummary.valid ? &calSummary : nullptr);
      }
      recordAnalysisResultIfNew();
      QString closeError;
      const bool analysisClosed = analysisWriter_.stop(&closeError);
      QString rightCloseError;
      const bool rightAnalysisClosed = rightAnalysisWriter_.stop(&rightCloseError);
      const RecordingStats sceneStats = scene_.recordingStats();
      const RecordingStats eyeStats = eye_.recordingStats();
      const RecordingStats rightEyeStats = rightEye_.recordingStats();
      etcap::RecordingCompletionSummary summary;
      summary.durationMs = durationMs;
      summary.channels = {
          {QStringLiteral("前视相机"), sceneStats.writtenFrames},
          {binocularMode_ ? QStringLiteral("左近眼相机")
               : activeHardwareKit_ == etcap::HardwareKit::ProV1 ? QStringLiteral("右近眼相机")
                                                                  : QStringLiteral("近眼相机"),
           eyeStats.writtenFrames}};
      if (binocularMode_) {
        summary.channels.push_back({QStringLiteral("右近眼相机"), rightEyeStats.writtenFrames});
      }
      if (!analysisClosed) {
        analysisWriterError_ = closeError;
        analysisWriterFailed_ = true;
      }
      if (!rightAnalysisClosed) {
        analysisWriterError_ = rightCloseError;
        analysisWriterFailed_ = true;
      }
      if (recordingDisconnectActive_) {
        recordingDisconnectActive_ = false;
        const qint64 gapMs = qMax<qint64>(0, durationMs - recordingDisconnectStartMs_);
        recordingTotalDisconnectMs_ += gapMs;
        recordingDisconnectIntervals_.push_back(
            QStringLiteral("%1-%2")
                .arg(formatRecordingOffsetMmSs(recordingDisconnectStartMs_),
                     formatRecordingOffsetMmSs(durationMs)));
      }
      const bool streamRestarted = recordingDisconnectCount_ > 0 ||
                                   sceneStats.sequenceDiscontinuities > 0 ||
                                   eyeStats.sequenceDiscontinuities > 0 ||
                                   (binocularMode_ &&
                                    rightEyeStats.sequenceDiscontinuities > 0);
      const bool sessionComplete = !analysisWriterFailed_ && sceneStats.failedWrites == 0 &&
                                   eyeStats.failedWrites == 0 && sceneStats.writtenFrames > 0 &&
                                   eyeStats.writtenFrames > 0 && !streamRestarted &&
                                   (!binocularMode_ ||
                                    (rightEyeStats.failedWrites == 0 &&
                                     rightEyeStats.writtenFrames > 0));
      recording_ = false;
      lastObservedAnalysisSequence_ = std::numeric_limits<uint32_t>::max();
      lastObservedRightAnalysisSequence_ = std::numeric_limits<uint32_t>::max();
      pendingAnalysisResults_.clear();
      pendingRightAnalysisResults_.clear();
      recordingAnalysisStartSteadySeconds_ = 0.0;
      recordingRightAnalysisStartSteadySeconds_ = 0.0;
      recordingElapsed_.invalidate();
      const auto buildIncompleteWarning = [&]() -> QString {
        if (streamRestarted) {
          QString detail = QStringLiteral("录像未完整保存：录制期间相机断开");
          if (recordingDisconnectCount_ > 0) {
            const double missingSec = static_cast<double>(recordingTotalDisconnectMs_) / 1000.0;
            detail += QStringLiteral("（断流 %1 次，缺失约 %2 秒")
                          .arg(recordingDisconnectCount_)
                          .arg(missingSec, 0, 'f', 1);
            if (!recordingDisconnectIntervals_.isEmpty()) {
              detail += QStringLiteral("：%1").arg(recordingDisconnectIntervals_.join(QStringLiteral("、")));
            }
            detail += QStringLiteral("）");
            if (recordingTotalDisconnectMs_ >= 1000) {
              detail += QStringLiteral("，建议重录");
            }
          }
          detail += QStringLiteral("。原始文件与质量报告已保留。");
          return detail;
        }
        return QStringLiteral("录像未完整保存：磁盘写入失败（请检查保存位置剩余空间或目录权限）。已写入的原始文件与质量报告已保留。");
      };
      if (rawOnly) {
        etcap::SessionUsabilityStats usability;
        if (sessionComplete && !sessionDir.empty()) {
          const etcap::SceneGazeExportResult gazeRes = etcap::writeSceneGazeCsv(sessionDir);
          if (gazeRes.ok) {
            usability = etcap::summarizeDataCsvUsability(sessionDir / "data.csv");
            (void)etcap::writeSessionQualityReportJson(
                sessionDir, kitLabel, backendLabel, qualityStats,
                usability.available ? &usability : nullptr, nullptr);
            (void)etcap::writeSessionQualityReportHtml(
                sessionDir, kitLabel, backendLabel, qualityStats,
                usability.available ? &usability : nullptr, nullptr);
          }
          packagingFeedback_ = formatSessionQualitySummary(qualityStats, usability, calSummary, true);
          packagingFeedbackElapsed_.restart();
          actionFeedback_ = packagingFeedback_;
          if (showCompletion) {
            presentRecordingCompletion(std::move(summary), recordingPath_, true);
          }
          if (autoOpenQualityReport_) {
            const QString htmlPath = QDir(recordingPath_).filePath(QStringLiteral("quality_report.html"));
            if (QFileInfo::exists(htmlPath)) {
              QDesktopServices::openUrl(QUrl::fromLocalFile(htmlPath));
            }
          }
        } else {
          const QString warnMsg = buildIncompleteWarning();
          packagingFeedback_ = warnMsg;
          packagingFeedbackElapsed_.restart();
          setStickyActionFeedback(warnMsg);
          showTransientNotification(warnMsg);
          if (showCompletion) {
            summary.incomplete = true;
            summary.warningSummary = warnMsg;
            presentRecordingCompletion(std::move(summary), recordingPath_, true);
          }
        }
        if (recordingStoppedHandler_) {
          recordingStoppedHandler_();
        }
        return;
      }
      if (sessionComplete && !sessionDir.empty()) {
        PackagingJob job;
        job.sessionDir = sessionDir;
        job.qualityStats = qualityStats;
        job.kitLabel = kitLabel;
        job.backendLabel = backendLabel;
        job.calSummary = calSummary;
        job.summary = std::move(summary);
        enqueuePackagingJob(std::move(job));
        setStickyActionFeedback(QStringLiteral("已转入后台打包 .xdc（可立即开始下一次录制）"));
      } else {
        const QString warnMsg = buildIncompleteWarning();
        packagingFeedback_ = warnMsg;
        packagingFeedbackElapsed_.restart();
        setStickyActionFeedback(warnMsg);
        showTransientNotification(warnMsg);
        if (showCompletion) {
          summary.incomplete = true;
          summary.warningSummary = warnMsg;
          presentRecordingCompletion(std::move(summary), recordingPath_, true);
        }
      }
      if (recordingStoppedHandler_) {
        recordingStoppedHandler_();
      }
      return;
    }
    recording_ = false;
    recordingRawOnly_ = false;
    lastObservedAnalysisSequence_ = std::numeric_limits<uint32_t>::max();
    lastObservedRightAnalysisSequence_ = std::numeric_limits<uint32_t>::max();
    pendingAnalysisResults_.clear();
    pendingRightAnalysisResults_.clear();
    recordingAnalysisStartSteadySeconds_ = 0.0;
    recordingRightAnalysisStartSteadySeconds_ = 0.0;
    recordingElapsed_.invalidate();
    setStickyActionFeedback(QStringLiteral("演示录制已停止（未写入文件）"));
    if (recordingStoppedHandler_) {
      recordingStoppedHandler_();
    }
  }

  struct PackagingJob {
    std::filesystem::path sessionDir;
    std::vector<etcap::ChannelQualityStats> qualityStats;
    std::string kitLabel;
    std::string backendLabel;
    etcap::CalibrationSummaryStats calSummary;
    etcap::RecordingCompletionSummary summary;
    bool isCalibration = false;
  };

  struct PackagingCompletion {
    etcap::RecordingPackageResult result;
    std::vector<etcap::ChannelQualityStats> qualityStats;
    etcap::SessionUsabilityStats usability;
    etcap::CalibrationSummaryStats calSummary;
    etcap::RecordingCompletionSummary summary;
    bool isCalibration = false;
  };

  void ensurePackagingWorkerStarted() {
    if (packagingThread_.joinable()) {
      return;
    }
    packagingStopRequested_ = false;
    packagingThread_ = std::thread([this] { packagingWorkerLoop(); });
  }

  void enqueuePackagingJob(PackagingJob job) {
    ensurePackagingWorkerStarted();
    {
      std::lock_guard<std::mutex> lock(packagingMutex_);
      packagingQueue_.push_back(std::move(job));
    }
    packagingCv_.notify_one();
  }

  [[nodiscard]] std::size_t pendingPackagingCount() const {
    std::lock_guard<std::mutex> lock(packagingMutex_);
    return packagingQueue_.size() + (packagingInFlight_ ? 1U : 0U);
  }

  void packagingWorkerLoop() {
#ifdef Q_OS_WIN
    // Keep background XDC packaging below normal priority so live 240fps capture & write win.
    (void)SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
    for (;;) {
      PackagingJob job;
      {
        std::unique_lock<std::mutex> lock(packagingMutex_);
        packagingCv_.wait(lock, [this] {
          return packagingStopRequested_ || !packagingQueue_.empty();
        });
        if (packagingQueue_.empty()) {
          if (packagingStopRequested_) {
            break;
          }
          continue;
        }
        job = std::move(packagingQueue_.front());
        packagingQueue_.pop_front();
        packagingInFlight_ = true;
      }

      PackagingCompletion completed;
      completed.qualityStats = job.qualityStats;
      completed.calSummary = job.calSummary;
      completed.summary = std::move(job.summary);
      completed.isCalibration = job.isCalibration;
      try {
        // Generate data.csv and final quality reports BEFORE packaging so every
        // auxiliary file gets embedded inside the .xdc archive and cleaned up on disk.
        const etcap::SceneGazeExportResult gazeRes = etcap::writeSceneGazeCsv(job.sessionDir);
        if (gazeRes.ok) {
          completed.usability = etcap::summarizeDataCsvUsability(job.sessionDir / "data.csv");
          (void)etcap::writeSessionQualityReportJson(
              job.sessionDir, job.kitLabel, job.backendLabel, job.qualityStats,
              completed.usability.available ? &completed.usability : nullptr,
              job.calSummary.valid ? &job.calSummary : nullptr);
          (void)etcap::writeSessionQualityReportHtml(
              job.sessionDir, job.kitLabel, job.backendLabel, job.qualityStats,
              completed.usability.available ? &completed.usability : nullptr,
              job.calSummary.valid ? &job.calSummary : nullptr);
        }
        completed.result = etcap::packageRecordingSession(job.sessionDir);
      } catch (const std::exception &exception) {
        completed.result.retainedSessionPath = job.sessionDir;
        completed.result.error = QStringLiteral("XDC 封装异常：%1")
                                     .arg(QString::fromLocal8Bit(exception.what()));
      } catch (...) {
        completed.result.retainedSessionPath = job.sessionDir;
        completed.result.error = QStringLiteral("XDC 封装发生未知异常");
      }

      {
        std::lock_guard<std::mutex> lock(packagingMutex_);
        packagingCompleted_.push_back(std::move(completed));
        packagingInFlight_ = false;
      }
      packagingIdleCv_.notify_all();
    }
  }

  void shutdownPackagingWorker() {
    pollPackaging(true);
    {
      std::lock_guard<std::mutex> lock(packagingMutex_);
      packagingStopRequested_ = true;
    }
    packagingCv_.notify_all();
    if (packagingThread_.joinable()) {
      packagingThread_.join();
    }
    pollPackaging(false);
  }

  void presentRecordingCompletion(etcap::RecordingCompletionSummary summary,
                                  const QString &path, bool isRawDirectory) {
    if (!active_ || demoMode_ || path.isEmpty()) {
      return;
    }
    const QFileInfo info(path);
    if (isRawDirectory ? !info.isDir() : !info.isFile()) {
      return;
    }
    summary.savedPath = QDir::toNativeSeparators(info.absoluteFilePath());
    summary.folderPath = QDir::toNativeSeparators(isRawDirectory ? info.absoluteFilePath()
                                                                 : info.absolutePath());
    etcap::createRecordingCompletionDialog(this, summary)->show();
  }

  void pollPackaging(bool waitForCompletion) {
    if (waitForCompletion) {
      std::unique_lock<std::mutex> lock(packagingMutex_);
      packagingIdleCv_.wait(lock, [this] {
        return packagingQueue_.empty() && !packagingInFlight_;
      });
    }
    std::deque<PackagingCompletion> finished;
    {
      std::lock_guard<std::mutex> lock(packagingMutex_);
      finished.swap(packagingCompleted_);
    }
    for (PackagingCompletion &item : finished) {
      if (item.result.ok) {
        if (!item.result.warning.isEmpty()) {
          qWarning("Recording saved with cleanup warning: %s",
                   qPrintable(item.result.warning));
        }
        packagingFeedback_ = formatSessionQualitySummary(
            item.qualityStats, item.usability, item.calSummary, false);
        if (item.isCalibration) {
          packagingFeedback_.replace(QStringLiteral("录像已保存"), QStringLiteral("校准原片已保存"));
        } else {
          presentRecordingCompletion(std::move(item.summary),
                                     QString::fromStdWString(item.result.xdcPath.wstring()), false);
        }
      } else {
        const QString retained = QString::fromStdWString(item.result.retainedSessionPath.wstring());
        qWarning("XDC packaging failed: %s", qPrintable(item.result.error));
        packagingFeedback_ = QStringLiteral("录像保存失败，原始文件已保留：%1")
                                 .arg(retained);
      }
      packagingFeedbackElapsed_.restart();
      actionFeedback_ = packagingFeedback_;
    }
  }

  void beginPanelFade(qreal targetOpacity) {
    panelFadeStartOpacity_ = panelOpacity_;
    panelFadeTargetOpacity_ = targetOpacity;
    panelFadeElapsed_.restart();
    panelFading_ = true;
  }

  void showPanel(Panel panel) {
    if (panel == Panel::None) {
      closePanel();
      return;
    }
    if (panel != Panel::Settings) {
      saveLocationHovered_ = false;
    }
    if (panel != Panel::Info) {
      infoFeedbackHovered_ = false;
    }
    bannerFeedbackHovered_ = false;
    refreshInteractiveCursor();
    if (renderedPanel_ == panel) {
      panel_ = panel;
      pendingPanel_ = Panel::None;
      beginPanelFade(1.0);
      return;
    }
    if (renderedPanel_ == Panel::None) {
      panel_ = panel;
      pendingPanel_ = Panel::None;
      renderedPanel_ = panel;
      panelOpacity_ = 0.0;
      beginPanelFade(1.0);
      return;
    }
    panel_ = Panel::None;
    pendingPanel_ = panel;
    beginPanelFade(0.0);
  }

  void closePanel() {
    panel_ = Panel::None;
    pendingPanel_ = Panel::None;
    saveLocationHovered_ = false;
    infoFeedbackHovered_ = false;
    refreshInteractiveCursor();
    if (renderedPanel_ == Panel::None) {
      panelOpacity_ = 0.0;
      panelFading_ = false;
      return;
    }
    beginPanelFade(0.0);
  }

  void advancePanelFade() {
    if (!panelFading_) {
      return;
    }
    const qreal progress = clamp01(panelFadeElapsed_.elapsed() / static_cast<qreal>(kPanelFadeDurationMs));
    panelOpacity_ = panelFadeStartOpacity_ + (panelFadeTargetOpacity_ - panelFadeStartOpacity_) * easeOutCubic(progress);
    if (progress < 1.0) {
      return;
    }
    panelOpacity_ = panelFadeTargetOpacity_;
    panelFading_ = false;
    if (panelOpacity_ > 0.0) {
      return;
    }
    renderedPanel_ = Panel::None;
    if (pendingPanel_ != Panel::None) {
      const Panel next = pendingPanel_;
      pendingPanel_ = Panel::None;
      showPanel(next);
    }
  }

  void resetPanelAnimation() {
    panel_ = Panel::None;
    renderedPanel_ = Panel::None;
    pendingPanel_ = Panel::None;
    panelOpacity_ = 0.0;
    panelFading_ = false;
    panelFadeStartOpacity_ = 0.0;
    panelFadeTargetOpacity_ = 0.0;
    panelFadeElapsed_.invalidate();
    saveLocationHovered_ = false;
    infoFeedbackHovered_ = false;
    refreshInteractiveCursor();
  }

  [[nodiscard]] QString liveRuntimeSummary() const {
    QString summary = QStringLiteral(
               "kit=%1 | lite120=%2 | backend=%3 | scene_has_frame=%4 (%5 fps, %6x%7) | "
               "left_has_frame=%8 (%9 fps, %10x%11) | right_has_frame=%12 (%13 fps, %14x%15) | "
               "left_lraspp=%16 (running=%17, pupil=%18, eye3d=%19) | "
               "right_lraspp=%20 (running=%21, pupil=%22, eye3d=%23)")
        .arg(QString::fromLatin1(etcap::hardwareKitName(activeHardwareKit_)))
        .arg(liteHighFps_ ? 1 : 0)
        .arg(QString::fromLatin1(etcap::captureBackendName(scene_.spec().backend)))
        .arg(sceneSnapshot_.hasFrame ? 1 : 0)
        .arg(sceneSnapshot_.fps, 0, 'f', 1)
        .arg(sceneSnapshot_.width)
        .arg(sceneSnapshot_.height)
        .arg(eyeSnapshot_.hasFrame ? 1 : 0)
        .arg(eyeSnapshot_.fps, 0, 'f', 1)
        .arg(eyeSnapshot_.width)
        .arg(eyeSnapshot_.height)
        .arg(rightEyeSnapshot_.hasFrame ? 1 : 0)
        .arg(rightEyeSnapshot_.fps, 0, 'f', 1)
        .arg(rightEyeSnapshot_.width)
        .arg(rightEyeSnapshot_.height)
        .arg(nearEyeProcessor_.backendName())
        .arg(nearEyeProcessorRunning_ ? 1 : 0)
        .arg(nearEyeResult_.pupilDetected ? 1 : 0)
        .arg(nearEyeResult_.eyeModelValid ? 1 : 0)
        .arg(rightNearEyeProcessor_.backendName())
        .arg(rightNearEyeProcessorRunning_ ? 1 : 0)
        .arg(rightNearEyeResult_.pupilDetected ? 1 : 0)
        .arg(rightNearEyeResult_.eyeModelValid ? 1 : 0);
    if (!sceneSnapshot_.error.empty()) {
      summary += QStringLiteral(" | scene_err=%1").arg(QString::fromStdString(sceneSnapshot_.error));
    }
    if (!eyeSnapshot_.error.empty()) {
      summary += QStringLiteral(" | eye_err=%1").arg(QString::fromStdString(eyeSnapshot_.error));
    }
    if (binocularMode_ && !rightEyeSnapshot_.error.empty()) {
      summary += QStringLiteral(" | right_err=%1").arg(QString::fromStdString(rightEyeSnapshot_.error));
    }
    return summary;
  }

  CameraCapture scene_;
  CameraCapture eye_;
  CameraCapture rightEye_;
  etcap::HardwareKit activeHardwareKit_ = etcap::HardwareKit::ProV1;
  bool liteHighFps_ = false;
  bool hardwareKitPinnedByUser_ = false;
  bool rawRecordingAllowed_ = false;
  bool autoOpenQualityReport_ = false;
  bool recordingRawOnly_ = false;
  std::vector<etcap::ChannelQualityStats> lastRecordingQualityStats_;
  std::vector<etcap::ChannelQualityStats> lastCalibrationQualityStats_;
  std::string lastRecordingKitLabel_;
  std::string lastRecordingBackendLabel_;
  etcap::ApplicationLicenseStatus applicationLicenseStatus_;
  QPointer<QScreen> selectedCalibrationScreen_;
  std::atomic<std::uint64_t> captureStartGeneration_{0};
  std::future<void> masterFirstStartFuture_;
  etcap::RecordingAnalysisWriter analysisWriter_;
  etcap::RecordingAnalysisWriter rightAnalysisWriter_;
  // Declared before the processors so it is destroyed after them; raw-frame
  // callbacks can never outlive their classification destination.
  etcap::EyeChannelClassifierWorker eyeChannelClassifierWorker_;
  etcap::NearEyePreviewProcessor nearEyeProcessor_;
  etcap::NearEyePreviewProcessor rightNearEyeProcessor_;
  etcap::NearEyePreviewResult nearEyeResult_;
  etcap::NearEyePreviewResult rightNearEyeResult_;
  etcap::EyeChannelAssignmentDecider eyeChannelAssignmentDecider_;
  etcap::EyeChannelPupilQualityGate eyeChannelLeftPupilQualityGate_;
  etcap::EyeChannelPupilQualityGate eyeChannelRightPupilQualityGate_;
  etcap::EyeChannelAutoAssignmentSession eyeChannelAutoAssignmentSession_;
  etcap::PupilLabsBinocularPipeline pupilLabsBinocularPipeline_;
  etcap::PupilLabsGazeUpdate latestPupilLabsUpdate_;
  CalibrationTargetWindow calibrationTargetWindow_;
  QPointer<CalibrationPreparationDialog> calibrationPreparationDialog_;
  QString settingsFileForTest_;
  QStringList demoRecordingPaths_;
  QPushButton *recordingConfirmButton_ = nullptr;
  QPushButton *recordingRecalibrateButton_ = nullptr;
  QPushButton *realWorldNextButton_ = nullptr;
  QPushButton *realWorldFinishButton_ = nullptr;
  QPushButton *realWorldCancelButton_ = nullptr;
  CalibrationMode calibrationMode_ = CalibrationMode::Screen;
  std::vector<int> realWorldSamplesPerPoint_;
  std::vector<int> realWorldBinocularPairsPerPoint_;
  int realWorldPointIndex_ = 1;
  int realWorldCompletedPoints_ = 0;
  bool realWorldAwaitingConfirm_ = false;
  bool demoMode_ = false;
  bool demoPlaybackLoaded_ = false;
  QElapsedTimer demoFrameRateWindow_;
  int demoFrameRateWindowCount_ = 0;
  double demoFrameRate_ = 0.0;
  bool active_ = false;
  bool activationWorkStarted_ = false;
  bool nearEyeProcessorRunning_ = false;
  bool rightNearEyeProcessorRunning_ = false;
  bool recording_ = false;
  bool recordingWearerConfirmationPending_ = false;
  bool recordingStartFailureForTest_ = false;
  bool analysisWriterFailed_ = false;
  bool hoverValid_ = false;
  bool saveLocationHovered_ = false;
  bool gazeColorHovered_ = false;
  bool infoFeedbackHovered_ = false;
  bool bannerFeedbackHovered_ = false;
  bool draggingOverlayOpacity_ = false;
  bool draggingEyePreviewSize_ = false;
  bool showGaze_ = true;
  QColor gazeColor_ = etcap::defaultOrganicGazeColor();
  std::function<void(const QColor &)> gazeColorChangedHandler_;
  bool showEyeOverlay_ = true;
  bool showEyePreview_ = true;
  bool developerMode_ = false;
  bool preferredBinocularMode_ = false;
  bool binocularMode_ = false;
  const BinocularMappingMethod binocularMappingMethod_ = kDefaultBinocularMappingMethod;
  bool eyeChannelsSwapped_ = etcap::kLiteDefaultEyeChannelsSwapped;
  bool settingsPersistenceDisabledForTest_ = false;
  bool cameraDevicesInjectedForTest_ = false;
  bool driverDevicesInjectedForTest_ = false;
  bool streamsPausedForDriverInstall_ = false;
  bool driverInstallAwaitingRefresh_ = false;
  bool capturePipelineStarted_ = false;
  bool captureBlockedByDriverMismatch_ = false;
  bool deviceRefreshWasManual_ = false;
  bool driverGuidanceAfterBackgroundScan_ = false;
  bool nearEyeStartupRestartPending_ = false;
  bool driverGuidanceDialogOpen_ = false;
  bool driverGuidanceDialogsSuppressedForTest_ = false;
  bool calibrationStartAllowedForTest_ = false;
  bool eyeChannelClassifierLoadAttempted_ = false;
  bool eyeChannelAutoAssignmentFinished_ = true;
  bool eyeChannelHardwareObservationInitialized_ = false;
  bool eyeChannelHardwareConnected_ = false;
  int overlayOpacity_ = 85;
  int eyePreviewScalePercent_ = 100;
  int recordingConfirmationFontPixelSize_ = -1;
  int recordingConfirmationHorizontalPadding_ = -1;
  int recordingConfirmationBorderRadius_ = -1;
  Action hoveredAction_ = Action::Info;
  Panel panel_ = Panel::None;
  Panel renderedPanel_ = Panel::None;
  Panel pendingPanel_ = Panel::None;
  qreal panelOpacity_ = 0.0;
  qreal panelFadeStartOpacity_ = 0.0;
  qreal panelFadeTargetOpacity_ = 0.0;
  bool panelFading_ = false;
  CalibrationRunState calibrationRunState_ = CalibrationRunState::Idle;
  etcap::CalibrationModel activeCalibrationModel_ = etcap::CalibrationModel::None;
  etcap::ModelComparison calibrationComparison_;
  etcap::SceneCameraIntrinsics activeSceneIntrinsics_;
  etcap::BinocularRigExtrinsics activeBinocularRigExtrinsics_;
  etcap::BinocularGazeModel binocularGazeModel_;
  etcap::CyclopeanQuadraticModel cyclopeanQuadraticModel_;
  etcap::BinocularCxCy2UvModel cxCy2UvModel_;
  etcap::CyclopeanQuadraticLivePrediction cyclopeanQuadraticPrediction_;
  QPointF mappedGazePoint_;
  etcap::OrganicGazeTrail mappedGazeTrail_;
  etcap::OrganicGazeHeatmapCache mappedGazeHeatmapCache_;
  bool mappedGazeTrailObservationValid_ = false;
  QString mappedGazeTrailObservationSource_;
  std::uint32_t mappedGazeTrailObservationLeftSequence_ = 0;
  std::uint32_t mappedGazeTrailObservationRightSequence_ = 0;
  QPointF mappedGazeTrailObservationPoint_;
  bool mappedGazeValid_ = false;
  QString mappedGazeStatus_;
  QString mappedGazeSource_ = QStringLiteral("none");
  etcap::CalibrationTarget calibrationTarget_;
  std::array<int, etcap::kCalibrationPointCount> calibrationSamplesPerPoint_ = {};
  std::array<int, etcap::kCalibrationPointCount> calibrationBinocularPairsPerPoint_ = {};
  std::array<QPointF, etcap::kCalibrationPointCount> calibrationGridPoints_ =
      etcap::CalibrationGrid::screenSixteenPoints();
  std::array<int, etcap::kCalibrationPointCount> calibrationPointOrder_ = {
      1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  std::vector<etcap::NinePointSample> calibrationSamples_;
  std::vector<etcap::BinocularCalibrationSample> binocularCalibrationSamples_;
  int screenPointIndex_ = 0;
  std::uint64_t calibrationTransitionGeneration_ = 0;
  bool calibrationGapActive_ = false;
  bool calibrationJudgingStarted_ = false;
  QTimer refreshTimer_;
  QTimer driverDeviceScanTimer_;
  QElapsedTimer calibrationPointElapsed_;
  QElapsedTimer panelFadeElapsed_;
  QElapsedTimer gazeTrailElapsed_;
  QElapsedTimer recordingElapsed_;
  QElapsedTimer packagingFeedbackElapsed_;
  QElapsedTimer transientNotificationElapsed_;
  QElapsedTimer stickyActionFeedbackElapsed_;
  Snapshot eyeSnapshot_;
  Snapshot rightEyeSnapshot_;
  Snapshot sceneSnapshot_;
  QImage eyePreviewImage_;
  QImage rightEyePreviewImage_;
  QImage scenePreviewImage_;
  uint32_t eyePreviewSequence_ = 0;
  uint32_t rightEyePreviewSequence_ = 0;
  uint32_t scenePreviewSequence_ = 0;
  uint32_t submittedNearEyeSequence_ = std::numeric_limits<uint32_t>::max();
  uint32_t submittedRightNearEyeSequence_ = std::numeric_limits<uint32_t>::max();
  std::array<uint32_t, 2> lastMatchedEyeSequences_ = {
      std::numeric_limits<uint32_t>::max(), std::numeric_limits<uint32_t>::max()};
  struct PendingAnalysisResult {
    etcap::NearEyePreviewResult result;
    etcap::MappedGazeSample gaze;
  };
  uint32_t lastObservedAnalysisSequence_ = std::numeric_limits<uint32_t>::max();
  uint32_t lastObservedRightAnalysisSequence_ = std::numeric_limits<uint32_t>::max();
  uint32_t lastCalibrationEyeSequence_ = std::numeric_limits<uint32_t>::max();
  std::array<uint32_t, 2> lastCalibrationBinocularEyeSequences_ = {
      std::numeric_limits<uint32_t>::max(), std::numeric_limits<uint32_t>::max()};
  uint32_t lastCalibrationSceneSequence_ = std::numeric_limits<uint32_t>::max();
  etcap::ScreenTargetDetectionGate screenTargetDetectionGate_;
  uint32_t calibrationTargetSceneSequence_ = std::numeric_limits<uint32_t>::max();
  QString banner_ = QStringLiteral("设备检测中");
  QString stage_ = QStringLiteral("设备连接中");
  QString cameraState_ = QStringLiteral("设备连接中");
  QString actionFeedback_ = QStringLiteral("正在扫描可用设备");
  QString discoveryFeedback_;
  QString lastLoggedDiscoverySignature_;
  QStringList legacyLibusbBlockingDevices_;
  std::vector<etcap::CameraDriverDeviceInfo> nativeRecoveryCandidates_;
  std::future<etcap::NativeCameraRecoveryResult> nativeRecoveryFuture_;
  QStringList nativeRecoveryTargets_;
  QElapsedTimer nativeRecoveryVerification_;
  QElapsedTimer nativeRecoveryNoticeClock_;
  QString nativeRecoveryNotice_;
  double nativeRecoveryFrameFloor_ = 0.0;
  double nativeRecoveryNextFrameCheck_ = 0.0;
  bool nativeRecoveryConfirming_ = false;
  QString lastLoggedLegacyDriverSignature_;
  bool legacyDriverPromptShown_ = false;
  QString applicationLicenseWarningText_;
  QString transientNotification_;
  QString nearEyeProcessorError_;
  QString rightNearEyeProcessorError_;
  QString analysisWriterError_;
  QString calibrationStatusText_;
  QString eyeChannelAutoAssignmentStatus_ = QStringLiteral("等待左右眼识别");
  QString eyeChannelHardwareFingerprint_;
  QString calibrationGateLogPath_ =
      QDir::temp().filePath(QString::fromLatin1(kCalibrationGateLogFileName));
  QString lastCalibrationGateDiagnostic_;
  QString settingsFeedback_ = QStringLiteral("显示选项和叠加层透明度可实时调整");
  QString sceneCameraKey_;
  QString leftEyeCameraKey_;
  QString rightEyeCameraKey_;
  QString sceneCameraProfileKey_;
  QString leftEyeCameraProfileKey_;
  QString rightEyeCameraProfileKey_;
  QString selectedDriverDeviceKey_;
  QString outputRoot_;
  QString currentSubjectId_;
  bool subjectIdPromptSuppressedForTest_ = false;
  QString recordingPath_;
  std::filesystem::path calibrationSessionDir_;
  bool calibrationRecordingActive_ = false;
  QString packagingFeedback_;
  mutable std::mutex packagingMutex_;
  std::condition_variable packagingCv_;
  std::condition_variable packagingIdleCv_;
  std::deque<PackagingJob> packagingQueue_;
  std::deque<PackagingCompletion> packagingCompleted_;
  bool packagingInFlight_ = false;
  bool packagingStopRequested_ = false;
  std::thread packagingThread_;
  std::future<CameraDeviceRefreshResult> deviceRefreshFuture_;
  std::future<etcap::CameraDriverEnumerationResult> driverScanFuture_;
  std::future<NearEyeProcessorStartupResult> nearEyeStartupFuture_;
  std::vector<std::future<NearEyeProcessorStartupResult>>
      retiredNearEyeStartupFutures_;
  std::uint64_t deviceRefreshGeneration_ = 0;
  std::uint64_t deviceRefreshFutureGeneration_ = 0;
  std::uint64_t driverScanGeneration_ = 0;
  std::uint64_t driverScanFutureGeneration_ = 0;
  std::uint64_t nearEyeStartupGeneration_ = 0;
  double recordingAnalysisStartSteadySeconds_ = 0.0;
  double recordingRightAnalysisStartSteadySeconds_ = 0.0;
  std::deque<PendingAnalysisResult> pendingAnalysisResults_;
  std::deque<PendingAnalysisResult> pendingRightAnalysisResults_;
  std::vector<etcap::CameraDeviceInfo> cameraDevices_;
  QHash<QString, std::vector<etcap::CameraStreamProfile>> cameraProfilesByDeviceKey_;
  std::vector<etcap::CameraDriverDeviceInfo> driverDevices_;
  QSet<QString> driverGuidancePromptedDeviceKeys_;
  std::function<void()> playbackRequestedHandler_;
  std::function<void()> recordingStoppedHandler_;
  bool recordingDisconnectActive_ = false;
  qint64 recordingDisconnectStartMs_ = 0;
  int recordingDisconnectCount_ = 0;
  qint64 recordingTotalDisconnectMs_ = 0;
  QStringList recordingDisconnectIntervals_;
  std::uint64_t droppedFramesForTest_ = 0;
  int driverGuidancePromptCountForTest_ = 0;
};

ExperienceWindow::ExperienceWindow(bool demoMode, QWidget *parent,
                                   const QString &settingsFileForTest,
                                   const QStringList &demoRecordingPaths,
                                   const QDateTime &currentTimeForTest,
                                   std::shared_ptr<etcap::ApplicationLicenseGuard>
                                       licenseGuard)
    : QMainWindow(parent),
      applicationLicenseGuard_(
          licenseGuard != nullptr
              ? std::move(licenseGuard)
              : std::make_shared<etcap::ApplicationLicenseGuard>()) {
  qWarning("launch checkpoint: ExperienceWindow body");
  if (auto *application = qobject_cast<QApplication *>(QApplication::instance())) {
    installApplicationDialogTheme(*application);
  }
  setWindowTitle(QStringLiteral("XDCLAB Eye Tracking"));
  resize(static_cast<int>(kCanvasWidth), static_cast<int>(kCanvasHeight));
  setMinimumSize(640, 390);
  setAcceptDrops(true);

  modeStack_ = new QStackedWidget(this);
  modeStack_->setObjectName(QStringLiteral("experienceModeStack"));
  setCentralWidget(modeStack_);

  const QDateTime initialTime = currentTimeForTest.isValid()
                                    ? currentTimeForTest
                                    : QDateTime::currentDateTimeUtc();
  applicationLicenseStatus_ = applicationLicenseGuard_->evaluate(initialTime);
  applicationLocked_ = applicationLicenseStatus_.locked();
  applicationLicenseWarningText_ =
      etcap::applicationLicenseWarningText(applicationLicenseStatus_);
  if (applicationLocked_) {
    enterApplicationLockedMode(applicationLicenseStatus_);
    return;
  }

  acquisitionPage_ = new AcquisitionPage(
      demoMode, settingsFileForTest, demoRecordingPaths, modeStack_);
  qWarning("launch checkpoint: AcquisitionPage created");

  playbackModePage_ = new PlaybackModePage(
      [this](const QString &path, PlaybackModePage::OpenCompletion completion) {
        if (interceptPlaybackImportForTest_) {
          lastPlaybackImportPathForTest_ = path;
          completion(interceptedPlaybackImportSucceedsForTest_,
                     interceptedPlaybackImportSucceedsForTest_
                         ? QString()
                         : QStringLiteral("测试：录像解析失败"));
          return true;
        }
        return openRecordingImpl(path, true, std::move(completion));
      },
      [this] { leavePlaybackMode(); },
      [this](Action action) {
        leavePlaybackMode();
        if (acquisitionPage_ != nullptr) {
          acquisitionPage_->executeForwardedAction(action);
        }
      },
      modeStack_);
  playbackWindow_ =
      static_cast<PlaybackModePage *>(playbackModePage_)->player();
  if (playbackWindow_ != nullptr && acquisitionPage_ != nullptr) {
    playbackWindow_->setGazeColor(acquisitionPage_->gazeColor());
    acquisitionPage_->setGazeColorChangedHandler(
        [this](const QColor &c) {
          if (playbackWindow_ != nullptr) {
            playbackWindow_->setGazeColor(c);
          }
        });
  }
  qWarning("launch checkpoint: embedded playback created");

  modeStack_->addWidget(acquisitionPage_);
  modeStack_->addWidget(playbackModePage_);
  modeStack_->setCurrentWidget(acquisitionPage_);
  acquisitionPage_->setPlaybackRequestedHandler(
      [this] { (void)enterPlaybackMode(); });
  acquisitionPage_->setRecordingStoppedHandler([this] {
    if (pendingLicenseLockAfterRecording_ && !applicationLocked_) {
      pendingLicenseLockAfterRecording_ = false;
      const etcap::ApplicationLicenseStatus deferred = pendingLicenseLockStatus_;
      QTimer::singleShot(0, this, [this, deferred] {
        if (!applicationLocked_) {
          enterApplicationLockedMode(deferred);
        }
      });
    }
  });
  acquisitionPage_->setApplicationLicenseStatus(applicationLicenseStatus_);
  acquisitionPage_->setApplicationLicenseWarningText(
      applicationLicenseWarningText_);
  acquisitionPage_->activate();

  if (!currentTimeForTest.isValid()) {
    applicationLicenseTimer_ = new QTimer(this);
    applicationLicenseTimer_->setInterval(kApplicationLicensePollIntervalMs);
    applicationLicenseTimer_->setTimerType(Qt::PreciseTimer);
    connect(applicationLicenseTimer_, &QTimer::timeout, this,
            [this] { refreshApplicationLicense(); });
    applicationLicenseTimer_->start();
  }
}

ExperienceWindow::~ExperienceWindow() {
  if (playbackModePage_ != nullptr) {
    static_cast<PlaybackModePage *>(playbackModePage_)->leavePlaybackMode();
  }
  if (acquisitionPage_ != nullptr) {
    acquisitionPage_->deactivate();
  }
}

void ExperienceWindow::refreshApplicationLicense(const QDateTime &currentTime) {
  const QDateTime effectiveTime = currentTime.isValid()
                                      ? currentTime
                                      : QDateTime::currentDateTimeUtc();
  applicationLicenseStatus_ = applicationLicenseGuard_->evaluate(effectiveTime);
  if (applicationLicenseStatus_.locked()) {
    if (acquisitionPage_ != nullptr && acquisitionPage_->isRecordingActive()) {
      pendingLicenseLockAfterRecording_ = true;
      pendingLicenseLockStatus_ = applicationLicenseStatus_;
      applicationLicenseWarningText_ =
          QStringLiteral("软件授权已到期，当前录制完成后将自动锁定，请尽快停止并保存");
      acquisitionPage_->setApplicationLicenseStatus(applicationLicenseStatus_);
      acquisitionPage_->setApplicationLicenseWarningText(applicationLicenseWarningText_);
      return;
    }
    enterApplicationLockedMode(applicationLicenseStatus_);
    return;
  }

  const QString warningText =
      etcap::applicationLicenseWarningText(applicationLicenseStatus_);
  if (acquisitionPage_ != nullptr) {
    acquisitionPage_->setApplicationLicenseStatus(applicationLicenseStatus_);
  }
  if (applicationLicenseWarningText_ == warningText) {
    return;
  }
  applicationLicenseWarningText_ = warningText;
  if (acquisitionPage_ != nullptr) {
    acquisitionPage_->setApplicationLicenseWarningText(warningText);
  }
}

void ExperienceWindow::enterApplicationLockedMode(
    const etcap::ApplicationLicenseStatus &status) {
  applicationLicenseStatus_ = status;
  qWarning().noquote()
      << QStringLiteral("application unavailable: code=%1 reason=%2 diagnostic=%3")
             .arg(etcap::applicationLockErrorCode(status))
             .arg(static_cast<int>(status.reason))
             .arg(status.diagnostic);
  applicationLocked_ = true;
  applicationLicenseWarningText_.clear();
  setAcceptDrops(false);
  if (applicationLicenseTimer_ != nullptr) {
    applicationLicenseTimer_->stop();
  }
  if (playbackModePage_ != nullptr) {
    static_cast<PlaybackModePage *>(playbackModePage_)->leavePlaybackMode();
  }
  if (acquisitionPage_ != nullptr) {
    acquisitionPage_->deactivate();
    acquisitionPage_->setApplicationLicenseWarningText({});
  }
  if (modeStack_ == nullptr) {
    return;
  }
  if (applicationLockedPage_ == nullptr) {
    applicationLockedPage_ = new ApplicationLockedPage(
        applicationLicenseStatus_, [this] { close(); }, modeStack_);
    modeStack_->addWidget(applicationLockedPage_);
  }
  modeStack_->setCurrentWidget(applicationLockedPage_);
  applicationLockedPage_->setFocus(Qt::OtherFocusReason);
  applicationLockedPage_->update();
}

bool ExperienceWindow::confirmLeaveAcquisitionForPlayback(bool openingFile) {
  if (acquisitionPage_ == nullptr || modeStack_ == nullptr ||
      modeStack_->currentWidget() == playbackModePage_) {
    return true;
  }
  const bool recordingActive = acquisitionPage_->isRecordingActive();
  const bool calibrationActive = acquisitionPage_->isCalibrationActive();
  if (!recordingActive && !calibrationActive) {
    return true;
  }
  if (playbackInterruptConfirmResultForTest_ >= 0) {
    return playbackInterruptConfirmResultForTest_ > 0;
  }
  const QString title = QStringLiteral("确认切换到录像回放");
  const QString message = recordingActive
      ? (openingFile
             ? QStringLiteral("当前正在录制眼动数据，打开该 .xdc 录像将立即停止录制。是否停止录制并打开回放？")
             : QStringLiteral("当前正在录制眼动数据，切换至录像回放将立即停止录制。是否停止录制并打开回放？"))
      : (openingFile
             ? QStringLiteral("当前正在进行校准，打开该 .xdc 录像将取消本次校准。是否取消校准并打开回放？")
             : QStringLiteral("当前正在进行校准，切换至录像回放将取消本次校准。是否取消校准并打开回放？"));
  const QString confirmLabel = recordingActive
      ? QStringLiteral("停止并打开回放")
      : QStringLiteral("取消校准并打开回放");
  QMessageBox box(QMessageBox::Question, title, message, QMessageBox::NoButton, this);
  QPushButton *confirmBtn = box.addButton(confirmLabel, QMessageBox::AcceptRole);
  QPushButton *cancelBtn = box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
  box.setDefaultButton(cancelBtn);
  box.setEscapeButton(cancelBtn);
  box.exec();
  return box.clickedButton() == confirmBtn;
}

bool ExperienceWindow::openRecording(const QString &path) {
  if (applicationLocked_) {
    return false;
  }
  if (!confirmLeaveAcquisitionForPlayback(true)) {
    return false;
  }
  if (!enterPlaybackMode()) {
    return false;
  }
  return openRecordingImpl(path, true);
}

void ExperienceWindow::selectHardwareKit(etcap::HardwareKit kit, bool liteHighFps) {
  if (acquisitionPage_ != nullptr) {
    acquisitionPage_->setHardwareKitFromHost(kit, liteHighFps);
  }
}

void ExperienceWindow::setRawRecordingAllowed(bool allowed) {
  if (acquisitionPage_ != nullptr) {
    acquisitionPage_->setRawRecordingAllowedFromHost(allowed);
  }
}

QString ExperienceWindow::liveRuntimeSummary() const {
  if (acquisitionPage_ != nullptr) {
    return acquisitionPage_->runtimeSummaryFromHost();
  }
  return QStringLiteral("locked=%1").arg(applicationLocked_ ? 1 : 0);
}

void ExperienceWindow::promptPreviousCrashFeedback() {
  if (acquisitionPage_ != nullptr && !applicationLocked_) {
    acquisitionPage_->promptPreviousCrashFeedback();
  }
}

etcap::FeedbackBundleResult ExperienceWindow::exportDiagnosticFeedbackToPath(
    const QString &zipPath) {
  if (acquisitionPage_ != nullptr) {
    return acquisitionPage_->exportDiagnosticFeedbackToPath(zipPath);
  }
  etcap::FeedbackBundleRequest req;
  req.outputZipPath = zipPath;
  req.runtimeSummary = liveRuntimeSummary();
  return etcap::AppLogger::instance().createFeedbackBundle(req);
}

void ExperienceWindow::setChannelSnapshotErrorForTest(int role,
                                                       const QString &error) {
  if (acquisitionPage_ != nullptr) {
    acquisitionPage_->setChannelSnapshotErrorForTest(role, error);
  }
}

QString ExperienceWindow::cameraRowErrorTextForTest(int role) const {
  return acquisitionPage_ == nullptr
             ? QString()
             : acquisitionPage_->cameraRowErrorTextForTest(role);
}

bool ExperienceWindow::bannerFeedbackButtonVisibleForTest() const {
  return acquisitionPage_ != nullptr &&
         acquisitionPage_->bannerFeedbackButtonVisibleForTest();
}

QRectF ExperienceWindow::infoFeedbackButtonRectForTest() const {
  return acquisitionPage_ == nullptr
             ? QRectF()
             : acquisitionPage_->infoFeedbackButtonRectForTest();
}

QString ExperienceWindow::actionFeedbackTextForTest() const {
  return acquisitionPage_ == nullptr
             ? QString()
             : acquisitionPage_->actionFeedbackTextForTest();
}

void ExperienceWindow::setSubjectIdForTest(const QString &subjectId) {
  if (acquisitionPage_ != nullptr) {
    acquisitionPage_->setSubjectIdForTest(subjectId);
  }
}

QString ExperienceWindow::subjectIdForTest() const {
  return acquisitionPage_ == nullptr
             ? QString()
             : acquisitionPage_->subjectIdForTest();
}

void ExperienceWindow::suppressSubjectIdPromptForTest(bool suppress) {
  if (acquisitionPage_ != nullptr) {
    acquisitionPage_->suppressSubjectIdPromptForTest(suppress);
  }
}

bool ExperienceWindow::enterPlaybackMode() {
  if (applicationLocked_ || modeStack_ == nullptr ||
      playbackModePage_ == nullptr) {
    return false;
  }
  if (modeStack_->currentWidget() == playbackModePage_) {
    return true;
  }
  if (!confirmLeaveAcquisitionForPlayback(false)) {
    return false;
  }

  if (acquisitionPage_ != nullptr) {
    acquisitionPage_->deactivate();
  }
  auto *page = static_cast<PlaybackModePage *>(playbackModePage_);
  page->prepareForShow(acquisitionPage_ == nullptr
                           ? QString()
                           : acquisitionPage_->recordingOutputRootForPlayback());
  modeStack_->setCurrentWidget(playbackModePage_);
  page->setFocus(Qt::OtherFocusReason);
  page->update();
  return true;
}

void ExperienceWindow::leavePlaybackMode() {
  if (applicationLocked_ || modeStack_ == nullptr ||
      acquisitionPage_ == nullptr ||
      playbackModePage_ == nullptr ||
      modeStack_->currentWidget() != playbackModePage_) {
    return;
  }

  static_cast<PlaybackModePage *>(playbackModePage_)->leavePlaybackMode();
  modeStack_->setCurrentWidget(acquisitionPage_);
  acquisitionPage_->activate();
  acquisitionPage_->setFocus(Qt::OtherFocusReason);
  acquisitionPage_->update();
}

bool ExperienceWindow::openRecordingImpl(
    const QString &path, bool showErrorDialog,
    std::function<void(bool, const QString &)> completion) {
  if (applicationLocked_ || playbackWindow_ == nullptr ||
      playbackModePage_ == nullptr ||
      modeStack_ == nullptr) {
    return false;
  }
  if (modeStack_->currentWidget() != playbackModePage_) {
    if (!enterPlaybackMode()) {
      return false;
    }
  }

  const QPointer<ExperienceWindow> owner(this);
  const bool accepted = playbackWindow_->openRecordingAsync(
      std::filesystem::path(path.toStdWString()),
      [owner, showErrorDialog,
       completion = std::move(completion)](bool ok, const QString &error) {
        if (owner == nullptr || owner->playbackWindow_ == nullptr ||
            owner->playbackModePage_ == nullptr) {
          return;
        }

        if (ok) {
          if (owner->modeStack_ != nullptr &&
              owner->modeStack_->currentWidget() ==
                  owner->playbackModePage_) {
            static_cast<PlaybackModePage *>(owner->playbackModePage_)
                ->showPlayer();
          }
          if (completion) {
            completion(true, QString());
          }
          return;
        }

        if (!error.isEmpty()) {
          qWarning("Unable to open XDC recording: %s", qPrintable(error));
        }
        const QString displayError =
            QStringLiteral("该录像无法打开，请确认文件完整且由 XDCLAB Eye Tracking 生成");
        if (showErrorDialog) {
          QMessageBox::warning(owner, QStringLiteral("无法打开 XDC 录像"),
                               displayError);
        }
        if (completion) {
          completion(false, displayError);
        }
      });
  if (!accepted) {
    if (showErrorDialog) {
      QMessageBox::warning(this, QStringLiteral("无法打开 XDC 录像"),
                           QStringLiteral("正在打开另一段录像，请稍候"));
    }
    return false;
  }

  return true;
}
bool ExperienceWindow::applicationLockedForTest() const noexcept {
  return applicationLocked_;
}

QString ExperienceWindow::applicationLicenseWarningTextForTest() const {
  return applicationLicenseWarningText_;
}

QString ExperienceWindow::applicationLockTitleForTest() const {
  return etcap::applicationLockTitleText(applicationLicenseStatus_);
}

QString ExperienceWindow::applicationLockDescriptionForTest() const {
  return etcap::applicationLockDescriptionText(applicationLicenseStatus_);
}

QString ExperienceWindow::applicationLockDetailForTest() const {
  return etcap::applicationLockDetailText(applicationLicenseStatus_);
}

void ExperienceWindow::refreshApplicationLicenseForTest(
    const QDateTime &currentTime) {
  refreshApplicationLicense(currentTime);
}

bool ExperienceWindow::acquisitionActivationWorkStartedForTest() const {
  return acquisitionPage_ != nullptr &&
         acquisitionPage_->activationWorkStartedForTest();
}

void ExperienceWindow::setRecordingOutputRootForTest(const QString &path) {
  acquisitionPage_->setRecordingOutputRootForTest(path);
}

QString ExperienceWindow::currentPageNameForTest() const {
  if (modeStack_ == nullptr) {
    return QStringLiteral("unknown");
  }
  if (modeStack_->currentWidget() == applicationLockedPage_) {
    return QStringLiteral("locked");
  }
  if (modeStack_->currentWidget() == acquisitionPage_) {
    return QStringLiteral("acquisition");
  }
  if (modeStack_->currentWidget() == playbackModePage_) {
    return QStringLiteral("playback");
  }
  return QStringLiteral("unknown");
}

void ExperienceWindow::openSettingsForTest() {
  acquisitionPage_->openSettingsForTest();
}

void ExperienceWindow::resetPanelAnimationForTest() {
  acquisitionPage_->resetPanelAnimationForTest();
}

bool ExperienceWindow::settingsPanelOpenForTest() const {
  return acquisitionPage_->settingsPanelOpenForTest();
}

void ExperienceWindow::openInfoForTest() {
  acquisitionPage_->openInfoForTest();
}

bool ExperienceWindow::infoPanelOpenForTest() const {
  return acquisitionPage_->infoPanelOpenForTest();
}

QString ExperienceWindow::softwareVersionForTest() const {
  return acquisitionPage_->softwareVersionForTest();
}

QString ExperienceWindow::softwareBuildSummaryForTest() const {
  return softwareBuildSummaryText();
}

QString ExperienceWindow::connectedDeviceSummaryForTest() const {
  return acquisitionPage_ == nullptr ? QString()
                                     : acquisitionPage_->connectedDeviceSummaryText();
}

QString ExperienceWindow::recordingOutputRootForTest() const {
  return acquisitionPage_ == nullptr ? QString()
                                     : acquisitionPage_->recordingOutputRootForPlayback();
}

int ExperienceWindow::eyePreviewScaleForTest() const {
  return acquisitionPage_ == nullptr ? 0 : acquisitionPage_->eyePreviewScaleForTest();
}

void ExperienceWindow::setEyePreviewScaleForTest(int percent) {
  if (acquisitionPage_ != nullptr) {
    acquisitionPage_->setEyePreviewScaleForTest(percent);
  }
}

void ExperienceWindow::setRecordingOutputRootPersistentForTest(const QString &path) {
  if (acquisitionPage_ != nullptr) {
    acquisitionPage_->setRecordingOutputRootPersistentForTest(path);
  }
}

void ExperienceWindow::setPlaybackInterruptConfirmResultForTest(int result) {
  playbackInterruptConfirmResultForTest_ = result;
}

void ExperienceWindow::setRecordingAnomalyForTest(
    std::uint64_t droppedFrames, const QString &writerError) {
  if (acquisitionPage_ != nullptr) {
    acquisitionPage_->setRecordingAnomalyForTest(droppedFrames, writerError);
  }
}

bool ExperienceWindow::calibrationRunningForTest() const {
  return acquisitionPage_ != nullptr && acquisitionPage_->isCalibrationActive();
}

void ExperienceWindow::setCalibrationSessionDirForTest(const QString &path) {
  if (acquisitionPage_ != nullptr) {
    acquisitionPage_->setCalibrationSessionDirForTest(path);
  }
}

void ExperienceWindow::startRecordingForTest() {
  if (acquisitionPage_ != nullptr) {
    acquisitionPage_->startRecordingForTest();
  }
}

int ExperienceWindow::gazeTrailSampleCountForTest() const {
  return acquisitionPage_->gazeTrailSampleCountForTest();
}

std::uint64_t ExperienceWindow::gazeTrailGenerationForTest() const {
  return acquisitionPage_->gazeTrailGenerationForTest();
}

int ExperienceWindow::gazeTrailDurationMsForTest() const {
  return acquisitionPage_->gazeTrailDurationMsForTest();
}

int ExperienceWindow::gazeTrailPeakAlphaForTest() const {
  return acquisitionPage_->gazeTrailPeakAlphaForTest();
}

QColor ExperienceWindow::gazeColorForTest() const {
  return acquisitionPage_->gazeColor();
}

void ExperienceWindow::setGazeColorForTest(const QColor &color) {
  acquisitionPage_->setGazeColor(color, false);
}

QRectF ExperienceWindow::gazeColorSwatchRectForTest(int index) const {
  return acquisitionPage_->gazeColorSwatchRectForTest(index);
}

bool ExperienceWindow::infoModelSelectionVisibleForTest() const {
  return acquisitionPage_->infoModelSelectionVisibleForTest();
}

int ExperienceWindow::infoPanelTopForTest() const {
  return acquisitionPage_->infoPanelTopForTest();
}

int ExperienceWindow::infoPanelHeightForTest() const {
  return acquisitionPage_->infoPanelHeightForTest();
}

QString ExperienceWindow::cameraDriverPostInstallInstructionForTest() const {
  return acquisitionPage_->cameraDriverPostInstallInstructionForTest();
}

QString ExperienceWindow::binocularMappingMethodForTest() const {
  return acquisitionPage_->binocularMappingMethodForTest();
}

void ExperienceWindow::setDeveloperModeForTest(bool enabled) {
  acquisitionPage_->setDeveloperModeForTest(enabled);
}

bool ExperienceWindow::developerModeForTest() const {
  return acquisitionPage_->developerModeForTest();
}

bool ExperienceWindow::deviceActionVisibleForTest() const {
  return acquisitionPage_->deviceActionVisibleForTest();
}

bool ExperienceWindow::devicePanelOpenForTest() const {
  return acquisitionPage_->devicePanelOpenForTest();
}

int ExperienceWindow::devicePanelHeightForTest() const {
  return acquisitionPage_->devicePanelHeightForTest();
}

QString ExperienceWindow::devicePanelTitleForTest() const {
  return acquisitionPage_->devicePanelTitleForTest();
}

int ExperienceWindow::devicePanelSeparatorCountForTest() const {
  return acquisitionPage_->devicePanelSeparatorCountForTest();
}

qreal ExperienceWindow::devicePanelSeparatorWidthForTest() const {
  return acquisitionPage_->devicePanelSeparatorWidthForTest();
}

bool ExperienceWindow::sceneStatusTextVisibleForTest() const {
  return acquisitionPage_->sceneStatusTextVisibleForTest();
}

void ExperienceWindow::openDeviceForTest() {
  acquisitionPage_->openDeviceForTest();
}

void ExperienceWindow::setDriverDevicesForTest(
    std::vector<etcap::CameraDriverDeviceInfo> devices) {
  acquisitionPage_->setDriverDevicesForTest(std::move(devices));
}

void ExperienceWindow::completeNativeDeviceScanForTest(
    std::vector<etcap::CameraDriverDeviceInfo> devices,
    std::vector<etcap::CameraDeviceInfo> visibleCameras) {
  acquisitionPage_->completeNativeDeviceScanForTest(std::move(devices), std::move(visibleCameras));
}

QString ExperienceWindow::completeRecordingPackageForTest(const QString &activePath,
                                                         const QString &finishedPath,
                                                         bool saved) {
  return acquisitionPage_->completeRecordingPackageForTest(activePath, finishedPath, saved);
}

void ExperienceWindow::selectDriverDeviceForTest(const QString &key) {
  acquisitionPage_->selectDriverDeviceForTest(key);
}

bool ExperienceWindow::cameraDriverControlsVisibleForTest() const {
  return acquisitionPage_->cameraDriverControlsVisibleForTest();
}

bool ExperienceWindow::cameraDriverInstallAvailableForTest() const {
  return acquisitionPage_->cameraDriverInstallAvailableForTest();
}

QString ExperienceWindow::cameraDriverStatusForTest() const {
  return acquisitionPage_->cameraDriverStatusForTest();
}

QString ExperienceWindow::cameraDriverDeviceLabelForTest() const {
  return acquisitionPage_->cameraDriverDeviceLabelForTest();
}

QString ExperienceWindow::cameraDriverTargetVersionForTest() const {
  return acquisitionPage_->cameraDriverTargetVersionForTest();
}

QString ExperienceWindow::selectedDriverDeviceKeyForTest() const {
  return acquisitionPage_->selectedDriverDeviceKeyForTest();
}

void ExperienceWindow::suppressCameraDriverGuidanceDialogsForTest(bool suppress) {
  acquisitionPage_->suppressCameraDriverGuidanceDialogsForTest(suppress);
}

bool ExperienceWindow::cameraDriverGuidanceRequiredForTest() const {
  return acquisitionPage_->cameraDriverGuidanceRequiredForTest();
}

void ExperienceWindow::checkCameraDriverGuidanceForTest(bool manualRefresh) {
  acquisitionPage_->checkCameraDriverGuidanceForTest(manualRefresh);
}

int ExperienceWindow::cameraDriverGuidancePromptCountForTest() const {
  return acquisitionPage_->cameraDriverGuidancePromptCountForTest();
}

void ExperienceWindow::setCameraStreamsPausedForDriverInstallForTest(bool paused) {
  acquisitionPage_->setCameraStreamsPausedForDriverInstallForTest(paused);
}

bool ExperienceWindow::cameraStreamsPausedForDriverInstallForTest() const {
  return acquisitionPage_->cameraStreamsPausedForDriverInstallForTest();
}

void ExperienceWindow::setCameraReadinessForTest(bool ready) {
  acquisitionPage_->setCameraReadinessForTest(ready);
}

bool ExperienceWindow::cameraReadinessForTest() const {
  return acquisitionPage_->cameraReadinessForTest();
}

bool ExperienceWindow::reloadDemoPlaybackForTest() {
  return acquisitionPage_->reloadDemoPlaybackForTest();
}

void ExperienceWindow::pauseCameraStreamsForDriverInstallForTest() {
  acquisitionPage_->pauseCameraStreamsForDriverInstallForTest();
}

void ExperienceWindow::setCameraDriverInstallAwaitingRefreshForTest(bool awaitingRefresh) {
  acquisitionPage_->setCameraDriverInstallAwaitingRefreshForTest(awaitingRefresh);
}

bool ExperienceWindow::cameraDriverInstallAwaitingRefreshForTest() const {
  return acquisitionPage_->cameraDriverInstallAwaitingRefreshForTest();
}

void ExperienceWindow::refreshDevicesForTest() {
  acquisitionPage_->refreshDevicesForTest();
}

void ExperienceWindow::setCameraDevicesForTest(std::vector<etcap::CameraDeviceInfo> devices) {
  acquisitionPage_->setCameraDevicesForTest(std::move(devices));
}

void ExperienceWindow::setCameraProfilesForTest(
    const QString &deviceKey, std::vector<etcap::CameraStreamProfile> profiles) {
  acquisitionPage_->setCameraProfilesForTest(deviceKey, std::move(profiles));
}

void ExperienceWindow::selectCameraProfileForTest(
    int role, const QString &deviceKey, const QString &profileKey) {
  acquisitionPage_->selectCameraProfileForTest(role, deviceKey, profileKey);
}

CameraSpec ExperienceWindow::cameraSpecForRoleForTest(int role) const {
  return acquisitionPage_->cameraSpecForRoleForTest(role);
}

QString ExperienceWindow::cameraSelectionSummaryForTest(int role) const {
  return acquisitionPage_->cameraSelectionSummaryForTest(role);
}

QString ExperienceWindow::cameraRowDeviceLabelForTest(int role) const {
  return acquisitionPage_->cameraRowDeviceLabelForTest(role);
}

void ExperienceWindow::setBinocularModeForTest(bool enabled) {
  acquisitionPage_->setBinocularModeForTest(enabled);
}

bool ExperienceWindow::binocularModeForTest() const {
  return acquisitionPage_->binocularModeForTest();
}

bool ExperienceWindow::rightEyeCameraEnabledForTest() const {
  return acquisitionPage_->rightEyeCameraEnabledForTest();
}

void ExperienceWindow::swapEyeChannelsForTest() {
  acquisitionPage_->swapEyeChannelsForTest();
}

bool ExperienceWindow::eyeChannelsSwappedForTest() const {
  return acquisitionPage_->eyeChannelsSwappedForTest();
}

void ExperienceWindow::setPupilLabsBinocularModelForTest(
    const etcap::BinocularGazeModel &model) {
  acquisitionPage_->setPupilLabsBinocularModelForTest(model);
}

void ExperienceWindow::pushPupilLabsObservationForTest(
    const etcap::BinocularEyeObservation &observation) {
  acquisitionPage_->pushPupilLabsObservationForTest(observation);
}

QString ExperienceWindow::pupilLabsUpdateKindForTest() const {
  return acquisitionPage_->pupilLabsUpdateKindForTest();
}

void ExperienceWindow::installCalibrationModelsForTest() {
  acquisitionPage_->installCalibrationModelsForTest();
}

void ExperienceWindow::showDisconnectedBannerForTest() {
  acquisitionPage_->showDisconnectedBannerForTest();
}

void ExperienceWindow::showCompletedMappedGazeForTest(const QPointF &point) {
  acquisitionPage_->showCompletedMappedGazeForTest(point);
}

void ExperienceWindow::restartNearEyeProcessorForTest() {
  acquisitionPage_->restartNearEyeProcessorForTest();
}

void ExperienceWindow::configureBinocularMappingArtifactsForTest(
    bool geometryValid, bool cyclopeanValid) {
  acquisitionPage_->configureBinocularMappingArtifactsForTest(
      geometryValid, cyclopeanValid);
}

bool ExperienceWindow::hasAnyCalibrationArtifactForTest() const {
  return acquisitionPage_->hasAnyCalibrationArtifactForTest();
}

void ExperienceWindow::showCalibrationEyeModelFreezeFailureForTest() {
  acquisitionPage_->showCalibrationEyeModelFreezeFailureForTest();
}

void ExperienceWindow::setEyeModelSlipWarningForTest(
    bool leftWarning, bool rightWarning, double candidateOffsetMm,
    double maxCompensationMm) {
  acquisitionPage_->setEyeModelSlipWarningForTest(
      leftWarning, rightWarning, candidateOffsetMm, maxCompensationMm);
}

bool ExperienceWindow::recordingForTest() const {
  return acquisitionPage_->recordingForTest();
}

QRectF ExperienceWindow::recordingDurationRectForTest() const {
  return acquisitionPage_->recordingDurationRectForTest();
}

QRectF ExperienceWindow::recordingStopTooltipRectForTest() const {
  return acquisitionPage_->recordingStopTooltipRectForTest();
}

QRectF ExperienceWindow::diagnosticsRectForTest() const {
  return acquisitionPage_->diagnosticsRectForTest();
}

QString ExperienceWindow::diagnosticsTextForTest() const {
  return acquisitionPage_->diagnosticsTextForTest();
}

QRectF ExperienceWindow::notificationBarRectForTest() const {
  return acquisitionPage_->notificationBarRectForTest();
}

QString ExperienceWindow::recordingDurationFontFamilyForTest() const {
  return acquisitionPage_->recordingDurationFontFamilyForTest();
}

int ExperienceWindow::recordingDurationFontPixelSizeForTest() const {
  return acquisitionPage_->recordingDurationFontPixelSizeForTest();
}

QString ExperienceWindow::recordingDurationTextColorForTest() const {
  return acquisitionPage_->recordingDurationTextColorForTest();
}

bool ExperienceWindow::recordingWearerConfirmationVisibleForTest() const {
  return acquisitionPage_->recordingWearerConfirmationVisibleForTest();
}

QString ExperienceWindow::recordingWearerConfirmationTextForTest() const {
  return acquisitionPage_->recordingWearerConfirmationTextForTest();
}

QString ExperienceWindow::statusNotificationTextForTest() const {
  return acquisitionPage_->statusNotificationTextForTest();
}

void ExperienceWindow::failNextRecordingStartForTest() {
  acquisitionPage_->failNextRecordingStartForTest();
}

void ExperienceWindow::invalidateQuadraticModelForTest() {
  acquisitionPage_->invalidateQuadraticModelForTest();
}

void ExperienceWindow::showCalibrationFailureForTest() {
  acquisitionPage_->showCalibrationFailureForTest();
}

QString ExperienceWindow::activeCalibrationModelForTest() const {
  return acquisitionPage_->activeCalibrationModelForTest();
}

QString ExperienceWindow::calibrationDiagnosticsForTest() const {
  return acquisitionPage_->calibrationDiagnosticsForTest();
}

QString ExperienceWindow::calibrationStageForTest() const {
  return acquisitionPage_->calibrationStageForTest();
}

QString ExperienceWindow::calibrationCollectionStatusForTest() const {
  return acquisitionPage_->calibrationCollectionStatusForTest();
}

void ExperienceWindow::setCalibrationGateLogPathForTest(const QString &path) {
  acquisitionPage_->setCalibrationGateLogPathForTest(path);
}

void ExperienceWindow::updateCalibrationGateStatusForTest(
    int pointIndex, int samplesForPoint, const QString &detail) {
  acquisitionPage_->updateCalibrationGateStatusForTest(pointIndex, samplesForPoint,
                                                       detail);
}

void ExperienceWindow::setDisplaySettingForTest(int settingIndex, bool enabled) {
  acquisitionPage_->setDisplaySettingForTest(settingIndex, enabled);
}

bool ExperienceWindow::displaySettingForTest(int settingIndex) const {
  return acquisitionPage_->displaySettingForTest(settingIndex);
}

void ExperienceWindow::setOverlayOpacityForTest(int opacity) {
  acquisitionPage_->setOverlayOpacityForTest(opacity);
}

int ExperienceWindow::overlayOpacityForTest() const {
  return acquisitionPage_->overlayOpacityForTest();
}

QString ExperienceWindow::eyeImageSizeSettingLabelForTest() const {
  return acquisitionPage_->eyeImageSizeSettingLabelForTest();
}

QString ExperienceWindow::nearEyeDetectionOpacitySettingLabelForTest() const {
  return acquisitionPage_->nearEyeDetectionOpacitySettingLabelForTest();
}

QRectF ExperienceWindow::saveLocationLabelRectForTest() const {
  return acquisitionPage_->saveLocationLabelRectForTest();
}

QRectF ExperienceWindow::saveLocationAddressRectForTest() const {
  return acquisitionPage_->saveLocationAddressRectForTest();
}

bool ExperienceWindow::saveLocationHoveredForTest() const {
  return acquisitionPage_->saveLocationHoveredForTest();
}

QString ExperienceWindow::saveLocationAddressColorForTest() const {
  return acquisitionPage_->saveLocationAddressColorForTest();
}

bool ExperienceWindow::interactiveCursorIsPointingForTest() const {
  return acquisitionPage_->interactiveCursorIsPointingForTest();
}

void ExperienceWindow::moveAcquisitionPointerForTest(const QPointF &point) {
  acquisitionPage_->movePointerForTest(point);
}

void ExperienceWindow::clickAcquisitionAtForTest(const QPointF &point) {
  acquisitionPage_->clickAtForTest(point);
}

void ExperienceWindow::dragAcquisitionPointerForTest(const QPointF &from, const QPointF &to) {
  acquisitionPage_->dragPointerForTest(from, to);
}

bool ExperienceWindow::calibrationOverlayOpenForTest() const {
  return acquisitionPage_->calibrationOverlayOpenForTest();
}

bool ExperienceWindow::calibrationAnimationReadyForTest() const {
  return acquisitionPage_->calibrationAnimationReadyForTest();
}

void ExperienceWindow::showScreenCalibrationPhaseForTest() {
  acquisitionPage_->showScreenCalibrationPhaseForTest();
}

QString ExperienceWindow::calibrationInstructionForTest() const {
  return acquisitionPage_->calibrationInstructionForTest();
}

void ExperienceWindow::startCalibrationFromPreparationForTest() {
  acquisitionPage_->startCalibrationFromPreparationForTest();
}

bool ExperienceWindow::calibrationTargetFullScreenForTest() const {
  return acquisitionPage_->calibrationTargetFullScreenForTest();
}

void ExperienceWindow::cancelCalibrationForTest() {
  acquisitionPage_->cancelCalibrationForTest();
}

void ExperienceWindow::closeCalibrationPreparationForTest() {
  acquisitionPage_->closeCalibrationPreparationForTest();
}

bool ExperienceWindow::openRecordingForTest(const QString &path) {
  enterPlaybackMode();
  return openRecordingImpl(path, false);
}

bool ExperienceWindow::playbackWindowVisibleForTest() const {
  const auto *page =
      static_cast<const PlaybackModePage *>(playbackModePage_);
  return modeStack_ != nullptr &&
         modeStack_->currentWidget() == playbackModePage_ &&
         page != nullptr && page->playerVisibleForTest();
}

void ExperienceWindow::closePlaybackForTest() {
  leavePlaybackMode();
}

bool ExperienceWindow::playbackImportWindowVisibleForTest() const {
  const auto *page =
      static_cast<const PlaybackModePage *>(playbackModePage_);
  return modeStack_ != nullptr &&
         modeStack_->currentWidget() == playbackModePage_ &&
         page != nullptr && page->importViewVisibleForTest();
}

QString ExperienceWindow::playbackImportInstructionForTest() const {
  const auto *page =
      static_cast<const PlaybackModePage *>(playbackModePage_);
  return page == nullptr ? QString() : page->instructionTextForTest();
}

QString ExperienceWindow::playbackImportInitialDirectoryForTest() const {
  const auto *page =
      static_cast<const PlaybackModePage *>(playbackModePage_);
  return page == nullptr ? QString() : page->initialDirectoryForTest();
}

void ExperienceWindow::interceptPlaybackImportForTest(bool intercept,
                                                      bool succeeds) {
  interceptPlaybackImportForTest_ = intercept;
  interceptedPlaybackImportSucceedsForTest_ = succeeds;
  if (!intercept) {
    lastPlaybackImportPathForTest_.clear();
  }
}

bool ExperienceWindow::dropPlaybackPathForTest(const QString &path) {
  auto *page = static_cast<PlaybackModePage *>(playbackModePage_);
  return page != nullptr && page->dropLocalFileForTest(path);
}

QString ExperienceWindow::lastPlaybackImportPathForTest() const {
  return lastPlaybackImportPathForTest_;
}

QString ExperienceWindow::playbackExitIconNameForTest() const {
  const auto *page =
      static_cast<const PlaybackModePage *>(playbackModePage_);
  return page == nullptr ? QString() : page->exitIconNameForTest();
}

QRectF ExperienceWindow::playbackImportContentBoundsForTest() const {
  const auto *page =
      static_cast<const PlaybackModePage *>(playbackModePage_);
  return page == nullptr ? QRectF() : page->importContentBoundsForTest();
}

int ExperienceWindow::playbackToolbarActionCountForTest() const {
  const auto *page =
      static_cast<const PlaybackModePage *>(playbackModePage_);
  return page == nullptr ? 0 : page->toolbarActionCountForTest();
}

QString ExperienceWindow::playbackToolbarIconNameForTest(int index) const {
  const auto *page =
      static_cast<const PlaybackModePage *>(playbackModePage_);
  return page == nullptr ? QString() : page->toolbarIconNameForTest(index);
}

bool ExperienceWindow::playbackToolbarActionHoveredForTest(int index) const {
  const auto *page =
      static_cast<const PlaybackModePage *>(playbackModePage_);
  return page != nullptr && page->toolbarActionHoveredForTest(index);
}

void ExperienceWindow::movePlaybackPointerForTest(const QPointF &point) {
  auto *page = static_cast<PlaybackModePage *>(playbackModePage_);
  if (page != nullptr) {
    page->movePointerForTest(point);
  }
}

void ExperienceWindow::clickPlaybackAtForTest(const QPointF &point) {
  auto *page = static_cast<PlaybackModePage *>(playbackModePage_);
  if (page != nullptr) {
    page->clickAtForTest(point);
  }
}

void ExperienceWindow::closePlaybackImportForTest() {
  leavePlaybackMode();
}
void ExperienceWindow::changeEvent(QEvent *event) {
  QMainWindow::changeEvent(event);
  if (event->type() == QEvent::WindowStateChange) {
    applyDarkRedWindowChrome(this);
  }
}

void ExperienceWindow::closeEvent(QCloseEvent *event) {
  if (playbackModePage_ != nullptr) {
    static_cast<PlaybackModePage *>(playbackModePage_)->leavePlaybackMode();
  }
  if (acquisitionPage_ != nullptr) {
    acquisitionPage_->deactivate();
  }
  event->accept();
}

void ExperienceWindow::dragEnterEvent(QDragEnterEvent *event) {
  if (applicationLocked_) {
    event->ignore();
    return;
  }
  if (!singleLocalXdcPath(event->mimeData()).isEmpty()) {
    event->acceptProposedAction();
    return;
  }
  event->ignore();
}

void ExperienceWindow::dropEvent(QDropEvent *event) {
  if (applicationLocked_) {
    event->ignore();
    return;
  }
  const QString path = singleLocalXdcPath(event->mimeData());
  if (path.isEmpty()) {
    event->ignore();
    return;
  }
  if (openRecording(path)) {
    event->acceptProposedAction();
  } else {
    event->ignore();
  }
}

void ExperienceWindow::showEvent(QShowEvent *event) {
  QMainWindow::showEvent(event);
  applyDarkRedWindowChrome(this);
  if (applicationLocked_ || acquisitionPage_ == nullptr) {
    return;
  }
  QTimer::singleShot(0, acquisitionPage_, [this] {
    if (acquisitionPage_ != nullptr && !applicationLocked_) {
      acquisitionPage_->prewarmCalibrationPreparation();
    }
  });
}
