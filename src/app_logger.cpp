#include "app_logger.h"

#include "xdc_container.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QStandardPaths>
#include <QtCore/QSysInfo>
#include <QtCore/QThread>
#include <QtGui/QGuiApplication>
#include <QtGui/QScreen>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dxgi.h>
#include <wrl/client.h>
#endif

namespace etcap {
namespace {

constexpr auto kSentinelFileName = "session_active.json";
constexpr qint64 kMaxMetadataEntryBytes = 2 * 1024 * 1024;

#ifdef _WIN32
LPTOP_LEVEL_EXCEPTION_FILTER gPreviousUnhandledFilter = nullptr;

LONG WINAPI appUnhandledExceptionFilter(EXCEPTION_POINTERS *exceptionInfo) {
  const unsigned long code =
      (exceptionInfo != nullptr && exceptionInfo->ExceptionRecord != nullptr)
          ? exceptionInfo->ExceptionRecord->ExceptionCode
          : 0UL;
  const void *address =
      (exceptionInfo != nullptr && exceptionInfo->ExceptionRecord != nullptr)
          ? exceptionInfo->ExceptionRecord->ExceptionAddress
          : nullptr;
  AppLogger::instance().recordUnhandledCrashFromSignal(code, address);
  if (gPreviousUnhandledFilter != nullptr) {
    return gPreviousUnhandledFilter(exceptionInfo);
  }
  return EXCEPTION_CONTINUE_SEARCH;
}

QStringList enumerateWindowsGpuAdapters() {
  QStringList adapters;
  Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
  if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) || !factory) {
    return adapters;
  }
  for (UINT index = 0;; ++index) {
    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
    if (factory->EnumAdapters1(index, &adapter) == DXGI_ERROR_NOT_FOUND) {
      break;
    }
    if (!adapter) {
      continue;
    }
    DXGI_ADAPTER_DESC1 desc{};
    if (FAILED(adapter->GetDesc1(&desc))) {
      continue;
    }
    const QString name = QString::fromWCharArray(desc.Description).trimmed();
    const quint64 vramMb = static_cast<quint64>(desc.DedicatedVideoMemory) / (1024ULL * 1024ULL);
    const bool software = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
    adapters.push_back(
        QStringLiteral("%1 (VID:%2 PID:%3, VRAM:%4MB%5)")
            .arg(name.isEmpty() ? QStringLiteral("Unknown GPU") : name)
            .arg(desc.VendorId, 4, 16, QLatin1Char('0'))
            .arg(desc.DeviceId, 4, 16, QLatin1Char('0'))
            .arg(vramMb)
            .arg(software ? QStringLiteral(", Software") : QString()));
  }
  return adapters;
}

void queryWindowsMemoryMb(quint64 *totalMb, quint64 *availMb) {
  MEMORYSTATUSEX status{};
  status.dwLength = sizeof(status);
  if (GlobalMemoryStatusEx(&status)) {
    if (totalMb != nullptr) {
      *totalMb = static_cast<quint64>(status.ullTotalPhys) / (1024ULL * 1024ULL);
    }
    if (availMb != nullptr) {
      *availMb = static_cast<quint64>(status.ullAvailPhys) / (1024ULL * 1024ULL);
    }
  }
}
#endif

const char *levelTag(QtMsgType type) {
  switch (type) {
  case QtDebugMsg:
    return "DEBUG";
  case QtInfoMsg:
    return "INFO ";
  case QtWarningMsg:
    return "WARN ";
  case QtCriticalMsg:
    return "ERROR";
  case QtFatalMsg:
    return "FATAL";
  }
  return "INFO ";
}

QString currentThreadTag() {
#ifdef _WIN32
  return QString::number(static_cast<unsigned long>(GetCurrentThreadId()));
#else
  return QString::number(reinterpret_cast<quintptr>(QThread::currentThreadId()), 16);
#endif
}

QString extractSessionStemFromLogFileName(const QString &fileName) {
  if (!fileName.startsWith(QStringLiteral("xdclab_")) ||
      !fileName.endsWith(QStringLiteral(".log"))) {
    return {};
  }
  QString stem = fileName.left(fileName.size() - 4);
  const int partPos = stem.indexOf(QStringLiteral(".part"));
  if (partPos > 0) {
    stem = stem.left(partPos);
  }
  return stem;
}

quint32 computeCrc32(const QByteArray &data) {
  static const std::array<quint32, 256> kTable = [] {
    std::array<quint32, 256> table{};
    for (quint32 i = 0; i < 256; ++i) {
      quint32 c = i;
      for (int bit = 0; bit < 8; ++bit) {
        c = (c & 1U) ? (0xEDB88320U ^ (c >> 1U)) : (c >> 1U);
      }
      table[i] = c;
    }
    return table;
  }();

  quint32 crc = 0xFFFFFFFFU;
  for (const char ch : data) {
    const quint8 byte = static_cast<quint8>(ch);
    crc = kTable[(crc ^ byte) & 0xFFU] ^ (crc >> 8U);
  }
  return crc ^ 0xFFFFFFFFU;
}

void appendU16Le(QByteArray &out, quint16 value) {
  out.append(static_cast<char>(value & 0xFFU));
  out.append(static_cast<char>((value >> 8U) & 0xFFU));
}

void appendU32Le(QByteArray &out, quint32 value) {
  out.append(static_cast<char>(value & 0xFFU));
  out.append(static_cast<char>((value >> 8U) & 0xFFU));
  out.append(static_cast<char>((value >> 16U) & 0xFFU));
  out.append(static_cast<char>((value >> 24U) & 0xFFU));
}

