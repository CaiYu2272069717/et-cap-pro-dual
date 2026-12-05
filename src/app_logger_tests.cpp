#include "app_logger.h"
#include "camera_error_policy.h"
#include "connection_banner_policy.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDebug>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTemporaryDir>

#include <iostream>

namespace {

int fail(int code, const char *message) {
  std::cerr << "FAIL (" << code << "): " << message << std::endl;
  return code;
}

int testCameraErrorPolicy() {
  {
    const auto s = etcap::summarizeCameraError("");
    if (s.hasError() || s.category != etcap::CameraErrorCategory::None) {
      return fail(1, "empty error should be None");
    }
  }
  {
    const auto s = etcap::summarizeCameraError("DEMO MODE");
    if (s.hasError()) {
      return fail(2, "DEMO MODE should not be treated as error");
    }
  }
  {
    const auto s = etcap::summarizeCameraError(
        "Scene first-frame self-check timeout; re-enumerating...");
    if (s.category != etcap::CameraErrorCategory::FirstFrameTimeout ||
        !s.shortText.contains(QStringLiteral("首帧超时")) || !s.isActionableDetail()) {
      return fail(3, "first-frame timeout classification failed");
    }
  }
  {
    const auto s = etcap::summarizeCameraError(
        "No matching MJPG capture mode: Scene (requested 1920x1080@30)");
    if (s.category != etcap::CameraErrorCategory::FormatUnsupported ||
        !s.shortText.contains(QStringLiteral("MJPG"))) {
      return fail(4, "MJPG mode error classification failed");
    }
  }
  {
    const auto s = etcap::summarizeCameraError("BindToObject (HRESULT 0x8007001f)");
    if (s.category != etcap::CameraErrorCategory::InUseOrAccessDenied ||
        !s.shortText.contains(QStringLiteral("占用"))) {
      return fail(5, "0x8007001f busy classification failed");
    }
  }
  {
    const auto s = etcap::summarizeCameraError("IMediaControl::Run (HRESULT 0x80070005)");
    if (s.category != etcap::CameraErrorCategory::InUseOrAccessDenied) {
      return fail(6, "0x80070005 access denied classification failed");
    }
  }
  {
    const auto s = etcap::summarizeCameraError("Scene camera not found (retrying self-check)");
    if (s.category != etcap::CameraErrorCategory::NotFound || s.isActionableDetail()) {
      return fail(7, "not found classification failed");
    }
  }
  {
    const auto s = etcap::summarizeCameraError("Right Eye camera disconnected; retrying...");
    if (s.category != etcap::CameraErrorCategory::Disconnected) {
      return fail(8, "disconnected classification failed");
    }
  }
  {
    const auto s = etcap::summarizeCameraError(
        "ConnectDirect(Camera->Grabber MJPG) (HRESULT 0x80040217)");
    if (s.category != etcap::CameraErrorCategory::BackendFailure ||
        !s.shortText.contains(QStringLiteral("0x80040217"))) {
      return fail(9, "generic backend HRESULT classification failed");
    }
  }
  return 0;
}

int testConnectionBannerWithErrors() {
  if (etcap::missingCameraBannerTextWithErrors(false, false, false, false, "", "", "", true) !=
      QStringLiteral("设备未连接，请检查线缆")) {
    return fail(20, "default all-missing banner mismatch");
  }
  if (!etcap::missingCameraBannerTextWithErrors(true, false, true, false, "", "", "", true)
           .isEmpty()) {
    return fail(21, "all-live banner should be empty");
  }
  const QString timeoutBanner = etcap::missingCameraBannerTextWithErrors(
      true, false, false, false, "", "",
      "Scene first-frame self-check timeout; re-enumerating...", true);
  if (timeoutBanner != QStringLiteral("前视：首帧超时，正在重连")) {
    return fail(22, "scene timeout banner mismatch");
  }
  const QString busyEyeBanner = etcap::missingCameraBannerTextWithErrors(
      false, false, true, false, "BindToObject (HRESULT 0x8007001f)", "", "", true);
  if (busyEyeBanner != QStringLiteral("右近眼：被其他程序占用或无权限")) {
    return fail(23, "pro v1 right-eye busy banner mismatch");
  }
  const QString combinedBanner = etcap::missingCameraBannerTextWithErrors(
      false, false, false, false, "Right Eye camera not found (retrying self-check)", "",
      "No matching MJPG capture mode: Scene", true);
  if (!combinedBanner.contains(QStringLiteral("右近眼")) ||
      !combinedBanner.contains(QStringLiteral("前视")) ||
      !combinedBanner.contains(QStringLiteral("MJPG"))) {
    return fail(24, "combined error banner mismatch");
  }
  return 0;
}

int testLoggerRotationCrashAndFeedbackBundle() {
  QTemporaryDir tempRoot;
  if (!tempRoot.isValid()) {
    return fail(30, "temp dir failed");
  }
  const QString logDir = tempRoot.filePath(QStringLiteral("logs"));
  const QString recRoot = tempRoot.filePath(QStringLiteral("recordings"));
  const QString sessionDir = QDir(recRoot).filePath(QStringLiteral("20261205_120000"));
  if (!QDir().mkpath(sessionDir)) {
    return fail(31, "failed to create mock session dir");
  }
  {
    QFile qr(QDir(sessionDir).filePath(QStringLiteral("quality_report.html")));
    if (!qr.open(QIODevice::WriteOnly)) return fail(32, "write quality_report failed");
    qr.write("<html><body>OK</body></html>");
  }
  {
    // Large/media file that MUST NOT be included in feedback bundle.
    QFile mjpeg(QDir(sessionDir).filePath(QStringLiteral("Scene.mjpeg")));
    if (!mjpeg.open(QIODevice::WriteOnly)) return fail(33, "write mock mjpeg failed");
    mjpeg.write(QByteArray(1024, 'X'));
  }

  // Session 1: verify Qt handler capture + size rotation + clean shutdown.
  auto &logger = etcap::AppLogger::instance();
  etcap::AppLoggerOptions opts1;
  opts1.logDirectory = logDir;
  opts1.appVersion = QStringLiteral("TestVersion 1.0");
  opts1.maxFileBytes = 4096;
  opts1.maxRetainedFiles = 10;
  opts1.installQtMessageHandler = true;
  opts1.installCrashHandler = false;

  if (!logger.initialize(opts1)) {
    return fail(34, "session 1 initialize failed");
  }
  if (logger.previousUncleanExit().detected) {
    return fail(35, "first session should not report unclean exit");
  }
  qInfo("Session1-Marker-Line");
  for (int i = 0; i < 120; ++i) {
    qInfo("Rotation filler line %d - abcdefghijklmnopqrstuvwxyz0123456789", i);
  }
  const QStringList session1Files = logger.currentSessionLogFiles();
  if (session1Files.size() < 2) {
    return fail(36, "size-based rotation did not create a rotated part file");
  }
  const QString sentinelPath = QDir(logDir).filePath(QStringLiteral("session_active.json"));
  if (!QFileInfo::exists(sentinelPath)) {
    return fail(37, "sentinel file missing during active session");
  }
  logger.shutdown();
  if (QFileInfo::exists(sentinelPath)) {
    return fail(38, "sentinel file was not removed on clean shutdown");
  }

  // Simulate an unclean exit sentinel left behind before Session 2.
  {
    QJsonObject fakeCrash;
    fakeCrash.insert(QStringLiteral("pid"), 4242);
    fakeCrash.insert(QStringLiteral("started_utc"), QStringLiteral("2026-12-05T04:00:00.000Z"));
    fakeCrash.insert(QStringLiteral("app_version"), QStringLiteral("TestVersion 1.0"));
    fakeCrash.insert(QStringLiteral("log_file"), session1Files.front());
    fakeCrash.insert(QStringLiteral("exception_code"), QStringLiteral("0xc0000005"));
    QFile sf(sentinelPath);
    if (!sf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
      return fail(39, "failed to write simulated crash sentinel");
    }
    sf.write(QJsonDocument(fakeCrash).toJson());
  }

  // Session 2: detects previous unclean exit + exports feedback bundle.
  etcap::AppLoggerOptions opts2 = opts1;
  opts2.maxFileBytes = 5 * 1024 * 1024;
  if (!logger.initialize(opts2)) {
    return fail(40, "session 2 initialize failed");
  }
  const etcap::UncleanExitInfo crash = logger.previousUncleanExit();
  if (!crash.detected || crash.pid != 4242 ||
      crash.exceptionCode != QStringLiteral("0xc0000005")) {
    logger.shutdown();
    return fail(41, "unclean exit was not detected accurately");
  }
  const etcap::SystemEnvironmentSnapshot env = etcap::collectSystemEnvironment(
      opts2.appVersion, QStringLiteral("DirectShowNative"),
      QStringLiteral("DirectML/ONNXRuntime"),
      {QStringLiteral("app.exe"), QStringLiteral("XDCLAB-KEY-SECRET")});
  logger.logStartupEnvironment(env);
  if (etcap::sanitizeArgumentsForLog(env.arguments).contains(QStringLiteral("SECRET"))) {
    logger.shutdown();
    return fail(42, "license key was not redacted in argument log");
  }
  qWarning("Session2-Warning-Marker");

  etcap::FeedbackBundleRequest req;
  req.outputZipPath = tempRoot.filePath(QStringLiteral("feedback_test.zip"));
  req.recordingOutputRoot = recRoot;
  req.activeKitName = QStringLiteral("Pro V1");
  req.runtimeSummary = QStringLiteral("kit=pro_v1 | scene_has_frame=0");
  const etcap::FeedbackBundleResult bundle = logger.createFeedbackBundle(req);
  logger.shutdown();

  if (!bundle.ok || !QFileInfo::exists(bundle.zipPath)) {
    return fail(43, "feedback bundle creation failed");
  }
  bool hasCurrentLog = false;
  bool hasPrevLog = false;
  bool hasSystemInfo = false;
  bool hasQualityReport = false;
  bool hasMjpeg = false;
  for (const QString &entry : bundle.includedEntries) {
    if (entry.startsWith(QStringLiteral("logs/current/"))) hasCurrentLog = true;
    if (entry.startsWith(QStringLiteral("logs/previous/"))) hasPrevLog = true;
    if (entry == QStringLiteral("system_info.json")) hasSystemInfo = true;
    if (entry.endsWith(QStringLiteral("quality_report.html"))) hasQualityReport = true;
    if (entry.endsWith(QStringLiteral(".mjpeg"))) hasMjpeg = true;
  }
  if (!hasCurrentLog || !hasPrevLog || !hasSystemInfo || !hasQualityReport || hasMjpeg) {
    return fail(44, "feedback bundle entries mismatch");
  }

  QFile zipFile(bundle.zipPath);
  if (!zipFile.open(QIODevice::ReadOnly)) {
    return fail(45, "could not reopen feedback zip");
  }
  const QByteArray zipBytes = zipFile.readAll();
  if (zipBytes.size() < 64 || !zipBytes.startsWith(QByteArrayLiteral("PK\x03\x04")) ||
      !zipBytes.contains(QByteArrayLiteral("PK\x05\x06"))) {
    return fail(46, "generated file does not have valid PKZIP headers");
  }
  return 0;
}

} // namespace

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  app.setApplicationName(QStringLiteral("AppLoggerTests"));
  if (const int rc = testCameraErrorPolicy(); rc != 0) return rc;
  if (const int rc = testConnectionBannerWithErrors(); rc != 0) return rc;
  if (const int rc = testLoggerRotationCrashAndFeedbackBundle(); rc != 0) return rc;
  return 0;
}
