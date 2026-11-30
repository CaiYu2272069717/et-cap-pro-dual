#include "experience_window.h"
#include "application_license.h"
#include "async_recorder.hpp"
#include "calibration_preparation_dialog.h"
#include "camera_capture.h"
#include "camera_selection_policy.h"
#include "near_eye_preview_processor.h"
#include "pupil_labs_binocular_pipeline.h"
#include "recording_playback_data.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QTimer>
#include <QtCore/QThread>
#include <QtCore/QFileInfo>
#include <QtCore/QDir>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSettings>
#include <QtCore/QTemporaryDir>
#include <QtGui/QFontDatabase>
#include <QtGui/QImage>
#include <QtGui/QPainter>
#include <QtGui/QPixmap>
#include <QtGui/QScreen>
#include <QtQuick/QQuickItem>
#include <QtQuickWidgets/QQuickWidget>
#include <QtWidgets/QApplication>
#include <QtWidgets/QLabel>
#include <QtWidgets/QPushButton>

#include <array>
#include <limits>
#include <memory>

namespace {

cv::Vec3d normalizedTestVector(const cv::Vec3d &value) {
  return value * (1.0 / cv::norm(value));
}

etcap::BinocularEyeObservation pupilLabsObservationForTest(
    int eyeId, std::int64_t sequence, double timestampSeconds, double confidence) {
  const cv::Vec3d target(0.0, 0.0, 500.0);
  const cv::Vec3d eyeCenter =
      eyeId == 0 ? cv::Vec3d(20.0, 15.0, -20.0) : cv::Vec3d(-40.0, 15.0, -20.0);
  etcap::BinocularEyeObservation observation;
  observation.valid = true;
  observation.eyeId = eyeId;
  observation.sequence = sequence;
  observation.timestampSeconds = timestampSeconds;
  observation.confidence = confidence;
  observation.sphereCenter = cv::Vec3d(0.0, 0.0, 35.0);
  observation.circleNormal = normalizedTestVector(target - eyeCenter);
  return observation;
}

etcap::BinocularGazeModel pupilLabsModelForTest() {
  etcap::BinocularGazeModel model;
  model.valid = true;
  model.status = "ok";
  model.eyeCameraToScene0 = cv::Matx44d::eye();
  model.eyeCameraToScene1 = cv::Matx44d::eye();
  model.eyeCameraToScene0(0, 3) = 20.0;
  model.eyeCameraToScene0(1, 3) = 15.0;
  model.eyeCameraToScene0(2, 3) = -55.0;
  model.eyeCameraToScene1(0, 3) = -40.0;
  model.eyeCameraToScene1(1, 3) = 15.0;
  model.eyeCameraToScene1(2, 3) = -55.0;
  return model;
}

bool containsRedGazeMarkerPixel(const QPixmap &capture,
                                const QRectF &logicalArea) {
  if (capture.isNull()) {
    return false;
  }
  const QImage image = capture.toImage();
  const qreal devicePixelRatio = capture.devicePixelRatio();
  const QRect pixelArea(
      qFloor(logicalArea.left() * devicePixelRatio),
      qFloor(logicalArea.top() * devicePixelRatio),
      qCeil(logicalArea.width() * devicePixelRatio),
      qCeil(logicalArea.height() * devicePixelRatio));
  const QRect bounded = pixelArea.intersected(image.rect());
  for (int y = bounded.top(); y <= bounded.bottom(); ++y) {
    for (int x = bounded.left(); x <= bounded.right(); ++x) {
      const QColor pixel = image.pixelColor(x, y);
      if (pixel.red() > 200 && pixel.green() < 120 && pixel.blue() < 130 &&
          pixel.red() > pixel.green() + 100 &&
          pixel.red() > pixel.blue() + 100) {
        return true;
      }
    }
  }
  return false;
}

bool containsNeutralErrorGlyphPixel(const QPixmap &capture,
                                    const QRectF &logicalArea) {
  if (capture.isNull()) {
    return false;
  }
  const QImage image = capture.toImage();
  const qreal devicePixelRatio = capture.devicePixelRatio();
  const QRect pixelArea(
      qFloor(logicalArea.left() * devicePixelRatio),
      qFloor(logicalArea.top() * devicePixelRatio),
      qCeil(logicalArea.width() * devicePixelRatio),
      qCeil(logicalArea.height() * devicePixelRatio));
  const QRect bounded = pixelArea.intersected(image.rect());
  for (int y = bounded.top(); y <= bounded.bottom(); ++y) {
    for (int x = bounded.left(); x <= bounded.right(); ++x) {
      const QColor pixel = image.pixelColor(x, y);
      const int maximum = std::max({pixel.red(), pixel.green(), pixel.blue()});
      const int minimum = std::min({pixel.red(), pixel.green(), pixel.blue()});
      if (pixel.lightness() >= 95 && pixel.lightness() <= 180 &&
          maximum - minimum <= 12) {
        return true;
      }
    }
  }
  return false;
}

bool containsLowOpacityRedTrailPixel(const QPixmap &capture,
                                     const QRectF &logicalArea) {
  if (capture.isNull()) {
    return false;
  }
  const QImage image = capture.toImage();
  const qreal devicePixelRatio = capture.devicePixelRatio();
  const QRect pixelArea(
      qFloor(logicalArea.left() * devicePixelRatio),
      qFloor(logicalArea.top() * devicePixelRatio),
      qCeil(logicalArea.width() * devicePixelRatio),
      qCeil(logicalArea.height() * devicePixelRatio));
  const QRect bounded = pixelArea.intersected(image.rect());
  for (int y = bounded.top(); y <= bounded.bottom(); ++y) {
    for (int x = bounded.left(); x <= bounded.right(); ++x) {
      const QColor pixel = image.pixelColor(x, y);
      if (pixel.red() >= 55 && pixel.red() <= 190 &&
          pixel.red() > pixel.green() + 35 &&
          pixel.red() > pixel.blue() + 35) {
        return true;
      }
    }
  }
  return false;
}

const QByteArray kWindowTestLicenseSignature(384, 'W');

QDateTime windowTestLicenseExpiryUtc() {
  return QDateTime::fromString(QStringLiteral("2026-12-31T16:00:00Z"),
                               Qt::ISODate);
}

QByteArray windowTestLicenseDocument() {
  QJsonObject object;
  object.insert(QStringLiteral("schema"), 1);
  object.insert(QStringLiteral("product"),
                QStringLiteral("XDCLAB Eye Tracking Lite"));
  object.insert(QStringLiteral("license_id"),
                QStringLiteral("WINDOW-TEST-001"));
  object.insert(QStringLiteral("customer"), QStringLiteral("窗口测试"));
  object.insert(QStringLiteral("issued_at_utc"),
                QStringLiteral("2026-01-01T00:00:00Z"));
  object.insert(QStringLiteral("not_before_utc"),
                QStringLiteral("2026-01-01T00:00:00Z"));
  object.insert(QStringLiteral("expires_at_utc"),
                QStringLiteral("2026-12-31T16:00:00Z"));
  object.insert(QStringLiteral("machine_code"), QString());
  object.insert(QStringLiteral("signature"),
                QString::fromLatin1(kWindowTestLicenseSignature.toBase64()));
  return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

std::shared_ptr<etcap::ApplicationLicenseGuard> windowTestLicenseGuard(
    const QString &statePath) {
  etcap::ApplicationLicenseConfiguration config;
  config.licenseFilePath = QStringLiteral("window-test-license.json");
  config.clockStateFilePath = statePath;
  config.localMachineCodeOverride =
      QStringLiteral("AAAA-BBBB-CCCC-DDDD-EEEE-FFFF");
  config.protectClockState = false;
  config.mirrorClockStateInRegistry = false;
  config.licenseDocumentOverrideForTest = windowTestLicenseDocument();
  config.signatureVerifierForTest =
      [](const QByteArray &payload, const QByteArray &signature) {
        return payload.startsWith("XDCLAB-OFFLINE-LICENSE-V1\n") &&
               signature == kWindowTestLicenseSignature;
      };
  return std::make_shared<etcap::ApplicationLicenseGuard>(std::move(config));
}

} // namespace

int main(int argc, char **argv) {
  if (!etcap::recordingMappingRequired(false, false) ||
      etcap::recordingMappingRequired(false, true) ||
      etcap::recordingMappingRequired(true, false)) {
    return 244;
  }
  if (!etcap::periodicDriverScanAllowed(true, false, false) ||
      etcap::periodicDriverScanAllowed(false, false, false) ||
      etcap::periodicDriverScanAllowed(true, true, false) ||
      etcap::periodicDriverScanAllowed(true, false, true)) {
    return 254;
  }
  etcap::PlaybackTrackingSample demoTracking;
  demoTracking.valid = true;
  demoTracking.eyeSequence = 42;
  demoTracking.eyeSteadySeconds = 1.25;
  demoTracking.pupilDetected = true;
  demoTracking.pupilValid = true;
  demoTracking.pupilRoi = QRect(5, 6, 20, 18);
  demoTracking.pupilEllipse = {true, 15.0, 14.0, 6.0, 4.0, 0.25};
  demoTracking.eyeModelValid = true;
  demoTracking.eyeModel.valid = true;
  demoTracking.eyeModel.projectedSphere.valid = true;
  QImage demoEyeImage(64, 48, QImage::Format_RGB32);
  demoEyeImage.fill(Qt::black);
  const etcap::NearEyePreviewResult demoPreview =
      etcap::demoNearEyePreviewResult(demoTracking, demoEyeImage);
  if (!demoPreview.frame.hasFrame || demoPreview.frame.sequence != 42 ||
      demoPreview.frame.steadySeconds != 1.25 ||
      demoPreview.orientedFrame.size() != demoEyeImage.size() ||
      !demoPreview.pupilDetected || !demoPreview.pupil.valid ||
      demoPreview.pupilRoi != demoTracking.pupilRoi ||
      !demoPreview.eyeModelValid ||
      !demoPreview.eyeModel.projectedSphere.valid) {
    return 247;
  }


  etcap::NearEyePreviewResult incompleteBinocularResult;
  if (etcap::pupilLabsBinocularResultReady(true, incompleteBinocularResult, 0)) {
    return 76;
  }
  incompleteBinocularResult.frame.hasFrame = true;
  incompleteBinocularResult.frame.steadySeconds =
      std::numeric_limits<double>::quiet_NaN();
  if (etcap::pupilLabsBinocularResultReady(true, incompleteBinocularResult, 0)) {
    return 77;
  }
  incompleteBinocularResult.frame.steadySeconds = 1.0;
  if (!etcap::pupilLabsBinocularResultReady(true, incompleteBinocularResult, 0) ||
      etcap::pupilLabsBinocularResultReady(false, incompleteBinocularResult, 0) ||
      etcap::pupilLabsBinocularResultReady(true, incompleteBinocularResult, 2)) {
    return 78;
  }

  etcap::PupilLabsBinocularPipeline laggedPipeline;
  laggedPipeline.setModel(pupilLabsModelForTest());
  if (!laggedPipeline.push(pupilLabsObservationForTest(0, 90, 9.000, 0.9)).empty()) {
    return 79;
  }
  const auto pairedUpdates =
      laggedPipeline.push(pupilLabsObservationForTest(1, 91, 9.002, 0.9));
  if (pairedUpdates.size() != 1 ||
      pairedUpdates.front().kind != etcap::PupilLabsGazeUpdateKind::Binocular) {
    return 80;
  }
  etcap::NearEyePreviewFrame pairedLeftFrame;
  pairedLeftFrame.hasFrame = true;
  pairedLeftFrame.sequence = 91;
  pairedLeftFrame.steadySeconds = 9.002;
  etcap::PupilLabsGazeUpdate rejectedButSynchronizedPair = pairedUpdates.front();
  rejectedButSynchronizedPair.kind = etcap::PupilLabsGazeUpdateKind::Rejected;
  if (!etcap::binocularObservationPairMatchesLeftFrame(
          rejectedButSynchronizedPair, pairedLeftFrame) ||
      etcap::pupilLabsBinocularUpdateMatchesLeftFrame(
          rejectedButSynchronizedPair, pairedLeftFrame)) {
    return 92;
  }
  if (!etcap::pupilLabsBinocularUpdateMatchesLeftFrame(
          pairedUpdates.front(), pairedLeftFrame)) {
    return 81;
  }
  if (!laggedPipeline.push(pupilLabsObservationForTest(1, 92, 9.004, 0.9)).empty()) {
    return 82;
  }
  etcap::NearEyePreviewFrame newerLeftFrame = pairedLeftFrame;
  newerLeftFrame.sequence = 92;
  newerLeftFrame.steadySeconds = 9.004;
  if (etcap::pupilLabsBinocularUpdateMatchesLeftFrame(
          pairedUpdates.front(), newerLeftFrame)) {
    return 83;
  }
  pairedLeftFrame.steadySeconds = 9.003;
  if (etcap::pupilLabsBinocularUpdateMatchesLeftFrame(
          pairedUpdates.front(), pairedLeftFrame)) {
    return 84;
  }

  const CameraSpec scene = scene1080pCameraSpec();
  if (scene.product != "USB Camera" || scene.vid != 0x10BB || scene.pid != 0x2B08 ||
      scene.width != 1920 || scene.height != 1080 || scene.actualFps != 30) {
    return 60;
  }
  const CameraSpec leftEye = leftEyeCameraSpec();
  const CameraSpec rightEye = rightEyeCameraSpec();
  const auto isLiteEye30Fps = [](const CameraSpec &spec) {
    return spec.product == "USB 2.0 Camera" && spec.vid == 0x0C45 && spec.pid == 0x6366 &&
           spec.width == 640 && spec.height == 480 && spec.descriptorFps == 30 &&
           spec.actualFps == 30 && !spec.overrideInterval;
  };
  if (!isLiteEye30Fps(leftEye) || !leftEye.rotate180 || leftEye.matchIndex != 1 ||
      !isLiteEye30Fps(rightEye) || rightEye.rotate180 || rightEye.matchIndex != 0) {
    return 61;
  }
  if (QString::fromLatin1(etcap::kLitePupilDetectorOnnxFileName) !=
      QStringLiteral("xdc_lite_lraspp.onnx")) {
    return 62;
  }
  etcap::NearEyePreviewProcessor unloadedProcessor;
  if (etcap::kLiteYoloRequiresGpu ||
      unloadedProcessor.backendName() != QStringLiteral("not_loaded")) {
    return 66;
  }
  QTemporaryDir settingsDirectory;
  if (!settingsDirectory.isValid()) {
    return 63;
  }
  QApplication app(argc, argv);
  const QString settingsFile = settingsDirectory.filePath(QStringLiteral("CAP.ini"));
  const QDateTime functionalTestTime =
      windowTestLicenseExpiryUtc().addDays(-60);
  const auto licenseGuard = windowTestLicenseGuard(
      settingsDirectory.filePath(QStringLiteral("license-clock.json")));
  const QString galleryDirectory =
      qEnvironmentVariable("ETCAP_UI_GALLERY_DIR").trimmed();
  const QString galleryRecordingPath =
      qEnvironmentVariable("ETCAP_UI_GALLERY_RECORDING_PATH").trimmed();

  // Production applies a 24 px QWidget font globally. Interactive overlays
  // must explicitly opt into their design-scale font instead of inheriting it.
  app.setStyleSheet(QStringLiteral("QWidget { font-size: 24px; }"));
  const QString fontPath = QApplication::applicationDirPath() + QStringLiteral("/NotoSansCJKsc-Regular.otf");
  if (!QFileInfo::exists(fontPath)) {
    return 1;
  }
  const int fontId = QFontDatabase::addApplicationFont(fontPath);
  if (fontId < 0 || QFontDatabase::applicationFontFamilies(fontId).isEmpty()) {
    return 2;
  }

  {
    ExperienceWindow lockedWindow(
        true, nullptr, settingsFile, {},
        windowTestLicenseExpiryUtc(),
        windowTestLicenseGuard(settingsDirectory.filePath(
            QStringLiteral("expired-license-clock.json"))));
    lockedWindow.show();
    app.processEvents();

    auto *lockedPage = lockedWindow.findChild<QWidget *>(
        QStringLiteral("applicationLockedPage"));
    auto *acquisitionBackend = lockedWindow.findChild<QWidget *>(
        QStringLiteral("acquisitionPage"));
    auto *playbackBackend = lockedWindow.findChild<QWidget *>(
        QStringLiteral("embeddedRecordingPlayback"));
    auto *exitButton = lockedWindow.findChild<QPushButton *>(
        QStringLiteral("applicationLicenseExitButton"));
    if (!lockedWindow.applicationLockedForTest() ||
        lockedWindow.currentPageNameForTest() != QStringLiteral("locked") ||
        lockedWindow.acquisitionActivationWorkStartedForTest() ||
        !lockedWindow.applicationLicenseWarningTextForTest().isEmpty() ||
        lockedWindow.acceptDrops() || lockedPage == nullptr ||
        acquisitionBackend != nullptr || playbackBackend != nullptr ||
        exitButton == nullptr || !exitButton->isVisible() ||
        exitButton->text() != QStringLiteral("退出软件")) {
      return 310;
    }
    if (lockedWindow.applicationLockTitleForTest() !=
            QStringLiteral("软件出现错误") ||
        !lockedWindow.applicationLockDescriptionForTest().contains(
            QStringLiteral("联系 XDCLAB")) ||
        lockedWindow.applicationLockDetailForTest() !=
            QStringLiteral("错误代码：XD-1004") ||
        lockedPage->accessibleName() !=
            lockedWindow.applicationLockTitleForTest() ||
        lockedPage->accessibleDescription() !=
            lockedWindow.applicationLockDescriptionForTest()) {
      return 311;
    }
    const QString visibleErrorText =
        lockedWindow.applicationLockTitleForTest() +
        lockedWindow.applicationLockDescriptionForTest() +
        lockedWindow.applicationLockDetailForTest();
    for (const QString &forbidden :
         {QStringLiteral("授权"), QStringLiteral("许可证"),
          QStringLiteral("到期"), QStringLiteral("过期"),
          QStringLiteral("机器码"), QStringLiteral("系统时间")}) {
      if (visibleErrorText.contains(forbidden)) {
        return 318;
      }
    }
    if (lockedWindow.openRecordingForTest(settingsFile)) {
      return 312;
    }
    const QPixmap lockedCapture = lockedWindow.grab();
    const QRectF errorGlyphArea(542, 188, 70, 92);
    if (lockedCapture.isNull() ||
        !containsNeutralErrorGlyphPixel(lockedCapture, errorGlyphArea) ||
        containsRedGazeMarkerPixel(lockedCapture, errorGlyphArea)) {
      return 313;
    }
    if (!galleryDirectory.isEmpty()) {
      QDir().mkpath(galleryDirectory);
      if (!lockedCapture.save(
              QDir(galleryDirectory).filePath(
                  QStringLiteral("00_application_error.png")))) {
        return 314;
      }
    }
    lockedWindow.close();
    app.processEvents();
  }

  etcap::NearEyePreviewProcessor leftGpuProcessor;
  etcap::NearEyePreviewProcessor rightGpuProcessor;
  QString leftGpuError;
  QString rightGpuError;
  const bool leftGpuStarted = leftGpuProcessor.start(etcap::EyeCameraRole::Left, &leftGpuError);
  const bool rightGpuStarted = rightGpuProcessor.start(etcap::EyeCameraRole::Right, &rightGpuError);
  const auto supportedBackend = [](const QString &backendName) {
    return backendName.contains(QStringLiteral("DirectML"), Qt::CaseInsensitive) ||
           backendName.contains(QStringLiteral("OpenCV DNN CPU"), Qt::CaseInsensitive);
  };
  const bool dualGpuReady = leftGpuStarted && rightGpuStarted &&
                            supportedBackend(leftGpuProcessor.backendName()) &&
                            supportedBackend(rightGpuProcessor.backendName());
  leftGpuProcessor.stop();
  rightGpuProcessor.stop();
  if (!dualGpuReady) {
    qWarning() << "Lite dual inference startup failed" << leftGpuError << rightGpuError;
    return 69;
  }

  // Older Lite builds persisted the geometry choice.  The customer build no
  // longer exposes model selection and must ignore that stale preference.
  {
    QSettings legacySettings(settingsFile, QSettings::IniFormat);
    legacySettings.setValue(QStringLiteral("mapping/binocularMethod"),
                            QStringLiteral("pupil_labs_geometry"));
    legacySettings.sync();
  }

  const QStringList galleryRecordingPaths =
      galleryRecordingPath.isEmpty() ? QStringList{}
                                     : QStringList{galleryRecordingPath};
  ExperienceWindow window(true, nullptr, settingsFile, galleryRecordingPaths,
                          functionalTestTime, licenseGuard);
  window.show();
  app.processEvents();
  if (window.softwareVersionForTest() !=
          QStringLiteral("XDCLAB Eye Tracking v1.0 版权所有") ||
      !window.deviceActionVisibleForTest() || window.infoModelSelectionVisibleForTest() ||
      window.binocularMappingMethodForTest() != QStringLiteral("融合二次")) {
    qWarning() << "unexpected initial mapping method"
               << window.binocularMappingMethodForTest();
    return 65;
  }
  const QString driverInstruction =
      window.cameraDriverPostInstallInstructionForTest();
  if (!driverInstruction.contains(QStringLiteral("重新插拔相机")) ||
      !driverInstruction.contains(QStringLiteral("自动检测")) ||
      driverInstruction.contains(QStringLiteral("刷新")) ||
      driverInstruction.contains(QStringLiteral("3D")) ||
      driverInstruction.contains(QStringLiteral("libusbK"))) {
    return 209;
  }
  if (!window.binocularModeForTest() || !window.rightEyeCameraEnabledForTest()) {
    return 64;
  }
  window.setPupilLabsBinocularModelForTest(pupilLabsModelForTest());
  window.pushPupilLabsObservationForTest(pupilLabsObservationForTest(0, 1, 10.000, 0.9));
  window.pushPupilLabsObservationForTest(pupilLabsObservationForTest(1, 2, 10.002, 0.9));
  if (window.pupilLabsUpdateKindForTest() != QStringLiteral("binocular")) {
    return 71;
  }
  auto lowConfidenceObservation = pupilLabsObservationForTest(0, 3, 10.100, 0.2);
  lowConfidenceObservation.valid = false;
  window.pushPupilLabsObservationForTest(lowConfidenceObservation);
  if (window.pupilLabsUpdateKindForTest() != QStringLiteral("monocular_fallback")) {
    return 72;
  }
  window.setPupilLabsBinocularModelForTest(pupilLabsModelForTest());
  window.pushPupilLabsObservationForTest(pupilLabsObservationForTest(0, 4, 10.200, 0.9));
  auto invalidGeometryObservation = pupilLabsObservationForTest(1, 5, 10.202, 0.9);
  invalidGeometryObservation.valid = false;
  window.pushPupilLabsObservationForTest(invalidGeometryObservation);
  if (window.pupilLabsUpdateKindForTest() != QStringLiteral("rejected")) {
    return 73;
  }
  window.setPupilLabsBinocularModelForTest(pupilLabsModelForTest());
  window.pushPupilLabsObservationForTest(pupilLabsObservationForTest(0, 6, 10.300, 0.9));
  window.setBinocularModeForTest(false);
  window.setBinocularModeForTest(true);
  window.pushPupilLabsObservationForTest(pupilLabsObservationForTest(1, 7, 10.302, 0.9));
  if (window.pupilLabsUpdateKindForTest() != QStringLiteral("rejected")) {
    return 74;
  }
  window.pushPupilLabsObservationForTest(pupilLabsObservationForTest(0, 8, 10.304, 0.9));
  if (window.pupilLabsUpdateKindForTest() != QStringLiteral("binocular")) {
    return 75;
  }
  window.setPupilLabsBinocularModelForTest({});

  const auto processFor = [&app](int milliseconds) {
    QElapsedTimer elapsed;
    elapsed.start();
    while (elapsed.elapsed() < milliseconds) {
      app.processEvents();
      QThread::msleep(5);
    }
    app.processEvents();
  };
  if (!galleryDirectory.isEmpty() && !QDir().mkpath(galleryDirectory)) {
    qWarning() << "unable to create UI gallery directory" << galleryDirectory;
    return 289;
  }
  const auto saveGalleryScreenshot = [&app, &processFor, &window,
                                      &galleryDirectory,
                                      &galleryRecordingPath](
                                         const QString &fileName,
                                         QWidget *rootWindow = nullptr) {
    if (galleryDirectory.isEmpty()) {
      return true;
    }

    QWidget *captureRoot = rootWindow != nullptr ? rootWindow : &window;
    if (captureRoot == &window && !galleryRecordingPath.isEmpty() &&
        !window.reloadDemoPlaybackForTest()) {
      qWarning() << "unable to reload gallery recording before screenshot"
                 << fileName << galleryRecordingPath;
      return false;
    }
    QWidget *activeWindow = QApplication::activeWindow();
    if (activeWindow == nullptr) {
      activeWindow = captureRoot;
    }
    activeWindow->raise();
    activeWindow->activateWindow();
    processFor(180);

    QWidget *overlayWindow = nullptr;
    QWidget *fullScreenWindow = nullptr;
    for (QWidget *topLevel : app.topLevelWidgets()) {
      if (topLevel == nullptr || !topLevel->isVisible() ||
          topLevel == captureRoot) {
        continue;
      }
      if (topLevel->isFullScreen()) {
        fullScreenWindow = topLevel;
      } else {
        overlayWindow = topLevel;
      }
    }

    QPixmap screenshot =
        fullScreenWindow != nullptr ? fullScreenWindow->grab()
                                    : captureRoot->grab();
    if (fullScreenWindow == nullptr && overlayWindow != nullptr &&
        !screenshot.isNull()) {
      const QPixmap overlay = overlayWindow->grab();
      if (!overlay.isNull()) {
        QPainter painter(&screenshot);
        const QPoint overlayPosition = captureRoot->mapFromGlobal(
            overlayWindow->mapToGlobal(QPoint(0, 0)));
        painter.drawPixmap(overlayPosition, overlay);
      }
    }

    const QString path = QDir(galleryDirectory).filePath(fileName);
    const bool saved = !screenshot.isNull() && screenshot.save(path, "PNG");
    if (!saved) {
      qWarning() << "unable to save UI gallery screenshot" << path;
    }
    return saved;
  };
  const auto exposesInternalHardwareIdentifier = [](const QString &text) {
    return text.contains(QStringLiteral("VID_"), Qt::CaseInsensitive) ||
           text.contains(QStringLiteral("PID_"), Qt::CaseInsensitive) ||
           text.contains(QStringLiteral("0BDE:8076"), Qt::CaseInsensitive) ||
           text.contains(QStringLiteral("0C45:6366"), Qt::CaseInsensitive) ||
           text.contains(QStringLiteral("ID "), Qt::CaseInsensitive) ||
           text.contains(QStringLiteral("USB 3:"), Qt::CaseInsensitive);
  };

  if (window.currentPageNameForTest() != QStringLiteral("acquisition")) {
    return 3;
  }
  if (!window.acquisitionActivationWorkStartedForTest()) {
    qWarning() << "startup did not activate the acquisition page";
    return 103;
  }
  window.setBinocularModeForTest(false);
  window.suppressCameraDriverGuidanceDialogsForTest(true);
  if (!window.deviceActionVisibleForTest()) {
    return 35;
  }
  window.setDriverDevicesForTest({{0x0BDE,
                                   0x8076,
                                   QStringLiteral("USB\\VID_0BDE&PID_8076\\TEST"),
                                   QStringLiteral("USB Camera"),
                                   QStringLiteral("Camera"),
                                   QStringLiteral("Microsoft"),
                                   QStringLiteral("10.0"),
                                   false}});
  if (window.cameraDriverDeviceLabelForTest() != QStringLiteral("USB Camera") ||
      exposesInternalHardwareIdentifier(window.cameraDriverDeviceLabelForTest())) {
    return 226;
  }
  window.openDeviceForTest();
  if (window.cameraDriverControlsVisibleForTest()) {
    return 39;
  }
  window.setDeveloperModeForTest(true);
  window.openDeviceForTest();
  if (window.cameraDriverControlsVisibleForTest() || !window.cameraDriverInstallAvailableForTest() ||
      window.cameraDriverTargetVersionForTest() != QStringLiteral("3.1.0.0")) {
    return 40;
  }
  const etcap::CameraDeviceInfo selectableCamera{
      "USB 2.0 Camera", "SN0001", 0x0C45, 0x6366, 3, 21};
  const QString selectableCameraKey = etcap::cameraDeviceKey(selectableCamera);
  const etcap::CameraStreamProfile selectedProfile{640, 480, 30, 30, false};
  window.setCameraDevicesForTest({selectableCamera});
  window.setCameraProfilesForTest(
      selectableCameraKey,
      {{320, 240, 120, 120, false}, selectedProfile});
  window.selectCameraProfileForTest(
      1, selectableCameraKey, etcap::cameraStreamProfileKey(selectedProfile));
  const CameraSpec adaptedEyeSpec = window.cameraSpecForRoleForTest(1);
  if (adaptedEyeSpec.product != selectableCamera.product ||
      adaptedEyeSpec.serial != selectableCamera.serial || adaptedEyeSpec.vid != selectableCamera.vid ||
      adaptedEyeSpec.pid != selectableCamera.pid || adaptedEyeSpec.bus != selectableCamera.bus ||
      adaptedEyeSpec.address != selectableCamera.address || adaptedEyeSpec.width != 640 ||
      adaptedEyeSpec.height != 480 || adaptedEyeSpec.descriptorFps != 30 ||
      adaptedEyeSpec.actualFps != 30 || adaptedEyeSpec.overrideInterval) {
    return 51;
  }
  const QString cameraSummary = window.cameraSelectionSummaryForTest(1);
  if (!cameraSummary.contains(QStringLiteral("USB 2.0 CAMERA"), Qt::CaseInsensitive) ||
      !cameraSummary.contains(QStringLiteral("640×480 @ 30 fps")) ||
      exposesInternalHardwareIdentifier(cameraSummary) ||
      exposesInternalHardwareIdentifier(window.cameraRowDeviceLabelForTest(1))) {
    return 52;
  }
  const std::vector<etcap::CameraDeviceInfo> eyeCameras = {
      {"USB 2.0 Camera", "SN0001", 0x0C45, 0x6366, 3, 6},
      {"USB 2.0 Camera", "SN0001", 0x0C45, 0x6366, 3, 5}};
  window.selectCameraProfileForTest(1, {}, {});
  window.selectCameraProfileForTest(2, {}, {});
  window.setCameraDevicesForTest(eyeCameras);
  window.setBinocularModeForTest(true);
  const CameraSpec automaticLeft = window.cameraSpecForRoleForTest(1);
  const CameraSpec automaticRight = window.cameraSpecForRoleForTest(2);
  const QString automaticLeftLabel = window.cameraRowDeviceLabelForTest(1);
  const QString automaticRightLabel = window.cameraRowDeviceLabelForTest(2);
  if (!window.eyeChannelsSwappedForTest() || automaticLeft.matchIndex != 1 ||
      automaticRight.matchIndex != 0 || !automaticLeft.rotate180 || automaticRight.rotate180 ||
      automaticLeft.width != 640 ||
      automaticLeft.height != 480 || automaticLeft.actualFps != 30 ||
      automaticRight.width != 640 || automaticRight.height != 480 ||
      automaticRight.actualFps != 30 || automaticLeftLabel == automaticRightLabel ||
      exposesInternalHardwareIdentifier(automaticLeftLabel) ||
      exposesInternalHardwareIdentifier(automaticRightLabel)) {
    return 67;
  }
  window.setCameraDriverInstallAwaitingRefreshForTest(true);
  window.setCameraStreamsPausedForDriverInstallForTest(true);
  window.swapEyeChannelsForTest();
  const CameraSpec swappedLeft = window.cameraSpecForRoleForTest(1);
  const CameraSpec swappedRight = window.cameraSpecForRoleForTest(2);
  if (window.eyeChannelsSwappedForTest() || swappedLeft.matchIndex != 0 ||
      swappedRight.matchIndex != 1 || !swappedLeft.rotate180 || swappedRight.rotate180 ||
      swappedLeft.actualFps != 30 || swappedRight.actualFps != 30 ||
      window.cameraDriverInstallAwaitingRefreshForTest() ||
      window.cameraStreamsPausedForDriverInstallForTest()) {
    return 68;
  }
  window.setBinocularModeForTest(false);
  window.setCameraReadinessForTest(true);
  window.pauseCameraStreamsForDriverInstallForTest();
  if (window.cameraReadinessForTest() ||
      !window.cameraStreamsPausedForDriverInstallForTest()) {
    return 48;
  }
  // Simulate CameraCapture returning its retained last frame after stop().  The
  // periodic refresh must keep stale readiness hidden while installation is paused.
  window.setCameraReadinessForTest(true);
  processFor(100);
  if (window.cameraReadinessForTest()) {
    return 50;
  }
  window.setCameraDriverInstallAwaitingRefreshForTest(true);
  if (window.cameraDriverInstallAvailableForTest() ||
      !window.cameraDriverStatusForTest().contains(QStringLiteral("重新插拔相机，等待软件自动检测"))) {
    return 47;
  }
  if (!window.cameraDriverInstallAwaitingRefreshForTest() ||
      !window.cameraStreamsPausedForDriverInstallForTest()) {
    return 208;
  }
  window.refreshDevicesForTest();
  if (window.cameraDriverInstallAwaitingRefreshForTest() ||
      window.cameraStreamsPausedForDriverInstallForTest() ||
      !window.cameraDriverInstallAvailableForTest()) {
    return 46;
  }
  const QString readySceneKey = QStringLiteral("USB\\VID_0EDC&PID_2B10\\READY-SCENE");
  const QString pendingEyeKey = QStringLiteral("USB\\VID_0BDE&PID_8076\\PENDING-EYE");
  window.setDriverDevicesForTest({{0x0EDC,
                                   0x2B10,
                                   readySceneKey,
                                   QStringLiteral("Scene Camera"),
                                   QStringLiteral("libusbK devices"),
                                   QStringLiteral("libusbK"),
                                   QStringLiteral("3.0.7.0"),
                                   true},
                                  {0x0BDE,
                                   0x8076,
                                   pendingEyeKey,
                                   QStringLiteral("Eye Camera"),
                                   QStringLiteral("Camera"),
                                   QStringLiteral("Microsoft"),
                                   QStringLiteral("10.0"),
                                   false}});
  if (window.selectedDriverDeviceKeyForTest() != pendingEyeKey) {
    return 44;
  }
  window.selectDriverDeviceForTest(readySceneKey);
  window.setDriverDevicesForTest({{0x0BDE,
                                   0x8076,
                                   pendingEyeKey,
                                   QStringLiteral("Eye Camera"),
                                   QStringLiteral("Camera"),
                                   QStringLiteral("Microsoft"),
                                   QStringLiteral("10.0"),
                                   false},
                                  {0x0EDC,
                                   0x2B10,
                                   readySceneKey,
                                   QStringLiteral("Scene Camera"),
                                   QStringLiteral("libusbK devices"),
                                   QStringLiteral("libusbK"),
                                   QStringLiteral("3.0.7.0"),
                                   true}});
  if (window.selectedDriverDeviceKeyForTest() != readySceneKey ||
      window.cameraDriverInstallAvailableForTest()) {
    return 45;
  }
  window.setDriverDevicesForTest({{0x0BDE,
                                   0x8076,
                                   QStringLiteral("USB\\VID_0BDE&PID_8076\\READY"),
                                   QStringLiteral("USB Camera"),
                                   QStringLiteral("libusbK devices"),
                                   QStringLiteral("libusbK"),
                                   QStringLiteral("3.0.7.0"),
                                   true}});
  if (window.cameraDriverInstallAvailableForTest() ||
      window.cameraDriverStatusForTest() != QStringLiteral("驱动已就绪")) {
    return 41;
  }
  window.setDriverDevicesForTest({{0x0EDC,
                                   0x2B10,
                                   QStringLiteral("USB\\VID_0EDC&PID_2B10\\SCENE"),
                                   QStringLiteral("USB Camera"),
                                   QStringLiteral("Camera"),
                                   QStringLiteral("Microsoft"),
                                   QStringLiteral("10.0"),
                                   false}});
  if (!window.cameraDriverInstallAvailableForTest() ||
      window.cameraDriverTargetVersionForTest() != QStringLiteral("3.0.7.0") ||
      window.cameraDriverStatusForTest() != QStringLiteral("需要安装专用驱动")) {
    return 42;
  }
  window.setDriverDevicesForTest({{0x0BDE,
                                   0x8076,
                                   QStringLiteral("USB\\VID_0BDE&PID_8076&MI_00\\INTERFACE"),
                                   QStringLiteral("Eye Camera Interface"),
                                   QStringLiteral("Camera"),
                                   QStringLiteral("Microsoft"),
                                   QStringLiteral("10.0"),
                                   false}});
  if (window.cameraDriverInstallAvailableForTest() ||
      !window.cameraDriverTargetVersionForTest().isEmpty()) {
    return 49;
  }
  window.setDriverDevicesForTest({{0x046D,
                                   0x082D,
                                   QStringLiteral("USB\\VID_046D&PID_082D\\GENERIC"),
                                   QStringLiteral("Generic Camera"),
                                   QStringLiteral("Camera"),
                                   QStringLiteral("Microsoft"),
                                   QStringLiteral("10.0"),
                                   false}});
  if (window.cameraDriverInstallAvailableForTest() ||
      !window.cameraDriverTargetVersionForTest().isEmpty()) {
    return 43;
  }

  window.suppressCameraDriverGuidanceDialogsForTest(true);
  window.setDeveloperModeForTest(false);
  window.setCameraReadinessForTest(false);
  const QString liteEyeDriverKey =
      QStringLiteral("USB\\VID_0C45&PID_6366\\LITE-EYE-TEST");
  window.setDriverDevicesForTest({{0x0C45,
                                   0x6366,
                                   liteEyeDriverKey,
                                   QStringLiteral("USB 2.0 Camera (Composite Parent)"),
                                   QStringLiteral("USB"),
                                   QStringLiteral("Microsoft"),
                                    QStringLiteral("10.0"),
                                    false}});
  window.setCameraReadinessForTest(true);
  window.setCameraStreamsPausedForDriverInstallForTest(true);
  if (!window.cameraDriverInstallAvailableForTest() ||
      !window.cameraDriverGuidanceRequiredForTest()) {
    return 201;
  }
  window.setCameraStreamsPausedForDriverInstallForTest(false);
  window.checkCameraDriverGuidanceForTest(false);
  if (window.cameraDriverGuidancePromptCountForTest() != 1 ||
      window.selectedDriverDeviceKeyForTest() != liteEyeDriverKey) {
    return 202;
  }
  window.checkCameraDriverGuidanceForTest(false);
  if (window.cameraDriverGuidancePromptCountForTest() != 1) {
    return 203;
  }
  window.refreshDevicesForTest();
  if (window.cameraDriverGuidancePromptCountForTest() != 2) {
    return 204;
  }
  window.setCameraReadinessForTest(true);
  // A retained frame from the previously active capture must not suppress
  // guidance when current PnP state proves that the target driver is wrong.
  if (!window.cameraDriverGuidanceRequiredForTest()) {
    return 205;
  }
  window.setCameraReadinessForTest(false);
  window.setDriverDevicesForTest({{0x0C45,
                                   0x6366,
                                   liteEyeDriverKey,
                                   QStringLiteral("Integrated Camera"),
                                   QStringLiteral("USB"),
                                   QStringLiteral("Microsoft"),
                                   QStringLiteral("10.0"),
                                   false}});
  if (window.cameraDriverGuidanceRequiredForTest()) {
    return 206;
  }
  window.setDriverDevicesForTest({{0x0C45,
                                   0x6366,
                                   liteEyeDriverKey,
                                   QStringLiteral("USB 2.0 Camera (Composite Parent)"),
                                   QStringLiteral("libusbK devices"),
                                   QStringLiteral("libusbK"),
                                   QStringLiteral("3.1.0.0"),
                                   true}});
  if (window.cameraDriverGuidanceRequiredForTest()) {
    return 207;
  }
  window.setDeveloperModeForTest(false);
  processFor(420);
  const QString diagnosticsText = window.diagnosticsTextForTest();
  const QStringList diagnosticsLines = diagnosticsText.split(QLatin1Char('\n'));
  if (diagnosticsLines.size() != 6 ||
      !diagnosticsLines.at(0).startsWith(QStringLiteral("Left Eye: ")) ||
      !diagnosticsLines.at(1).startsWith(QStringLiteral("Right Eye: ")) ||
      !diagnosticsLines.at(2).startsWith(QStringLiteral("World Camera: ")) ||
      !diagnosticsLines.at(0).contains(QStringLiteral("Frequency: ")) ||
      !diagnosticsLines.at(1).contains(QStringLiteral("Frequency: ")) ||
      !diagnosticsLines.at(2).contains(QStringLiteral("Frequency: ")) ||
      !diagnosticsLines.at(3).startsWith(QStringLiteral("Eye Position: ")) ||
      !diagnosticsLines.at(4).startsWith(QStringLiteral("Model Loading: ")) ||
      !diagnosticsLines.at(5).startsWith(QStringLiteral("View Calibration: ")) ||
      diagnosticsText.contains(QStringLiteral("confidence"),
                               Qt::CaseInsensitive)) {
    return 288;
  }
  if (!galleryDirectory.isEmpty()) {
    window.hide();
    ExperienceWindow disconnectedWindow(true, nullptr, settingsFile, {},
                                        functionalTestTime, licenseGuard);
    disconnectedWindow.show();
    processFor(180);
    disconnectedWindow.showDisconnectedBannerForTest();
    processFor(80);
    if (disconnectedWindow.statusNotificationTextForTest() !=
        QStringLiteral("设备未连接，请检查线缆")) {
      return 304;
    }
    const QImage disconnectedCapture = disconnectedWindow.grab().toImage();
    const auto isDarkPreviewPixel = [&disconnectedCapture](qreal xRatio,
                                                           qreal yRatio) {
      if (disconnectedCapture.isNull()) {
        return false;
      }
      const int x = std::clamp(
          qRound(disconnectedCapture.width() * xRatio), 0,
          disconnectedCapture.width() - 1);
      const int y = std::clamp(
          qRound(disconnectedCapture.height() * yRatio), 0,
          disconnectedCapture.height() - 1);
      return disconnectedCapture.pixelColor(x, y).lightness() <= 24;
    };
    if (!isDarkPreviewPixel(0.12, 0.12) ||
        !isDarkPreviewPixel(0.31, 0.12) ||
        !isDarkPreviewPixel(0.50, 0.50)) {
      qWarning() << "disconnected gallery preview regions were not black";
      return 305;
    }
    if (!saveGalleryScreenshot(
            QStringLiteral("01_acquisition_device_disconnected.png"),
            &disconnectedWindow)) {
      return 290;
    }
    disconnectedWindow.close();
    window.show();
    processFor(180);
  } else {
    window.showDisconnectedBannerForTest();
    if (window.statusNotificationTextForTest() !=
        QStringLiteral("设备未连接，请检查线缆")) {
      return 304;
    }
  }
  const QPointF completedMappedGazePoint(544, 350);
  window.showCompletedMappedGazeForTest(QPointF(480, 350));
  app.processEvents();
  (void)window.grab();
  window.showCompletedMappedGazeForTest(QPointF(512, 350));
  app.processEvents();
  (void)window.grab();
  window.showCompletedMappedGazeForTest(completedMappedGazePoint);
  app.processEvents();
  if (window.calibrationDiagnosticsForTest() != QStringLiteral("校准    可用") ||
      !window.calibrationStageForTest().isEmpty()) {
    return 264;
  }
  const std::uint64_t gazeTrailGenerationBeforePaint =
      window.gazeTrailGenerationForTest();
  const QPixmap mappedGazeCapture = window.grab();
  (void)window.grab();
  if (window.gazeTrailGenerationForTest() !=
      gazeTrailGenerationBeforePaint) {
    return 306;
  }
  if (window.gazeTrailSampleCountForTest() < 3 ||
      window.gazeTrailDurationMsForTest() != 400 ||
      window.gazeTrailPeakAlphaForTest() != 219) {
    return 282;
  }
  if (!containsRedGazeMarkerPixel(mappedGazeCapture,
                                  QRectF(526, 332, 36, 36))) {
    return 265;
  }
  if (galleryRecordingPath.isEmpty()) {
    const QRectF historicalTrailArea(486, 344, 24, 12);
    const bool hasLowOpacityTrail = containsLowOpacityRedTrailPixel(
        mappedGazeCapture, historicalTrailArea);
    const bool hasStrongMarker = containsRedGazeMarkerPixel(
        mappedGazeCapture, historicalTrailArea);
    if (!hasLowOpacityTrail || hasStrongMarker) {
      qWarning("historical gaze trail pixels: low-opacity=%d strong=%d",
               hasLowOpacityTrail, hasStrongMarker);
      return 283;
    }
  }
  if (!saveGalleryScreenshot(
          QStringLiteral("02_acquisition_red_gaze_trail.png"))) {
    return 291;
  }
  const QString mappedGazeScreenshotPath =
      qEnvironmentVariable("ETCAP_MAPPED_GAZE_SCREENSHOT_PATH").trimmed();
  if (!mappedGazeScreenshotPath.isEmpty()) {
    const QString mappedGazeDemoRecordingPath =
        qEnvironmentVariable("ETCAP_MAPPED_GAZE_DEMO_RECORDING_PATH")
            .trimmed();
    const QStringList mappedGazeDemoRecordingPaths =
        mappedGazeDemoRecordingPath.isEmpty()
            ? QStringList{}
            : QStringList{mappedGazeDemoRecordingPath};
    ExperienceWindow screenshotWindow(true, nullptr, settingsFile,
                                      mappedGazeDemoRecordingPaths,
                                      functionalTestTime, licenseGuard);
    screenshotWindow.show();
    processFor(420);
    screenshotWindow.showCompletedMappedGazeForTest(completedMappedGazePoint);
    app.processEvents();
    // QWidget::grab() performs a synchronous repaint. QScreen::grabWindow()
    // can capture the previous desktop-compositor frame immediately after an
    // overlay update, producing a valid screenshot without the new marker.
    const QPixmap screenshot = screenshotWindow.grab();
    const bool screenshotContainsMappedGaze =
        containsRedGazeMarkerPixel(screenshot, QRectF(526, 332, 36, 36));
    const bool screenshotSaved =
        !screenshot.isNull() && screenshot.save(mappedGazeScreenshotPath);
    screenshotWindow.close();
    if (!screenshotContainsMappedGaze) {
      return 267;
    }
    if (!screenshotSaved) {
      return 266;
    }
  }
  QTemporaryDir demoRecordingDirectory;
  if (!demoRecordingDirectory.isValid()) {
    return 33;
  }
  window.setRecordingOutputRootForTest(demoRecordingDirectory.path());
  QTemporaryDir calibrationGateLogDirectory;
  if (!calibrationGateLogDirectory.isValid()) {
    return 86;
  }
  const QString calibrationGateLogPath =
      QDir(calibrationGateLogDirectory.path()).filePath(QStringLiteral("calibration-gate.txt"));
  {
    QFile staleLog(calibrationGateLogPath);
    if (!staleLog.open(QIODevice::WriteOnly | QIODevice::Text) ||
        staleLog.write("stale calibration gate data\n") < 0) {
      return 86;
    }
  }
  window.setCalibrationGateLogPathForTest(calibrationGateLogPath);
  const auto sampledColor = [&window](qreal logicalX, qreal logicalY) {
    const QPixmap capture = window.grab();
    const qreal devicePixelRatio = capture.devicePixelRatio();
    return capture.toImage().pixelColor(qRound(logicalX * devicePixelRatio), qRound(logicalY * devicePixelRatio));
  };
  const QColor scenePreviewCenter = sampledColor(907, 437);
  if (galleryRecordingPath.isEmpty() && scenePreviewCenter.lightness() > 24) {
    return 22;
  }
  const QColor entryArea = sampledColor(1000, 98);
  if (galleryRecordingPath.isEmpty() && entryArea.red() > 120 &&
      entryArea.green() < 80 && entryArea.blue() < 80) {
    return 5;
  }
  const QColor initialRecordPixel = sampledColor(1119, 37);
  if (initialRecordPixel.lightness() < 180) {
    return 6;
  }
  window.clickAcquisitionAtForTest(QPointF(1119, 277));
  app.processEvents();
  auto *playbackDropAreaButton =
      window.findChild<QPushButton *>(QStringLiteral("playbackDropAreaButton"));
  if (window.currentPageNameForTest() != QStringLiteral("playback") ||
      window.windowTitle() != QStringLiteral("XDCLAB Eye Tracking") ||
      window.playbackExitIconNameForTest() != QStringLiteral("back") ||
      !window.playbackImportWindowVisibleForTest() ||
      window.playbackImportInstructionForTest() !=
          QStringLiteral("将.xdc文件拖到此处，开始播放") ||
      window.playbackImportInitialDirectoryForTest() !=
          QDir::cleanPath(demoRecordingDirectory.path()) ||
      playbackDropAreaButton == nullptr || !playbackDropAreaButton->isVisible() ||
      playbackDropAreaButton->geometry() != QRect(0, 0, 1088, 700) ||
      playbackDropAreaButton->accessibleName() !=
          QStringLiteral("选择文件") ||
      playbackDropAreaButton->accessibleDescription() !=
          QStringLiteral("将.xdc文件拖到此处，开始播放") ||
      playbackDropAreaButton->focusPolicy() != Qt::StrongFocus) {
    return 230;
  }
  const QRectF playbackImportContentBounds =
      window.playbackImportContentBoundsForTest();
  if (playbackImportContentBounds != QRectF(80, 282, 992, 136) ||
      playbackImportContentBounds.center() != QPointF(576, 350)) {
    return 257;
  }
  const QStringList expectedPlaybackToolbarIcons{
      QStringLiteral("play"), QStringLiteral("calibration"),
      QStringLiteral("settings"), QStringLiteral("device"),
      QStringLiteral("back"), QStringLiteral("info")};
  if (window.playbackToolbarActionCountForTest() !=
      expectedPlaybackToolbarIcons.size()) {
    return 258;
  }
  const std::array<QPointF, 6> playbackToolbarCenters{
      QPointF(1119, 37), QPointF(1119, 97), QPointF(1119, 157),
      QPointF(1119, 217), QPointF(1119, 277), QPointF(1119, 663)};
  for (int index = 0; index < expectedPlaybackToolbarIcons.size(); ++index) {
    if (window.playbackToolbarIconNameForTest(index) !=
        expectedPlaybackToolbarIcons[index]) {
      return 259;
    }
    window.movePlaybackPointerForTest(
        playbackToolbarCenters[static_cast<std::size_t>(index)]);
    if (!window.playbackToolbarActionHoveredForTest(index)) {
      return 260;
    }
  }
  if (sampledColor(907, 437).lightness() > 12) {
    return 249;
  }
  if (sampledColor(276, 216).lightness() > 12) {
    return 251;
  }
  if (!saveGalleryScreenshot(QStringLiteral("03_playback_select_file.png"))) {
    return 292;
  }
  QTemporaryDir playbackImportDirectory;
  if (!playbackImportDirectory.isValid()) {
    return 231;
  }
  const QString invalidPlaybackPath =
      QDir(playbackImportDirectory.path()).filePath(QStringLiteral("not-a-recording.txt"));
  QFile invalidPlaybackFile(invalidPlaybackPath);
  if (!invalidPlaybackFile.open(QIODevice::WriteOnly) ||
      invalidPlaybackFile.write("not an xdc recording") < 0) {
    return 231;
  }
  invalidPlaybackFile.close();
  if (window.dropPlaybackPathForTest(invalidPlaybackPath) ||
      !window.playbackImportWindowVisibleForTest()) {
    return 232;
  }
  const QString validPlaybackPath =
      QDir(playbackImportDirectory.path()).filePath(QStringLiteral("recording.xdc"));
  QFile validPlaybackFile(validPlaybackPath);
  if (!validPlaybackFile.open(QIODevice::WriteOnly) ||
      validPlaybackFile.write("test xdc placeholder") < 0) {
    return 231;
  }
  validPlaybackFile.close();
  window.interceptPlaybackImportForTest(true, false);
  if (!window.dropPlaybackPathForTest(validPlaybackPath) ||
      !window.playbackImportWindowVisibleForTest() ||
      !playbackDropAreaButton->isEnabled() ||
      window.lastPlaybackImportPathForTest() !=
          QFileInfo(validPlaybackPath).canonicalFilePath()) {
    return 233;
  }
  window.interceptPlaybackImportForTest(true, true);
  if (!window.dropPlaybackPathForTest(validPlaybackPath) ||
      window.playbackImportWindowVisibleForTest() ||
      !window.playbackWindowVisibleForTest() ||
      window.currentPageNameForTest() != QStringLiteral("playback") ||
      window.windowTitle() != QStringLiteral("XDCLAB Eye Tracking") ||
      playbackDropAreaButton->isVisible()) {
    return 234;
  }
  if (!saveGalleryScreenshot(
          QStringLiteral("04_playback_embedded_player.png"))) {
    return 293;
  }
  window.interceptPlaybackImportForTest(false);
  window.clickPlaybackAtForTest(QPointF(1119, 277));
  app.processEvents();
  if (window.currentPageNameForTest() != QStringLiteral("acquisition") ||
      window.playbackImportWindowVisibleForTest() ||
      window.playbackWindowVisibleForTest()) {
    return 250;
  }
  window.clickAcquisitionAtForTest(QPointF(1119, 277));
  app.processEvents();
  if (window.currentPageNameForTest() != QStringLiteral("playback")) {
    return 261;
  }
  window.clickPlaybackAtForTest(QPointF(1119, 157));
  app.processEvents();
  if (window.currentPageNameForTest() != QStringLiteral("acquisition") ||
      !window.settingsPanelOpenForTest()) {
    return 262;
  }
  window.clickAcquisitionAtForTest(QPointF(1119, 157));
  app.processEvents();
  if (window.settingsPanelOpenForTest()) {
    return 263;
  }
  window.setBinocularModeForTest(true);
  window.clickAcquisitionAtForTest(QPointF(1119, 37));
  processFor(100);
  auto *confirmRecordingButton =
      window.findChild<QPushButton *>(QStringLiteral("recordingConfirmButton"));
  auto *recalibrateButton =
      window.findChild<QPushButton *>(QStringLiteral("recordingRecalibrateButton"));
  if (window.calibrationOverlayOpenForTest() || window.recordingForTest() ||
      !window.recordingWearerConfirmationVisibleForTest() ||
      confirmRecordingButton == nullptr || recalibrateButton == nullptr) {
    return 53;
  }
  recalibrateButton->click();
  processFor(100);
  if (!window.calibrationOverlayOpenForTest()) {
    return 58;
  }
  if (!saveGalleryScreenshot(
          QStringLiteral("06_calibration_preparation.png"))) {
    return 294;
  }
  window.startCalibrationFromPreparationForTest();
  processFor(100);
  if (window.calibrationOverlayOpenForTest() || !window.calibrationTargetFullScreenForTest()) {
    return 59;
  }
  if (!saveGalleryScreenshot(QStringLiteral("07_calibration_target.png"))) {
    return 295;
  }
  if (window.calibrationCollectionStatusForTest() !=
      QStringLiteral("校准点 1/9：请稳定注视圆点（已采集 0/5）")) {
    return 85;
  }
  const auto readCalibrationGateLog = [&calibrationGateLogPath]() {
    QFile log(calibrationGateLogPath);
    if (!log.open(QIODevice::ReadOnly | QIODevice::Text)) {
      return QString();
    }
    return QString::fromUtf8(log.readAll());
  };
  const auto diagnosticLineCount = [](const QString &text) {
    int count = 0;
    for (const QString &line : text.split(QLatin1Char('\n'))) {
      if (line.startsWith(QStringLiteral("timestamp="))) {
        ++count;
      }
    }
    return count;
  };
  const QString initialGateLog = readCalibrationGateLog();
  if (initialGateLog.isEmpty() || initialGateLog.contains(QStringLiteral("stale")) ||
      !initialGateLog.contains(QStringLiteral("session_start=")) ||
      !initialGateLog.contains(QStringLiteral("point=1/9")) ||
      !initialGateLog.contains(QStringLiteral("block_reason=左右近眼 ROI 均未稳定")) ||
      !initialGateLog.contains(QStringLiteral("target_valid=no target_current=no")) ||
      !initialGateLog.contains(QStringLiteral("left_roi_stable=no")) ||
      !initialGateLog.contains(
          QStringLiteral("left_stable_seconds=0.000 left_diff_max=0.000")) ||
      !initialGateLog.contains(QStringLiteral("right_roi_stable=no")) ||
      !initialGateLog.contains(
          QStringLiteral("right_stable_seconds=0.000 right_diff_max=0.000")) ||
      !initialGateLog.contains(QStringLiteral(
          "left_3d_valid=no left_confidence=0.000 left_model_confidence=0.000")) ||
      !initialGateLog.contains(QStringLiteral(
          "right_3d_valid=no right_confidence=0.000 right_model_confidence=0.000")) ||
      !initialGateLog.contains(QStringLiteral("latest_update_kind=rejected pair_current=no")) ||
      !initialGateLog.contains(QStringLiteral("pair_count=0/5")) ||
      !initialGateLog.contains(QStringLiteral("left_sequence=0 right_sequence=0")) ||
      !initialGateLog.contains(QStringLiteral("left_scene_delta_ms=NA")) ||
      !initialGateLog.contains(QStringLiteral("right_scene_delta_ms=NA"))) {
    return 87;
  }
  const int initialDiagnosticLines = diagnosticLineCount(initialGateLog);
  window.updateCalibrationGateStatusForTest(2, 0, QStringLiteral("测试状态变化"));
  const QString changedGateLog = readCalibrationGateLog();
  if (diagnosticLineCount(changedGateLog) != initialDiagnosticLines + 1 ||
      !changedGateLog.contains(QStringLiteral("point=2/9")) ||
      !changedGateLog.contains(QStringLiteral("detail=测试状态变化"))) {
    return 88;
  }
  window.updateCalibrationGateStatusForTest(2, 0, QStringLiteral("测试状态变化"));
  if (diagnosticLineCount(readCalibrationGateLog()) != initialDiagnosticLines + 1) {
    return 89;
  }
  window.cancelCalibrationForTest();
  window.setBinocularModeForTest(false);
  processFor(50);
  window.clickAcquisitionAtForTest(QPointF(1119, 97));
  processFor(100);
  if (!window.calibrationOverlayOpenForTest()) {
    return 8;
  }
  if (!window.calibrationAnimationReadyForTest()) {
    return 24;
  }
  if (window.calibrationInstructionForTest() != QStringLiteral("注视屏幕上出现的圆点中心，直到圆点消失。")) {
    return 27;
  }
  auto *calibrationStartButton =
      window.findChild<QPushButton *>(QStringLiteral("calibrationStartButton"));
  if (calibrationStartButton == nullptr ||
      calibrationStartButton->size() != QSize(240, 40) ||
      std::abs(calibrationStartButton->geometry().center().x() -
               calibrationStartButton->parentWidget()->rect().center().x()) > 1) {
    return 236;
  }
  auto *calibrationDialog = dynamic_cast<CalibrationPreparationDialog *>(
      calibrationStartButton->parentWidget());
  auto *calibrationAnimation =
      calibrationDialog == nullptr
          ? nullptr
          : calibrationDialog->findChild<QQuickWidget *>();
  if (calibrationDialog == nullptr) {
    return 264;
  }
  if (calibrationAnimation == nullptr) {
    return 265;
  }
  if (calibrationAnimation->source() !=
      QUrl(QStringLiteral("qrc:/calibration-guide/ScreenPointPreparation.qml"))) {
    return 266;
  }
  if (calibrationAnimation->rootObject() == nullptr) {
    return 267;
  }
  if (!calibrationAnimation->rootObject()
           ->property("loopsContinuously")
           .toBool()) {
    return 268;
  }
  if (!calibrationAnimation->rootObject()
           ->property("animationRunning")
           .toBool()) {
    return 270;
  }
  if (calibrationStartButton->text() != QStringLiteral("开始")) {
    return 269;
  }
  if (calibrationDialog->size() != QSize(608, 370) ||
      std::abs(static_cast<double>(calibrationDialog->width()) /
                   calibrationDialog->height() -
               1152.0 / 700.0) > 0.01 ||
      !calibrationDialog->styleSheet().contains(
          QStringLiteral("border-radius: 0px"))) {
    return 245;
  }
  if (calibrationDialog->windowChromeApplicationCountForTest() < 2) {
    return 255;
  }
  const int chromeApplicationCount =
      calibrationDialog->windowChromeApplicationCountForTest();
  QEvent windowStateChangeEvent(QEvent::WindowStateChange);
  QCoreApplication::sendEvent(calibrationDialog, &windowStateChangeEvent);
  if (calibrationDialog->windowChromeApplicationCountForTest() !=
      chromeApplicationCount + 1) {
    return 256;
  }
  for (QLabel *label :
       calibrationDialog->findChildren<QLabel *>(QString(),
                                                  Qt::FindDirectChildrenOnly)) {
    if (label->text() == QStringLiteral("校准准备")) {
      return 246;
    }
  }
  window.closeCalibrationPreparationForTest();
  if (window.calibrationOverlayOpenForTest()) {
    return 23;
  }
  processFor(50);
  if (calibrationAnimation->rootObject() == nullptr ||
      calibrationAnimation->rootObject()
          ->property("animationRunning")
          .toBool()) {
    return 271;
  }
  window.clickAcquisitionAtForTest(QPointF(1119, 97));
  processFor(100);
  if (!window.calibrationOverlayOpenForTest() ||
      calibrationAnimation->rootObject() == nullptr ||
      !calibrationAnimation->rootObject()
           ->property("animationRunning")
           .toBool() ||
      calibrationAnimation->rootObject()
          ->property("timelineMs")
          .toDouble() > 500.0) {
    return 272;
  }
  window.closeCalibrationPreparationForTest();
  window.installCalibrationModelsForTest();
  if (window.calibrationDiagnosticsForTest() != QStringLiteral("校准    可用")) {
    return 28;
  }
  window.setEyeModelSlipWarningForTest(true, false, 2.40, 2.00);
  processFor(100);
  if (QApplication::activeModalWidget() != nullptr) {
    return 102;
  }
  window.clickAcquisitionAtForTest(QPointF(1119, 37));
  app.processEvents();
  const QColor oldNotificationArea = sampledColor(606, 60);
  const QColor interactiveNotificationBackgroundTop = sampledColor(370, 600);
  const QColor interactiveNotificationBackgroundBottom = sampledColor(370, 626);
  if (window.recordingForTest()) {
    return 210;
  }
  if (!window.recordingWearerConfirmationVisibleForTest()) {
    return 211;
  }
  if (window.recordingWearerConfirmationTextForTest() !=
      QStringLiteral("校准完成，是否开始正式录制？")) {
    return 212;
  }
  const QRectF diagnosticsRect = window.diagnosticsRectForTest();
  const QRectF notificationRect = window.notificationBarRectForTest();
  if (diagnosticsRect.top() != notificationRect.top() ||
      diagnosticsRect.bottom() != 688.0 ||
      notificationRect.bottom() != 632.0 ||
      notificationRect.height() != 40.0) {
    return 243;
  }
  if (interactiveNotificationBackgroundTop.red() < 80 ||
      interactiveNotificationBackgroundTop.red() > 96 ||
      interactiveNotificationBackgroundTop.green() < 20 ||
      interactiveNotificationBackgroundTop.green() > 34 ||
      interactiveNotificationBackgroundTop.blue() < 25 ||
      interactiveNotificationBackgroundTop.blue() > 39) {
    return 213;
  }
  if (interactiveNotificationBackgroundTop.red() <=
      interactiveNotificationBackgroundTop.green() * 2) {
    return 214;
  }
  const int flatBackgroundDelta =
      std::abs(interactiveNotificationBackgroundTop.red() -
               interactiveNotificationBackgroundBottom.red()) +
      std::abs(interactiveNotificationBackgroundTop.green() -
               interactiveNotificationBackgroundBottom.green()) +
      std::abs(interactiveNotificationBackgroundTop.blue() -
               interactiveNotificationBackgroundBottom.blue());
  if (flatBackgroundDelta > 6) {
    return 225;
  }
  if (oldNotificationArea.red() > 80 &&
      oldNotificationArea.red() > oldNotificationArea.green() * 2) {
    return 215;
  }
  if (confirmRecordingButton == nullptr || recalibrateButton == nullptr ||
      !confirmRecordingButton->isVisible() || !recalibrateButton->isVisible() ||
      confirmRecordingButton->focusPolicy() != Qt::StrongFocus ||
      recalibrateButton->focusPolicy() != Qt::StrongFocus ||
      confirmRecordingButton->text() != QStringLiteral("是") ||
      recalibrateButton->text() != QStringLiteral("否") ||
      confirmRecordingButton->accessibleName() != QStringLiteral("是") ||
      recalibrateButton->accessibleName() != QStringLiteral("否") ||
      !confirmRecordingButton->toolTip().isEmpty() ||
      !recalibrateButton->toolTip().isEmpty() ||
      confirmRecordingButton->accessibleDescription().isEmpty() ||
      recalibrateButton->accessibleDescription().isEmpty()) {
    return 221;
  }
  if (!saveGalleryScreenshot(QStringLiteral("08_recording_confirmation.png"))) {
    return 296;
  }
  const auto buttonTextFits = [](const QPushButton *button) {
    return QFontMetrics(button->font()).horizontalAdvance(button->text()) <=
           button->width() - 20;
  };
  if (confirmRecordingButton->font().pixelSize() != 13 ||
      recalibrateButton->font().pixelSize() != 13 ||
      confirmRecordingButton->size() != QSize(56, 28) ||
      recalibrateButton->size() != QSize(56, 28) ||
      !buttonTextFits(confirmRecordingButton) || !buttonTextFits(recalibrateButton)) {
    return 238;
  }
  window.resize(640, 390);
  app.processEvents();
  const qreal confirmationScale = std::min(640.0 / 1152.0, 390.0 / 700.0);
  const QSize scaledButtonSize(qRound(56.0 * confirmationScale),
                               qRound(28.0 * confirmationScale));
  const int scaledFontPixelSize =
      std::max(1, qRound(13.0 * confirmationScale));
  const int scaledHorizontalPadding =
      std::max(1, qRound(10.0 * confirmationScale));
  const auto scaledButtonTextFits = [scaledHorizontalPadding](const QPushButton *button) {
    return QFontMetrics(button->font()).horizontalAdvance(button->text()) <=
           button->width() - 2 * scaledHorizontalPadding;
  };
  if (confirmRecordingButton->font().pixelSize() != scaledFontPixelSize ||
      recalibrateButton->font().pixelSize() != scaledFontPixelSize ||
      confirmRecordingButton->size() != scaledButtonSize ||
      recalibrateButton->size() != scaledButtonSize ||
      !scaledButtonTextFits(confirmRecordingButton) ||
      !scaledButtonTextFits(recalibrateButton)) {
    return 239;
  }
  window.resize(1152, 700);
  app.processEvents();
  if (confirmRecordingButton->font().pixelSize() != 13 ||
      recalibrateButton->font().pixelSize() != 13 ||
      confirmRecordingButton->size() != QSize(56, 28) ||
      recalibrateButton->size() != QSize(56, 28)) {
    return 240;
  }
  confirmRecordingButton->click();
  app.processEvents();
  if (window.recordingWearerConfirmationVisibleForTest()) {
    return 216;
  }
  if (!window.recordingForTest()) {
    return 217;
  }
  if (window.sceneStatusTextVisibleForTest()) {
    return 252;
  }
  if (window.recordingDurationRectForTest() != QRectF(948, 12, 122, 42) ||
      window.recordingDurationFontFamilyForTest() !=
          QStringLiteral("Noto Sans CJK SC") ||
      window.recordingDurationFontPixelSizeForTest() != 22 ||
      window.recordingDurationTextColorForTest() !=
          QStringLiteral("#ee2631")) {
    return 241;
  }
  if (window.recordingDurationRectForTest().intersects(
          window.recordingStopTooltipRectForTest())) {
    return 242;
  }
  if (sampledColor(1119, 37).lightness() < 180) {
    return 218;
  }
  if (!window.statusNotificationTextForTest().isEmpty()) {
    return 220;
  }
  if (!saveGalleryScreenshot(QStringLiteral("09_recording_active.png"))) {
    return 297;
  }
  const QColor recordingFramePixel = sampledColor(8, 393);
  if (galleryRecordingPath.isEmpty() && recordingFramePixel.red() > 120 &&
      recordingFramePixel.green() < 100 &&
      recordingFramePixel.blue() < 100) {
    return 55;
  }
  window.clickAcquisitionAtForTest(QPointF(1119, 37));
  app.processEvents();
  const QColor stoppedFramePixel = sampledColor(8, 393);
  if (window.recordingForTest()) {
    return 56;
  }
  window.failNextRecordingStartForTest();
  window.clickAcquisitionAtForTest(QPointF(1119, 37));
  app.processEvents();
  if (!window.recordingWearerConfirmationVisibleForTest() ||
      !confirmRecordingButton->isVisible()) {
    return 222;
  }
  confirmRecordingButton->click();
  app.processEvents();
  if (window.recordingForTest() ||
      window.recordingWearerConfirmationVisibleForTest() ||
      confirmRecordingButton->isVisible() ||
      window.statusNotificationTextForTest() !=
          QStringLiteral("无法创建录像文件，请检查保存位置后重试")) {
    return 223;
  }
  if (!saveGalleryScreenshot(QStringLiteral("10_recording_save_error.png"))) {
    return 298;
  }
  if (!QDir(demoRecordingDirectory.path()).entryList(QDir::NoDotAndDotDot | QDir::AllEntries).isEmpty()) {
    return 34;
  }
  window.clickAcquisitionAtForTest(QPointF(1119, 663));
  processFor(420);
  if (!window.infoPanelOpenForTest()) {
    return 29;
  }
  if (!window.deviceActionVisibleForTest() || window.infoModelSelectionVisibleForTest() ||
      window.infoPanelTopForTest() != 600 || window.infoPanelHeightForTest() != 90) {
    return 36;
  }
  if (window.softwareVersionForTest() !=
      QStringLiteral("XDCLAB Eye Tracking v1.0 版权所有")) {
    return 284;
  }
  if (!saveGalleryScreenshot(QStringLiteral("11_information.png"))) {
    return 299;
  }
  window.setBinocularModeForTest(true);
  window.clickAcquisitionAtForTest(QPointF(1025, 553));
  if (window.binocularMappingMethodForTest() != QStringLiteral("融合二次")) {
    return 90;
  }
  if (window.calibrationDiagnosticsForTest() != QStringLiteral("校准    可用")) {
    return 93;
  }
  window.clickAcquisitionAtForTest(QPointF(957, 553));
  if (window.binocularMappingMethodForTest() != QStringLiteral("融合二次")) {
    return 91;
  }
  if (window.calibrationDiagnosticsForTest() != QStringLiteral("校准    可用")) {
    return 94;
  }
  window.setBinocularModeForTest(false);
  window.clickAcquisitionAtForTest(QPointF(1119, 217));
  processFor(420);
  if (!window.devicePanelOpenForTest()) {
    return 37;
  }
  if (window.devicePanelHeightForTest() != 255 ||
      window.devicePanelTitleForTest() != QStringLiteral("相机设置") ||
      window.sceneStatusTextVisibleForTest()) {
    return 235;
  }
  if (window.devicePanelSeparatorCountForTest() != 4 ||
      std::abs(window.devicePanelSeparatorWidthForTest() - 1.0) > 1e-9) {
    return 285;
  }
  const QColor cameraRowBackground = sampledColor(815, 260);
  const QColor adjacentPanelBackground = sampledColor(810, 260);
  const int cameraRowBackgroundDelta =
      std::abs(cameraRowBackground.red() - adjacentPanelBackground.red()) +
      std::abs(cameraRowBackground.green() - adjacentPanelBackground.green()) +
      std::abs(cameraRowBackground.blue() - adjacentPanelBackground.blue());
  if (cameraRowBackgroundDelta > 8) {
    return 286;
  }
  const QColor cameraSeparator = sampledColor(1000, 284);
  const QColor cameraSeparatorAdjacent = sampledColor(1000, 282);
  const int cameraSeparatorDelta =
      std::abs(cameraSeparator.red() - cameraSeparatorAdjacent.red()) +
      std::abs(cameraSeparator.green() - cameraSeparatorAdjacent.green()) +
      std::abs(cameraSeparator.blue() - cameraSeparatorAdjacent.blue());
  if (cameraSeparatorDelta < 15) {
    return 287;
  }
  if (!saveGalleryScreenshot(QStringLiteral("12_camera_settings.png"))) {
    return 300;
  }
  const bool eyeChannelsSwappedBeforeRefresh = window.eyeChannelsSwappedForTest();
  window.clickAcquisitionAtForTest(QPointF(900, 193 + 218 + 20));
  if (window.eyeChannelsSwappedForTest() != eyeChannelsSwappedBeforeRefresh) {
    return 237;
  }
  window.clickAcquisitionAtForTest(QPointF(900, 193 + 130 + 19));
  if (!window.binocularModeForTest() || !window.rightEyeCameraEnabledForTest()) {
    return 38;
  }
  if (window.activeCalibrationModelForTest() != QStringLiteral("MapT6")) {
    return 31;
  }
  window.invalidateQuadraticModelForTest();
  if (window.activeCalibrationModelForTest() != QStringLiteral("MapT6")) {
    return 32;
  }
  window.setBinocularModeForTest(false);
  if (window.binocularModeForTest() || window.rightEyeCameraEnabledForTest() ||
      window.activeCalibrationModelForTest() != QStringLiteral("MapT6")) {
    return 39;
  }
  window.clickAcquisitionAtForTest(QPointF(1119, 37));
  app.processEvents();
  if (!window.recordingWearerConfirmationVisibleForTest() || window.recordingForTest()) {
    return 57;
  }
  if (!recalibrateButton->isVisible()) {
    return 224;
  }
  recalibrateButton->click();
  processFor(100);
  if (window.recordingWearerConfirmationVisibleForTest() ||
      !window.calibrationOverlayOpenForTest() || window.recordingForTest() ||
      window.activeCalibrationModelForTest() != QStringLiteral("未激活")) {
    return 57;
  }
  window.closeCalibrationPreparationForTest();
  if (window.activeCalibrationModelForTest() != QStringLiteral("未激活")) {
    return 59;
  }
  window.installCalibrationModelsForTest();
  window.showCalibrationFailureForTest();
  if (window.calibrationStageForTest() != QStringLiteral("测试：没有可用的校准模型") ||
      window.activeCalibrationModelForTest() != QStringLiteral("未激活")) {
    return 33;
  }
  window.setBinocularModeForTest(true);
  window.installCalibrationModelsForTest();
  window.showCalibrationEyeModelFreezeFailureForTest();
  if (window.hasAnyCalibrationArtifactForTest()) {
    return 99;
  }
  window.setBinocularModeForTest(false);
  window.clickAcquisitionAtForTest(QPointF(1119, 157));
  processFor(420);
  if (!window.settingsPanelOpenForTest()) {
    return 11;
  }
  window.moveAcquisitionPointerForTest(QPointF(1119, 157));
  app.processEvents();
  if (window.eyeImageSizeSettingLabelForTest() !=
          QStringLiteral("眼部图像大小") ||
      window.nearEyeDetectionOpacitySettingLabelForTest() !=
          QStringLiteral("近眼检测结果不透明度")) {
    return 273;
  }
  if (window.saveLocationLabelRectForTest().left() != 819.0 ||
      window.saveLocationAddressRectForTest().left() != 819.0) {
    return 274;
  }
  const QColor formerSaveLocationFramePixel = sampledColor(1000, 412);
  const QColor adjacentSaveLocationPixel = sampledColor(1000, 411);
  const int saveLocationFrameDelta =
      std::abs(formerSaveLocationFramePixel.red() -
               adjacentSaveLocationPixel.red()) +
      std::abs(formerSaveLocationFramePixel.green() -
               adjacentSaveLocationPixel.green()) +
      std::abs(formerSaveLocationFramePixel.blue() -
               adjacentSaveLocationPixel.blue());
  if (saveLocationFrameDelta > 12) {
    return 275;
  }
  if (window.saveLocationHoveredForTest() ||
      window.saveLocationAddressColorForTest() !=
          QStringLiteral("#a6a6aa")) {
    return 276;
  }
  if (!saveGalleryScreenshot(QStringLiteral("13_display_settings.png"))) {
    return 301;
  }
  window.moveAcquisitionPointerForTest(QPointF(900, 435));
  app.processEvents();
  if (!window.saveLocationHoveredForTest() ||
      !window.interactiveCursorIsPointingForTest() ||
      window.saveLocationAddressColorForTest() !=
          QStringLiteral("#ee2631")) {
    return 277;
  }
  if (!saveGalleryScreenshot(
          QStringLiteral("14_display_settings_save_location_hover.png"))) {
    return 302;
  }
  window.openInfoForTest();
  app.processEvents();
  if (window.saveLocationHoveredForTest() ||
      window.interactiveCursorIsPointingForTest()) {
    return 278;
  }
  window.openSettingsForTest();
  processFor(420);
  window.moveAcquisitionPointerForTest(QPointF(900, 435));
  app.processEvents();
  if (!window.saveLocationHoveredForTest() ||
      !window.interactiveCursorIsPointingForTest()) {
    return 279;
  }
  window.resetPanelAnimationForTest();
  app.processEvents();
  if (window.settingsPanelOpenForTest() ||
      window.saveLocationHoveredForTest() ||
      window.interactiveCursorIsPointingForTest()) {
    return 280;
  }
  window.openSettingsForTest();
  processFor(420);
  if (!window.settingsPanelOpenForTest()) {
    return 281;
  }
  window.moveAcquisitionPointerForTest(QPointF(1119, 157));
  app.processEvents();
  const QColor menuBackground = sampledColor(1068, 275);
  if (menuBackground.lightness() > 80) {
    return 12;
  }
  if (!window.displaySettingForTest(0) || !window.displaySettingForTest(1) ||
      !window.displaySettingForTest(2) || window.displaySettingForTest(3)) {
    qWarning() << "unexpected initial display settings" << window.displaySettingForTest(0)
               << window.displaySettingForTest(1) << window.displaySettingForTest(2)
               << window.displaySettingForTest(3);
    return 13;
  }
  window.clickAcquisitionAtForTest(QPointF(900, 135 + 53 + 19));
  if (window.displaySettingForTest(0)) {
    return 14;
  }
  window.clickAcquisitionAtForTest(QPointF(900, 135 + 53 + 39 + 19));
  if (window.displaySettingForTest(1) || window.displaySettingForTest(2)) {
    return 15;
  }
  window.clickAcquisitionAtForTest(QPointF(900, 135 + 53 + 2 * 39 + 19));
  if (window.displaySettingForTest(2)) {
    return 16;
  }
  window.clickAcquisitionAtForTest(QPointF(900, 135 + 53 + 39 + 19));
  window.clickAcquisitionAtForTest(QPointF(900, 135 + 53 + 2 * 39 + 19));
  if (!window.displaySettingForTest(1) || !window.displaySettingForTest(2)) {
    return 17;
  }
  window.clickAcquisitionAtForTest(QPointF(900, 135 + 53 + 3 * 39 + 19));
  if (window.displaySettingForTest(3)) {
    return 95;
  }
  window.dragAcquisitionPointerForTest(QPointF(819, 393), QPointF(819, 393));
  if (window.overlayOpacityForTest() != 10) {
    return 19;
  }
  window.dragAcquisitionPointerForTest(QPointF(819, 393), QPointF(939, 393));
  if (window.overlayOpacityForTest() != 55) {
    return 20;
  }
  window.installCalibrationModelsForTest();
  window.restartNearEyeProcessorForTest();
  app.processEvents();
  if (window.activeCalibrationModelForTest() != QStringLiteral("未激活")) {
    return 98;
  }
  window.configureBinocularMappingArtifactsForTest(true, false);
  window.restartNearEyeProcessorForTest();
  if (window.hasAnyCalibrationArtifactForTest()) {
    return 100;
  }
  window.configureBinocularMappingArtifactsForTest(false, true);
  window.restartNearEyeProcessorForTest();
  if (window.hasAnyCalibrationArtifactForTest()) {
    return 101;
  }
  window.refreshApplicationLicenseForTest(
      windowTestLicenseExpiryUtc().addDays(-10));
  app.processEvents();
  auto *acquisitionPage =
      window.findChild<QWidget *>(QStringLiteral("acquisitionPage"));
  if (window.applicationLockedForTest() ||
      !window.applicationLicenseWarningTextForTest().isEmpty() ||
      acquisitionPage == nullptr ||
      !acquisitionPage->accessibleDescription().isEmpty()) {
    return 315;
  }
  window.refreshApplicationLicenseForTest(windowTestLicenseExpiryUtc());
  app.processEvents();
  if (!window.applicationLockedForTest() ||
      window.currentPageNameForTest() != QStringLiteral("locked") ||
      window.acquisitionActivationWorkStartedForTest() ||
      !window.applicationLicenseWarningTextForTest().isEmpty() ||
      window.acceptDrops()) {
    return 316;
  }
  if (window.openRecordingForTest(settingsFile)) {
    return 317;
  }
  {
    QTemporaryDir qdir;
    if (!qdir.isValid()) {
      return 318;
    }
    const std::filesystem::path dirPath(qdir.path().toStdWString());
    {
      QFile csvFile(qdir.filePath(QStringLiteral("data.csv")));
      if (!csvFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return 319;
      }
      csvFile.write(
          "frame_index,mapped_gaze_valid,pupil_detected,eye_model_valid,gaze_age_ms\n"
          "0,1,\"1\",\"1\",22.5\n"
          "1,0,\"0\",\"1\",35.0\n");
      csvFile.close();
    }
    const etcap::SessionUsabilityStats u =
        etcap::summarizeDataCsvUsability(dirPath / "data.csv");
    if (!u.available || u.scene_frames != 2 || u.pupil_detected_frames != 1 ||
        u.eye_model_valid_frames != 2 || u.mapped_gaze_valid_frames != 1) {
      return 320;
    }
    etcap::ChannelQualityStats ch;
    ch.channel = "Left Eye";
    ch.backend = "dshow_native";
    ch.grade = "PASS";
    ch.frames = 2400;
    ch.duration = 10.0;
    ch.effective_fps = 240.0;
    ch.expected_fps = 240.0;
    ch.delivery_ratio = 1.0;
    ch.per_sec_min = 239;
    ch.per_sec_max = 241;
    ch.dt_p50_ms = 0.05;
    ch.dt_p95_ms = 16.0;
    ch.dt_max_ms = 16.9;
    ch.bytes_written = 40 * 1024 * 1024;
    ch.write_integrity = true;
    ch.fps_buckets = {240, 240, 239, 241, 240};
    etcap::CalibrationSummaryStats cal;
    cal.valid = true;
    cal.model_id = "gaze_angles_quadratic";
    cal.fit_mean_px = 12.5;
    cal.fit_rms_px = 13.7;
    cal.fit_max_px = 27.2;
    cal.loocv_mean_px = 39.2;
    cal.loocv_p95_px = 77.4;
    cal.loocv_mean_deg = 1.57;
    cal.loocv_p95_deg = 3.15;
    if (!etcap::writeSessionQualityReportHtml(
            dirPath, "pro-v1", "dshow_native", {ch}, &u, &cal)) {
      return 321;
    }
    QFile htmlFile(qdir.filePath(QStringLiteral("quality_report.html")));
    if (!htmlFile.open(QIODevice::ReadOnly)) {
      return 322;
    }
    const QByteArray htmlBytes = htmlFile.readAll();
    if (!htmlBytes.contains("OVERALL GRADE") ||
        !htmlBytes.contains("PASS") ||
        !htmlBytes.contains("<svg") ||
        !htmlBytes.contains("1.57") ||
        !htmlBytes.contains("50.0%")) {
      return 323;
    }
  }
  return 0;
}