std::pair<quint16, quint16> currentDosTimeDate() {
  const QDateTime now = QDateTime::currentDateTime();
  const QDate d = now.date();
  const QTime t = now.time();
  const int year = std::clamp(d.year() - 1980, 0, 127);
  const quint16 dosDate = static_cast<quint16>((year << 9) | (d.month() << 5) | d.day());
  const quint16 dosTime =
      static_cast<quint16>((t.hour() << 11) | (t.minute() << 5) | (t.second() / 2));
  return {dosTime, dosDate};
}

bool isMetadataFileName(const QString &fileName) {
  const QString lower = fileName.toLower();
  return lower.endsWith(QStringLiteral(".json")) ||
         lower.endsWith(QStringLiteral(".html")) ||
         lower.endsWith(QStringLiteral(".yaml")) ||
         lower.endsWith(QStringLiteral(".yml")) ||
         lower.endsWith(QStringLiteral(".txt")) ||
         lower.endsWith(QStringLiteral(".log"));
}

void collectLatestSessionMetadata(
    const QString &recordingOutputRoot,
    std::vector<std::pair<QString, QByteArray>> &entries) {
  if (recordingOutputRoot.isEmpty() || !QFileInfo(recordingOutputRoot).isDir()) {
    return;
  }

  QFileInfo latestSessionDir;
  QFileInfo latestXdcFile;

  QDir rootDir(recordingOutputRoot);
  const QFileInfoList topEntries =
      rootDir.entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot, QDir::Time);
  for (const QFileInfo &entry : topEntries) {
    if (entry.isDir()) {
      if (!latestSessionDir.exists() || entry.lastModified() > latestSessionDir.lastModified()) {
        latestSessionDir = entry;
      }
      QDir subDir(entry.absoluteFilePath());
      const QFileInfoList subXdc =
          subDir.entryInfoList({QStringLiteral("*.xdc")}, QDir::Files, QDir::Time);
      if (!subXdc.isEmpty() &&
          (!latestXdcFile.exists() || subXdc.front().lastModified() > latestXdcFile.lastModified())) {
        latestXdcFile = subXdc.front();
      }
    } else if (entry.suffix().compare(QStringLiteral("xdc"), Qt::CaseInsensitive) == 0) {
      if (!latestXdcFile.exists() || entry.lastModified() > latestXdcFile.lastModified()) {
        latestXdcFile = entry;
      }
    }
  }

  QJsonObject summary;
  summary.insert(QStringLiteral("recording_output_root"), recordingOutputRoot);

  QFileInfo targetDir = latestSessionDir;
  if (latestXdcFile.exists() &&
      (!targetDir.exists() || latestXdcFile.lastModified() > targetDir.lastModified())) {
    if (latestXdcFile.dir().absolutePath() != rootDir.absolutePath()) {
      targetDir = QFileInfo(latestXdcFile.dir().absolutePath());
    }
  }

  if (targetDir.exists() && targetDir.isDir()) {
    summary.insert(QStringLiteral("latest_session_dir"), targetDir.absoluteFilePath());
    summary.insert(QStringLiteral("latest_session_modified_utc"),
                   targetDir.lastModified().toUTC().toString(Qt::ISODateWithMs));

    QJsonArray filesJson;
    QDirIterator it(targetDir.absoluteFilePath(), QDir::Files, QDirIterator::Subdirectories);
    const QDir base(targetDir.absoluteFilePath());
    int collectedMetadataFiles = 0;
    while (it.hasNext()) {
      const QFileInfo fi(it.next());
      const QString rel = base.relativeFilePath(fi.absoluteFilePath()).replace(QLatin1Char('\\'), QLatin1Char('/'));
      QJsonObject fObj;
      fObj.insert(QStringLiteral("path"), rel);
      fObj.insert(QStringLiteral("size_bytes"), fi.size());
      fObj.insert(QStringLiteral("modified_utc"), fi.lastModified().toUTC().toString(Qt::ISODateWithMs));
      filesJson.append(fObj);

      if (isMetadataFileName(fi.fileName()) && fi.size() <= kMaxMetadataEntryBytes &&
          collectedMetadataFiles < 12) {
        QFile f(fi.absoluteFilePath());
        if (f.open(QIODevice::ReadOnly)) {
          entries.emplace_back(QStringLiteral("latest_session/") + rel, f.readAll());
          ++collectedMetadataFiles;
        }
      }
    }
    summary.insert(QStringLiteral("files"), filesJson);
  }

  if (latestXdcFile.exists() && latestXdcFile.isFile()) {
    summary.insert(QStringLiteral("latest_xdc_path"), latestXdcFile.absoluteFilePath());
    summary.insert(QStringLiteral("latest_xdc_size_bytes"), latestXdcFile.size());
    summary.insert(QStringLiteral("latest_xdc_modified_utc"),
                   latestXdcFile.lastModified().toUTC().toString(Qt::ISODateWithMs));
    XdcArchive archive;
    QString xdcError;
    if (archive.open(std::filesystem::path(latestXdcFile.absoluteFilePath().toStdWString()),
                     &xdcError)) {
      const QJsonObject manifest = archive.manifest();
      if (!manifest.isEmpty()) {
        entries.emplace_back(
            QStringLiteral("latest_session/xdc_manifest.json"),
            QJsonDocument(manifest).toJson(QJsonDocument::Indented));
      }
      if (archive.entrySize(QByteArrayLiteral("active_mapping.json")) > 0 &&
          archive.entrySize(QByteArrayLiteral("active_mapping.json")) <=
              static_cast<quint64>(kMaxMetadataEntryBytes)) {
        const QByteArray mappingBytes = archive.readEntry(QByteArrayLiteral("active_mapping.json"));
        if (!mappingBytes.isEmpty()) {
          entries.emplace_back(QStringLiteral("latest_session/xdc_active_mapping.json"),
                               mappingBytes);
        }
      }
      archive.close();
    } else if (!xdcError.isEmpty()) {
      summary.insert(QStringLiteral("latest_xdc_read_error"), xdcError);
    }
  }

  entries.emplace_back(
      QStringLiteral("latest_session/session_summary.json"),
      QJsonDocument(summary).toJson(QJsonDocument::Indented));
}

} // namespace

