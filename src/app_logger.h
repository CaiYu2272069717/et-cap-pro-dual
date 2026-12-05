#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QJsonObject>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QtMessageHandler>

#include <mutex>
#include <utility>
#include <vector>

namespace etcap {

struct AppLoggerOptions {
  QString logDirectory;
  QString appVersion;
  qint64 maxFileBytes = 5 * 1024 * 1024;
  int maxRetainedFiles = 20;
  bool installQtMessageHandler = true;
  bool installCrashHandler = true;
  bool mirrorToStderr = false;
};

struct UncleanExitInfo {
  bool detected = false;
  qint64 pid = 0;
  QString startedUtc;
  QString appVersion;
  QString logFilePath;
  QString exceptionCode;
  QString crashedUtc;
};

struct SystemEnvironmentSnapshot {
  QString appName;
  QString appVersion;
  QString buildInfo;
  QString osPrettyName;
  QString kernelVersion;
  QString cpuArchitecture;
  int cpuLogicalCores = 0;
  quint64 totalMemoryMb = 0;
  quint64 availableMemoryMb = 0;
  QStringList gpuAdapters;
  QString captureBackend;
  QString inferenceBackend;
  QStringList displays;
  QStringList arguments;
};

struct FeedbackBundleRequest {
  QString outputZipPath;
  QString recordingOutputRoot;
  QString runtimeSummary;
  QString activeKitName;
  QJsonObject extraRuntimeState;
};

struct FeedbackBundleResult {
  bool ok = false;
  QString zipPath;
  QString error;
  int includedFileCount = 0;
  QStringList includedEntries;
};

[[nodiscard]] SystemEnvironmentSnapshot collectSystemEnvironment(
    const QString &appVersion, const QString &captureBackend,
    const QString &inferenceBackend, const QStringList &arguments);

[[nodiscard]] QJsonObject systemEnvironmentToJson(const SystemEnvironmentSnapshot &env);
[[nodiscard]] QString defaultFeedbackZipPath();
[[nodiscard]] QString sanitizeArgumentsForLog(const QStringList &arguments);

[[nodiscard]] bool writeZipArchive(
    const QString &zipPath,
    const std::vector<std::pair<QString, QByteArray>> &entries,
    QString *error = nullptr);

class AppLogger final {
public:
  static AppLogger &instance();

  bool initialize(const AppLoggerOptions &options = {});
  void shutdown();
  [[nodiscard]] bool isInitialized() const;

  void flush();
  void writeLine(QtMsgType type, const QString &category, const QString &message);
  void logStartupEnvironment(const SystemEnvironmentSnapshot &env);

  [[nodiscard]] QString logDirectory() const;
  [[nodiscard]] QString currentLogFilePath() const;
  [[nodiscard]] QStringList currentSessionLogFiles() const;
  [[nodiscard]] QStringList previousSessionLogFiles() const;
  [[nodiscard]] UncleanExitInfo previousUncleanExit() const;

  [[nodiscard]] FeedbackBundleResult createFeedbackBundle(
      const FeedbackBundleRequest &request);

  void recordUnhandledCrashFromSignal(unsigned long exceptionCode,
                                      const void *exceptionAddress);

private:
  AppLogger() = default;
  ~AppLogger();
  AppLogger(const AppLogger &) = delete;
  AppLogger &operator=(const AppLogger &) = delete;

  static void qtMessageHandler(QtMsgType type, const QMessageLogContext &context,
                               const QString &message);

  bool openActiveFileLocked();
  void rotateIfNeededLocked(qint64 incomingBytes);
  void pruneOldLogFilesLocked();
  void writeSentinelLocked(const QString &exceptionCode = {},
                           const QString &crashedUtc = {});
  void removeSentinelLocked();
  [[nodiscard]] QString sentinelFilePathLocked() const;
  [[nodiscard]] QStringList findSessionFilesLocked(const QString &sessionStem) const;

  mutable std::mutex mutex_;
  bool initialized_ = false;
  bool qtHandlerInstalled_ = false;
  bool crashHandlerInstalled_ = false;
  bool mirrorToStderr_ = false;
  QtMessageHandler previousQtHandler_ = nullptr;

  QString logDirectory_;
  QString appVersion_;
  QString sessionStem_;
  QString previousSessionStem_;
  QString activeLogFilePath_;
  QString sessionStartedUtc_;
  qint64 maxFileBytes_ = 5 * 1024 * 1024;
  int maxRetainedFiles_ = 20;
  int rotationPartIndex_ = 0;

  UncleanExitInfo previousUncleanExit_;
  SystemEnvironmentSnapshot lastEnvironment_;
  bool hasLastEnvironment_ = false;

  void *fileHandle_ = nullptr; // QFile* owned internally to keep header light
};

} // namespace etcap