QString sanitizeArgumentsForLog(const QStringList &arguments) {
  QStringList sanitized;
  sanitized.reserve(arguments.size());
  for (const QString &arg : arguments) {
    if (arg.contains(QStringLiteral("XDCLAB-KEY-"), Qt::CaseInsensitive)) {
      sanitized.push_back(QStringLiteral("<redacted-license-key>"));
    } else {
      sanitized.push_back(arg);
    }
  }
  return sanitized.join(QLatin1Char(' '));
}

SystemEnvironmentSnapshot collectSystemEnvironment(
    const QString &appVersion, const QString &captureBackend,
    const QString &inferenceBackend, const QStringList &arguments) {
  SystemEnvironmentSnapshot env;
  env.appName = QCoreApplication::applicationName().isEmpty()
                    ? QStringLiteral("XDCLAB Eye Tracking")
                    : QCoreApplication::applicationName();
  env.appVersion = appVersion;
  env.buildInfo = QStringLiteral("%1 %2").arg(QStringLiteral(__DATE__), QStringLiteral(__TIME__));
  env.osPrettyName = QSysInfo::prettyProductName();
  env.kernelVersion = QSysInfo::kernelVersion();
  env.cpuArchitecture = QSysInfo::currentCpuArchitecture();
  env.cpuLogicalCores = QThread::idealThreadCount();
  env.captureBackend = captureBackend;
  env.inferenceBackend = inferenceBackend;
  env.arguments = arguments;

#ifdef _WIN32
  queryWindowsMemoryMb(&env.totalMemoryMb, &env.availableMemoryMb);
  env.gpuAdapters = enumerateWindowsGpuAdapters();
#endif

  if (qobject_cast<QGuiApplication *>(QCoreApplication::instance()) != nullptr) {
    const QList<QScreen *> screens = QGuiApplication::screens();
    for (int i = 0; i < screens.size(); ++i) {
      const QScreen *screen = screens.at(i);
      if (screen == nullptr) {
        continue;
      }
      const QRect g = screen->geometry();
      env.displays.push_back(
          QStringLiteral("Screen#%1 %2 (%3x%4 @ %5,%6, dpr=%7, %8Hz)")
              .arg(i + 1)
              .arg(screen->name())
              .arg(g.width())
              .arg(g.height())
              .arg(g.x())
              .arg(g.y())
              .arg(screen->devicePixelRatio(), 0, 'f', 2)
              .arg(screen->refreshRate(), 0, 'f', 1));
    }
  }
  return env;
}

QJsonObject systemEnvironmentToJson(const SystemEnvironmentSnapshot &env) {
  QJsonObject obj;
  obj.insert(QStringLiteral("app_name"), env.appName);
  obj.insert(QStringLiteral("app_version"), env.appVersion);
  obj.insert(QStringLiteral("build_info"), env.buildInfo);
  obj.insert(QStringLiteral("os_pretty_name"), env.osPrettyName);
  obj.insert(QStringLiteral("kernel_version"), env.kernelVersion);
  obj.insert(QStringLiteral("cpu_architecture"), env.cpuArchitecture);
  obj.insert(QStringLiteral("cpu_logical_cores"), env.cpuLogicalCores);
  obj.insert(QStringLiteral("total_memory_mb"), static_cast<qint64>(env.totalMemoryMb));
  obj.insert(QStringLiteral("available_memory_mb"), static_cast<qint64>(env.availableMemoryMb));
  obj.insert(QStringLiteral("capture_backend"), env.captureBackend);
  obj.insert(QStringLiteral("inference_backend"), env.inferenceBackend);
  obj.insert(QStringLiteral("gpu_adapters"), QJsonArray::fromStringList(env.gpuAdapters));
  obj.insert(QStringLiteral("displays"), QJsonArray::fromStringList(env.displays));
  obj.insert(QStringLiteral("arguments"), sanitizeArgumentsForLog(env.arguments));
  return obj;
}

QString defaultFeedbackZipPath() {
  QString baseDir = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
  if (baseDir.isEmpty()) {
    baseDir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
  }
  if (baseDir.isEmpty()) {
    baseDir = QDir::homePath();
  }
  const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"));
  return QDir(baseDir).filePath(QStringLiteral("XDCLAB_Feedback_%1.zip").arg(stamp));
}

bool writeZipArchive(const QString &zipPath,
                     const std::vector<std::pair<QString, QByteArray>> &entries,
                     QString *error) {
  if (zipPath.isEmpty()) {
    if (error != nullptr) {
      *error = QStringLiteral("输出压缩包路径为空");
    }
    return false;
  }

  const QFileInfo outInfo(zipPath);
  if (!QDir().mkpath(outInfo.absolutePath())) {
    if (error != nullptr) {
      *error = QStringLiteral("无法创建输出目录：%1").arg(outInfo.absolutePath());
    }
    return false;
  }

  QFile file(zipPath);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (error != nullptr) {
      *error = QStringLiteral("%1 (%2)").arg(file.errorString(), QDir::toNativeSeparators(zipPath));
    }
    return false;
  }

  const auto [dosTime, dosDate] = currentDosTimeDate();
  QByteArray centralDirectory;
  quint32 offset = 0;

  for (const auto &[rawName, rawData] : entries) {
    QString normalizedName = rawName;
    normalizedName.replace(QLatin1Char('\\'), QLatin1Char('/'));
    while (normalizedName.startsWith(QLatin1Char('/'))) {
      normalizedName.remove(0, 1);
    }
    const QByteArray nameUtf8 = normalizedName.toUtf8();
    const quint32 crc = computeCrc32(rawData);
    const quint32 uncompressedSize = static_cast<quint32>(rawData.size());

    quint16 method = 0;
    QByteArray payload = rawData;
    if (rawData.size() > 64) {
      const QByteArray zlibWrapped = qCompress(rawData, 6);
      // qCompress format: 4-byte BE length + 2-byte zlib header + raw deflate + 4-byte Adler32
      if (zlibWrapped.size() > 10 &&
          (static_cast<quint8>(zlibWrapped.at(4)) & 0x0FU) == 8U &&
          (static_cast<quint8>(zlibWrapped.at(5)) & 0x20U) == 0U) {
        const QByteArray rawDeflate = zlibWrapped.mid(6, zlibWrapped.size() - 10);
        if (rawDeflate.size() < rawData.size()) {
          method = 8;
          payload = rawDeflate;
        }
      }
    }
    const quint32 compressedSize = static_cast<quint32>(payload.size());
    const quint16 flags = 0x0800U; // UTF-8 filename

    QByteArray localHeader;
    localHeader.reserve(30 + nameUtf8.size());
    appendU32Le(localHeader, 0x04034B50U);
    appendU16Le(localHeader, 20U);
    appendU16Le(localHeader, flags);
    appendU16Le(localHeader, method);
    appendU16Le(localHeader, dosTime);
    appendU16Le(localHeader, dosDate);
    appendU32Le(localHeader, crc);
    appendU32Le(localHeader, compressedSize);
    appendU32Le(localHeader, uncompressedSize);
    appendU16Le(localHeader, static_cast<quint16>(nameUtf8.size()));
    appendU16Le(localHeader, 0U);
    localHeader.append(nameUtf8);

    if (file.write(localHeader) != localHeader.size() ||
        (!payload.isEmpty() && file.write(payload) != payload.size())) {
      if (error != nullptr) {
        *error = QStringLiteral("写入数据失败：%1 (%2)")
                     .arg(file.errorString(), QDir::toNativeSeparators(zipPath));
      }
      file.close();
      QFile::remove(zipPath);
      return false;
    }

    appendU32Le(centralDirectory, 0x02014B50U);
    appendU16Le(centralDirectory, 0x0314U);
    appendU16Le(centralDirectory, 20U);
    appendU16Le(centralDirectory, flags);
    appendU16Le(centralDirectory, method);
    appendU16Le(centralDirectory, dosTime);
    appendU16Le(centralDirectory, dosDate);
    appendU32Le(centralDirectory, crc);
    appendU32Le(centralDirectory, compressedSize);
    appendU32Le(centralDirectory, uncompressedSize);
    appendU16Le(centralDirectory, static_cast<quint16>(nameUtf8.size()));
    appendU16Le(centralDirectory, 0U);
    appendU16Le(centralDirectory, 0U);
    appendU16Le(centralDirectory, 0U);
    appendU16Le(centralDirectory, 0U);
    appendU32Le(centralDirectory, 0U);
    appendU32Le(centralDirectory, offset);
    centralDirectory.append(nameUtf8);

    offset += static_cast<quint32>(localHeader.size() + payload.size());
  }

  const quint32 centralDirOffset = offset;
  const quint32 centralDirSize = static_cast<quint32>(centralDirectory.size());
  const quint16 entryCount = static_cast<quint16>(entries.size());

  QByteArray endOfCentralDir;
  endOfCentralDir.reserve(22);
  appendU32Le(endOfCentralDir, 0x06054B50U);
  appendU16Le(endOfCentralDir, 0U);
  appendU16Le(endOfCentralDir, 0U);
  appendU16Le(endOfCentralDir, entryCount);
  appendU16Le(endOfCentralDir, entryCount);
  appendU32Le(endOfCentralDir, centralDirSize);
  appendU32Le(endOfCentralDir, centralDirOffset);
  appendU16Le(endOfCentralDir, 0U);

  if ((!centralDirectory.isEmpty() &&
       file.write(centralDirectory) != centralDirectory.size()) ||
      file.write(endOfCentralDir) != endOfCentralDir.size() || !file.flush()) {
    if (error != nullptr) {
      *error = QStringLiteral("写入结尾失败：%1 (%2)")
                   .arg(file.errorString(), QDir::toNativeSeparators(zipPath));
    }
    file.close();
    QFile::remove(zipPath);
    return false;
  }
  file.close();
  return true;
}

AppLogger &AppLogger::instance() {
  static AppLogger singleton;
  return singleton;
}

AppLogger::~AppLogger() { shutdown(); }

QString AppLogger::sentinelFilePathLocked() const {
  return QDir(logDirectory_).filePath(QString::fromLatin1(kSentinelFileName));
}

QStringList AppLogger::findSessionFilesLocked(const QString &sessionStem) const {
  if (sessionStem.isEmpty() || logDirectory_.isEmpty()) {
    return {};
  }
  QDir dir(logDirectory_);
  const QFileInfoList candidates = dir.entryInfoList(
      {sessionStem + QStringLiteral("*.log")}, QDir::Files, QDir::Name);
  QStringList paths;
  for (const QFileInfo &fi : candidates) {
    paths.push_back(fi.absoluteFilePath());
  }
  return paths;
}

void AppLogger::writeSentinelLocked(const QString &exceptionCode,
                                    const QString &crashedUtc) {
  if (logDirectory_.isEmpty()) {
    return;
  }
  QJsonObject sentinel;
  sentinel.insert(QStringLiteral("pid"), QCoreApplication::applicationPid());
  sentinel.insert(QStringLiteral("started_utc"), sessionStartedUtc_);
  sentinel.insert(QStringLiteral("app_version"), appVersion_);
  sentinel.insert(QStringLiteral("log_file"), activeLogFilePath_);
  if (!exceptionCode.isEmpty()) {
    sentinel.insert(QStringLiteral("exception_code"), exceptionCode);
  }
  if (!crashedUtc.isEmpty()) {
    sentinel.insert(QStringLiteral("crashed_utc"), crashedUtc);
  }
  QFile f(sentinelFilePathLocked());
  if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    f.write(QJsonDocument(sentinel).toJson(QJsonDocument::Indented));
    f.flush();
    f.close();
  }
}

void AppLogger::removeSentinelLocked() {
  if (logDirectory_.isEmpty()) {
    return;
  }
  QFile::remove(sentinelFilePathLocked());
}

bool AppLogger::openActiveFileLocked() {
  auto *existing = static_cast<QFile *>(fileHandle_);
  if (existing != nullptr) {
    existing->flush();
    existing->close();
    delete existing;
    fileHandle_ = nullptr;
  }
  auto *file = new QFile(activeLogFilePath_);
  if (!file->open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
    delete file;
    return false;
  }
  fileHandle_ = file;
  return true;
}

void AppLogger::rotateIfNeededLocked(qint64 incomingBytes) {
  auto *file = static_cast<QFile *>(fileHandle_);
  if (file == nullptr || maxFileBytes_ <= 0) {
    return;
  }
  if (file->size() + incomingBytes <= maxFileBytes_) {
    return;
  }
  file->flush();
  file->close();
  delete file;
  fileHandle_ = nullptr;

  ++rotationPartIndex_;
  const QString rotatedPath = QDir(logDirectory_)
                                  .filePath(QStringLiteral("%1.part%2.log")
                                                .arg(sessionStem_)
                                                .arg(rotationPartIndex_));
  QFile::remove(rotatedPath);
  QFile::rename(activeLogFilePath_, rotatedPath);
  (void)openActiveFileLocked();
  pruneOldLogFilesLocked();
}

void AppLogger::pruneOldLogFilesLocked() {
  if (maxRetainedFiles_ <= 0 || logDirectory_.isEmpty()) {
    return;
  }
  QDir dir(logDirectory_);
  const QFileInfoList files =
      dir.entryInfoList({QStringLiteral("xdclab_*.log")}, QDir::Files, QDir::Time);
  for (int i = maxRetainedFiles_; i < files.size(); ++i) {
    const QString path = files.at(i).absoluteFilePath();
    if (path != activeLogFilePath_) {
      QFile::remove(path);
    }
  }
}

bool AppLogger::initialize(const AppLoggerOptions &options) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (initialized_) {
    return true;
  }

  logDirectory_ = options.logDirectory;
  if (logDirectory_.isEmpty()) {
    QString base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (base.isEmpty()) {
      base = QDir::tempPath();
    }
    logDirectory_ = QDir(base).filePath(QStringLiteral("logs"));
  }
  if (!QDir().mkpath(logDirectory_)) {
    return false;
  }

  appVersion_ = options.appVersion;
  maxFileBytes_ = std::max<qint64>(4096, options.maxFileBytes);
  maxRetainedFiles_ = std::max(2, options.maxRetainedFiles);
  mirrorToStderr_ = options.mirrorToStderr;
  rotationPartIndex_ = 0;
  previousUncleanExit_ = {};
  previousSessionStem_.clear();

  // Discover previous session log stem BEFORE creating the new session log file.
  {
    QDir dir(logDirectory_);
    const QFileInfoList existingLogs =
        dir.entryInfoList({QStringLiteral("xdclab_*.log")}, QDir::Files, QDir::Time);
    if (!existingLogs.isEmpty()) {
      previousSessionStem_ = extractSessionStemFromLogFileName(existingLogs.front().fileName());
    }
  }

  // Detect unclean exit from previous run via sentinel file.
  {
    QFile sentinelFile(sentinelFilePathLocked());
    if (sentinelFile.exists() && sentinelFile.open(QIODevice::ReadOnly)) {
      const QJsonDocument doc = QJsonDocument::fromJson(sentinelFile.readAll());
      sentinelFile.close();
      previousUncleanExit_.detected = true;
      if (doc.isObject()) {
        const QJsonObject obj = doc.object();
        previousUncleanExit_.pid = obj.value(QStringLiteral("pid")).toInteger();
        previousUncleanExit_.startedUtc = obj.value(QStringLiteral("started_utc")).toString();
        previousUncleanExit_.appVersion = obj.value(QStringLiteral("app_version")).toString();
        previousUncleanExit_.logFilePath = obj.value(QStringLiteral("log_file")).toString();
        previousUncleanExit_.exceptionCode = obj.value(QStringLiteral("exception_code")).toString();
        previousUncleanExit_.crashedUtc = obj.value(QStringLiteral("crashed_utc")).toString();
        if (previousSessionStem_.isEmpty() && !previousUncleanExit_.logFilePath.isEmpty()) {
          previousSessionStem_ =
              extractSessionStemFromLogFileName(QFileInfo(previousUncleanExit_.logFilePath).fileName());
        }
      }
    }
  }

  const QDateTime nowUtc = QDateTime::currentDateTimeUtc();
  sessionStartedUtc_ = nowUtc.toString(Qt::ISODateWithMs);
  const QString stamp =
      QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss_zzz"));
  const qint64 pid = QCoreApplication::applicationPid();
  QString candidateStem = QStringLiteral("xdclab_%1_pid%2").arg(stamp).arg(pid);
  int suffix = 1;
  while (QFileInfo::exists(QDir(logDirectory_).filePath(candidateStem + QStringLiteral(".log"))) ||
         candidateStem == previousSessionStem_) {
    candidateStem = QStringLiteral("xdclab_%1_pid%2_%3").arg(stamp).arg(pid).arg(suffix++);
  }
  sessionStem_ = candidateStem;
  activeLogFilePath_ = QDir(logDirectory_).filePath(sessionStem_ + QStringLiteral(".log"));

  if (!openActiveFileLocked()) {
    return false;
  }

  writeSentinelLocked();
  pruneOldLogFilesLocked();
  initialized_ = true;

  if (options.installQtMessageHandler) {
    previousQtHandler_ = qInstallMessageHandler(&AppLogger::qtMessageHandler);
    qtHandlerInstalled_ = true;
  }
#ifdef _WIN32
  if (options.installCrashHandler) {
    gPreviousUnhandledFilter = SetUnhandledExceptionFilter(&appUnhandledExceptionFilter);
    crashHandlerInstalled_ = true;
  }
#endif

  // Write session header directly without re-entering lock.
  if (auto *file = static_cast<QFile *>(fileHandle_)) {
    const QString header =
        QStringLiteral("==================== SESSION START (%1, pid=%2, version=%3) ====================\n")
            .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz")))
            .arg(pid)
            .arg(appVersion_.isEmpty() ? QStringLiteral("unknown") : appVersion_);
    file->write(header.toUtf8());
    if (previousUncleanExit_.detected) {
      const QString warn =
          QStringLiteral("%1 [WARN ] [app] Previous session exited abnormally (pid=%2, started=%3, exception=%4, log=%5)\n")
              .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz")))
              .arg(previousUncleanExit_.pid)
              .arg(previousUncleanExit_.startedUtc)
              .arg(previousUncleanExit_.exceptionCode.isEmpty()
                       ? QStringLiteral("none/terminated")
                       : previousUncleanExit_.exceptionCode)
              .arg(previousUncleanExit_.logFilePath);
      file->write(warn.toUtf8());
    }
    file->flush();
  }
  return true;
}

void AppLogger::shutdown() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!initialized_) {
    return;
  }

  if (auto *file = static_cast<QFile *>(fileHandle_)) {
    const QString footer =
        QStringLiteral("==================== SESSION CLEAN EXIT (%1) ====================\n")
            .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz")));
    file->write(footer.toUtf8());
    file->flush();
    file->close();
    delete file;
    fileHandle_ = nullptr;
  }

  removeSentinelLocked();

  if (qtHandlerInstalled_) {
    qInstallMessageHandler(previousQtHandler_);
    previousQtHandler_ = nullptr;
    qtHandlerInstalled_ = false;
  }
#ifdef _WIN32
  if (crashHandlerInstalled_) {
    SetUnhandledExceptionFilter(gPreviousUnhandledFilter);
    gPreviousUnhandledFilter = nullptr;
    crashHandlerInstalled_ = false;
  }
#endif
  initialized_ = false;
}

bool AppLogger::isInitialized() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return initialized_;
}

void AppLogger::flush() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (auto *file = static_cast<QFile *>(fileHandle_)) {
    file->flush();
  }
}

void AppLogger::writeLine(QtMsgType type, const QString &category, const QString &message) {
  const QString timestamp =
      QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
  const QString cat = category.isEmpty() ? QStringLiteral("default") : category;
  QString cleanMsg = message;
  cleanMsg.replace(QLatin1Char('\r'), QLatin1Char(' '));
  cleanMsg.replace(QLatin1Char('\n'), QStringLiteral(" | "));
  const QString formatted =
      QStringLiteral("%1 [%2] [tid:%3] [%4] %5\n")
          .arg(timestamp, QString::fromLatin1(levelTag(type)), currentThreadTag(), cat, cleanMsg);
  const QByteArray bytes = formatted.toUtf8();

  bool mirrorStderr = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    mirrorStderr = mirrorToStderr_;
    if (initialized_) {
      rotateIfNeededLocked(bytes.size());
      if (auto *file = static_cast<QFile *>(fileHandle_)) {
        file->write(bytes);
        file->flush();
      }
    }
  }

  if (mirrorStderr || type == QtWarningMsg || type == QtCriticalMsg || type == QtFatalMsg) {
    std::fwrite(bytes.constData(), 1, static_cast<std::size_t>(bytes.size()), stderr);
    std::fflush(stderr);
  }
#ifdef _WIN32
  if (IsDebuggerPresent()) {
    OutputDebugStringW(reinterpret_cast<LPCWSTR>(formatted.utf16()));
  }
#endif
}

void AppLogger::qtMessageHandler(QtMsgType type, const QMessageLogContext &context,
                                 const QString &message) {
  const QString category =
      (context.category != nullptr && context.category[0] != '\0')
          ? QString::fromUtf8(context.category)
          : QStringLiteral("qt");
  AppLogger::instance().writeLine(type, category, message);
  if (type == QtFatalMsg) {
    std::abort();
  }
}

void AppLogger::logStartupEnvironment(const SystemEnvironmentSnapshot &env) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    lastEnvironment_ = env;
    hasLastEnvironment_ = true;
  }
  writeLine(QtInfoMsg, QStringLiteral("env"),
            QStringLiteral("App=%1 | Version=%2 | Build=%3")
                .arg(env.appName, env.appVersion, env.buildInfo));
  writeLine(QtInfoMsg, QStringLiteral("env"),
            QStringLiteral("OS=%1 | Kernel=%2 | Arch=%3 | CPU=%4 cores | RAM=%5/%6 MB")
                .arg(env.osPrettyName, env.kernelVersion, env.cpuArchitecture)
                .arg(env.cpuLogicalCores)
                .arg(env.availableMemoryMb)
                .arg(env.totalMemoryMb));
  writeLine(QtInfoMsg, QStringLiteral("env"),
            QStringLiteral("CaptureBackend=%1 | InferenceBackend=%2")
                .arg(env.captureBackend, env.inferenceBackend));
  if (env.gpuAdapters.isEmpty()) {
    writeLine(QtInfoMsg, QStringLiteral("env"), QStringLiteral("GPU=none/unavailable"));
  } else {
    for (int i = 0; i < env.gpuAdapters.size(); ++i) {
      writeLine(QtInfoMsg, QStringLiteral("env"),
                QStringLiteral("GPU[%1]=%2").arg(i).arg(env.gpuAdapters.at(i)));
    }
  }
  for (const QString &display : env.displays) {
    writeLine(QtInfoMsg, QStringLiteral("env"), QStringLiteral("Display: %1").arg(display));
  }
  writeLine(QtInfoMsg, QStringLiteral("env"),
            QStringLiteral("Args: %1").arg(sanitizeArgumentsForLog(env.arguments)));
}

QString AppLogger::logDirectory() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return logDirectory_;
}

QString AppLogger::currentLogFilePath() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return activeLogFilePath_;
}

QStringList AppLogger::currentSessionLogFiles() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return findSessionFilesLocked(sessionStem_);
}

QStringList AppLogger::previousSessionLogFiles() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return findSessionFilesLocked(previousSessionStem_);
}

UncleanExitInfo AppLogger::previousUncleanExit() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return previousUncleanExit_;
}

void AppLogger::recordUnhandledCrashFromSignal(unsigned long exceptionCode,
                                               const void *exceptionAddress) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!initialized_) {
    return;
  }
  const QString codeStr =
      QStringLiteral("0x%1").arg(static_cast<quint64>(exceptionCode), 8, 16, QLatin1Char('0'));
  const QString addrStr =
      QStringLiteral("0x%1").arg(reinterpret_cast<quintptr>(exceptionAddress), 0, 16);
  const QString nowUtc = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
  if (auto *file = static_cast<QFile *>(fileHandle_)) {
    const QString line =
        QStringLiteral("%1 [FATAL] [crash] Unhandled Windows exception code=%2 addr=%3\n")
            .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz")),
                 codeStr, addrStr);
    file->write(line.toUtf8());
    file->flush();
  }
  writeSentinelLocked(codeStr, nowUtc);
}

FeedbackBundleResult AppLogger::createFeedbackBundle(const FeedbackBundleRequest &request) {
  FeedbackBundleResult result;

  QStringList currentLogs;
  QStringList previousLogs;
  SystemEnvironmentSnapshot envSnapshot;
  bool hasEnv = false;
  UncleanExitInfo crashInfo;
  QString logDirCopy;

  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (auto *file = static_cast<QFile *>(fileHandle_)) {
      file->flush();
    }
    currentLogs = findSessionFilesLocked(sessionStem_);
    previousLogs = findSessionFilesLocked(previousSessionStem_);
    envSnapshot = lastEnvironment_;
    hasEnv = hasLastEnvironment_;
    crashInfo = previousUncleanExit_;
    logDirCopy = logDirectory_;
  }

  if (!hasEnv) {
    envSnapshot = collectSystemEnvironment(
        appVersion_, QStringLiteral("unknown"), QStringLiteral("unknown"),
        QCoreApplication::instance() != nullptr ? QCoreApplication::arguments() : QStringList{});
  }

  std::vector<std::pair<QString, QByteArray>> entries;

  const auto addLogFiles = [&entries](const QStringList &paths, const QString &zipFolder) {
    for (const QString &path : paths) {
      QFile f(path);
      if (f.open(QIODevice::ReadOnly)) {
        entries.emplace_back(zipFolder + QLatin1Char('/') + QFileInfo(path).fileName(),
                             f.readAll());
      }
    }
  };
  addLogFiles(currentLogs, QStringLiteral("logs/current"));
  addLogFiles(previousLogs, QStringLiteral("logs/previous"));

  QJsonObject systemDoc;
  systemDoc.insert(QStringLiteral("generated_utc"),
                   QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
  systemDoc.insert(QStringLiteral("environment"), systemEnvironmentToJson(envSnapshot));
  systemDoc.insert(QStringLiteral("active_kit"), request.activeKitName);
  systemDoc.insert(QStringLiteral("runtime_summary"), request.runtimeSummary);
  if (!request.extraRuntimeState.isEmpty()) {
    systemDoc.insert(QStringLiteral("runtime_state"), request.extraRuntimeState);
  }
  if (crashInfo.detected) {
    QJsonObject crashObj;
    crashObj.insert(QStringLiteral("detected"), true);
    crashObj.insert(QStringLiteral("pid"), crashInfo.pid);
    crashObj.insert(QStringLiteral("started_utc"), crashInfo.startedUtc);
    crashObj.insert(QStringLiteral("app_version"), crashInfo.appVersion);
    crashObj.insert(QStringLiteral("log_file"), crashInfo.logFilePath);
    crashObj.insert(QStringLiteral("exception_code"), crashInfo.exceptionCode);
    crashObj.insert(QStringLiteral("crashed_utc"), crashInfo.crashedUtc);
    systemDoc.insert(QStringLiteral("previous_unclean_exit"), crashObj);
  }
  entries.emplace_back(
      QStringLiteral("system_info.json"),
      QJsonDocument(systemDoc).toJson(QJsonDocument::Indented));

  collectLatestSessionMetadata(request.recordingOutputRoot, entries);

  const QString readme =
      QStringLiteral(
          "XDCLAB Eye Tracking Diagnostic Feedback Bundle\n"
          "Generated (local): %1\n"
          "Active Kit: %2\n"
          "Current session logs: %3 file(s)\n"
          "Previous session logs: %4 file(s)\n"
          "Previous unclean exit detected: %5\n\n"
          "Contents:\n"
          "- logs/current/   : Current run logs\n"
          "- logs/previous/  : Previous run logs\n"
          "- system_info.json: OS, GPU, backend, detected cameras & live error states\n"
          "- latest_session/ : Metadata from most recent recording session (no raw video)\n")
          .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")),
               request.activeKitName.isEmpty() ? QStringLiteral("unknown") : request.activeKitName)
          .arg(currentLogs.size())
          .arg(previousLogs.size())
          .arg(crashInfo.detected ? QStringLiteral("yes") : QStringLiteral("no"));
  entries.emplace_back(QStringLiteral("README.txt"), readme.toUtf8());

  QStringList candidatePaths;
  if (!request.outputZipPath.isEmpty()) {
    candidatePaths.push_back(request.outputZipPath);
  } else {
    const QString fileName = QStringLiteral("XDCLAB_Feedback_%1.zip")
                                 .arg(QDateTime::currentDateTime().toString(
                                     QStringLiteral("yyyyMMdd_HHmmss")));
    const auto addCandidateDir = [&candidatePaths, &fileName](const QString &dir) {
      if (dir.isEmpty()) return;
      const QString full = QDir(dir).filePath(fileName);
      if (!candidatePaths.contains(full, Qt::CaseInsensitive)) {
        candidatePaths.push_back(full);
      }
    };
    addCandidateDir(QStandardPaths::writableLocation(QStandardPaths::DesktopLocation));
    if (!request.recordingOutputRoot.isEmpty()) {
      addCandidateDir(QDir(request.recordingOutputRoot).filePath(QStringLiteral("feedback")));
    }
    const QString appLocalData =
        QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (!appLocalData.isEmpty()) {
      addCandidateDir(QDir(appLocalData).filePath(QStringLiteral("feedback")));
    }
    if (!logDirCopy.isEmpty()) {
      addCandidateDir(QDir(logDirCopy).filePath(QStringLiteral("../feedback")));
    }
    addCandidateDir(QDir::tempPath());
  }

  QString lastZipError;
  QString writtenPath;
  for (const QString &candidate : std::as_const(candidatePaths)) {
    QString err;
    if (writeZipArchive(candidate, entries, &err)) {
      writtenPath = QFileInfo(candidate).absoluteFilePath();
      break;
    }
    lastZipError = err;
    writeLine(QtWarningMsg, QStringLiteral("feedback"),
              QStringLiteral("Could not write feedback bundle to %1: %2").arg(candidate, err));
  }

  if (writtenPath.isEmpty()) {
    result.ok = false;
    result.zipPath = candidatePaths.isEmpty() ? QString() : candidatePaths.front();
    result.error = lastZipError;
    return result;
  }

  result.ok = true;
  result.zipPath = writtenPath;
  result.includedFileCount = static_cast<int>(entries.size());
  for (const auto &entry : entries) {
    result.includedEntries.push_back(entry.first);
  }
  writeLine(QtInfoMsg, QStringLiteral("feedback"),
            QStringLiteral("Created feedback bundle %1 (%2 files)")
                .arg(writtenPath)
                .arg(result.includedFileCount));
  return result;
}

} // namespace etcap
