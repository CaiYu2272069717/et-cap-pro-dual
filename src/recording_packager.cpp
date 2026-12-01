#include "recording_packager.h"

#include "recording_artifacts.h"
#include "scene_gaze_export.h"
#include "xdc_container.h"

#include <array>
#include <cstdint>
#include <system_error>
#include <utility>

#include <QtCore/QFile>
#include <QtCore/QStringList>
#include <QtGui/QImageReader>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace etcap {
namespace {

constexpr std::array<const char *, 10> kSessionFiles = {
    "Scene.mjpeg",          "Scene_timestamps.csv", "Left Eye.mjpeg",
    "Left Eye_timestamps.csv", "Right Eye.mjpeg",       "Right Eye_timestamps.csv",
    "eye_tracking.csv",        "right_eye_tracking.csv", "active_mapping.json",
    kCalibrationMappingReportFileName,
};

struct PackagePaths {
  std::filesystem::path finalPath;
  std::filesystem::path partialPath;
  std::filesystem::path reportPath;
  std::filesystem::path reportPartialPath;
};

PackagePaths reserveUniquePackagePaths(const std::filesystem::path &sessionDirectory,
                                       QString *error) {
  const std::wstring base = sessionDirectory.filename().wstring();
  for (std::uint32_t suffix = 0; suffix < 1000000; ++suffix) {
    const std::wstring stem = suffix == 0 ? base : base + L"-" + std::to_wstring(suffix);
    const std::filesystem::path finalPath = sessionDirectory / (stem + L".xdc");
    const std::filesystem::path partialPath = sessionDirectory / (stem + L".xdc.partial");
    const std::filesystem::path reportPath =
        sessionDirectory / (stem + L"-calibration-report.png");
    const std::filesystem::path reportPartialPath =
        sessionDirectory / (stem + L"-calibration-report.png.partial");
    std::error_code finalError;
    std::error_code reportError;
    std::error_code reportPartialError;
    const bool finalExists = std::filesystem::exists(finalPath, finalError);
    const bool reportExists = std::filesystem::exists(reportPath, reportError);
    const bool reportPartialExists =
        std::filesystem::exists(reportPartialPath, reportPartialError);
    if (finalError || reportError || reportPartialError) {
      *error = QStringLiteral("无法检查录制输出文件名");
      return {};
    }
    if (finalExists || reportExists || reportPartialExists) {
      continue;
    }
    QFile reservation(QString::fromStdWString(partialPath.wstring()));
    if (reservation.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
      reservation.close();
      error->clear();
      return {finalPath, partialPath, reportPath, reportPartialPath};
    }
    if (!QFile::exists(QString::fromStdWString(partialPath.wstring()))) {
      *error = QStringLiteral("无法独占创建 XDC 暂存文件：%1")
                   .arg(reservation.errorString());
      return {};
    }
  }
  *error = QStringLiteral("无法在输出目录中分配唯一的录制文件名");
  return {};
}

void removeKnownPartial(const std::filesystem::path &partialPath) {
  std::error_code ignored;
  if (!partialPath.empty() && partialPath.extension() == L".partial") {
    std::filesystem::remove(partialPath, ignored);
  }
}

class PartialFileGuard final {
public:
  explicit PartialFileGuard(std::filesystem::path path) : path_(std::move(path)) {}
  ~PartialFileGuard() { removeKnownPartial(path_); }

  PartialFileGuard(const PartialFileGuard &) = delete;
  PartialFileGuard &operator=(const PartialFileGuard &) = delete;

  void release() noexcept { path_.clear(); }

private:
  std::filesystem::path path_;
};

class FinalFileGuard final {
public:
  explicit FinalFileGuard(std::filesystem::path path) : path_(std::move(path)) {}
  ~FinalFileGuard() {
    std::error_code ignored;
    if (!path_.empty()) {
      std::filesystem::remove(path_, ignored);
    }
  }

  FinalFileGuard(const FinalFileGuard &) = delete;
  FinalFileGuard &operator=(const FinalFileGuard &) = delete;

  void release() noexcept { path_.clear(); }

private:
  std::filesystem::path path_;
};

QString cleanupSessionIntermediates(const std::filesystem::path &sessionDirectory) {
  QStringList failures;
  const std::filesystem::path rawDirectory = sessionDirectory / kRawStreamsDirectoryName;
  for (const char *name : kSessionFiles) {
    const QString fileName = QString::fromLatin1(name);
    const std::filesystem::path path = sessionDirectory / name;
    const bool isRawStream =
        fileName == QStringLiteral("Scene.mjpeg") ||
        fileName == QStringLiteral("Left Eye.mjpeg") ||
        fileName == QStringLiteral("Right Eye.mjpeg") ||
        fileName == QStringLiteral("Scene_timestamps.csv") ||
        fileName == QStringLiteral("Left Eye_timestamps.csv") ||
        fileName == QStringLiteral("Right Eye_timestamps.csv");
    if (isRawStream) {
      // Preserve raw MJPEG streams AND 13-col timestamp CSVs inside the raw/
      // subfolder so the session root stays clean while offline pipelines still
      // have full raw access. Move any legacy root-level raw files into raw/.
      std::error_code existsError;
      if (std::filesystem::exists(path, existsError) && !existsError) {
        std::error_code dirError;
        std::filesystem::create_directories(rawDirectory, dirError);
        if (dirError) {
          failures.push_back(QString::fromStdWString(path.wstring()));
          continue;
        }
        const std::filesystem::path rawTarget = rawDirectory / name;
        std::error_code targetExistsError;
        if (!std::filesystem::exists(rawTarget, targetExistsError) && !targetExistsError) {
          std::error_code moveError;
          std::filesystem::rename(path, rawTarget, moveError);
          if (moveError) {
            failures.push_back(QString::fromStdWString(path.wstring()));
          }
        }
      }
      continue;
    }
    std::error_code error;
    if (std::filesystem::exists(path, error) && !error && !std::filesystem::remove(path, error)) {
      failures.push_back(QString::fromStdWString(path.wstring()));
    } else if (error) {
      failures.push_back(QString::fromStdWString(path.wstring()));
    }
  }
  return failures.isEmpty()
             ? QString()
             : QStringLiteral("XDC 已生成，但以下录制中间文件未能清理：%1")
                   .arg(failures.join(QStringLiteral("；")));
}

bool syncFileDurably(const std::filesystem::path &path, std::error_code *error) {
#ifdef Q_OS_WIN
  const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                                  FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    *error = std::error_code(static_cast<int>(GetLastError()), std::system_category());
    return false;
  }
  const bool flushed = FlushFileBuffers(file) != FALSE;
  const DWORD flushError = flushed ? ERROR_SUCCESS : GetLastError();
  (void)CloseHandle(file);
  if (!flushed) {
    *error = std::error_code(static_cast<int>(flushError), std::system_category());
    return false;
  }
#else
  Q_UNUSED(path);
#endif
  error->clear();
  return true;
}

bool renameDurably(const std::filesystem::path &from, const std::filesystem::path &to,
                   std::error_code *error) {
#ifdef Q_OS_WIN
  if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH) == FALSE) {
    *error = std::error_code(static_cast<int>(GetLastError()), std::system_category());
    return false;
  }
  error->clear();
#else
  std::filesystem::create_hard_link(from, to, *error);
  if (!*error) {
    std::filesystem::remove(from, *error);
    if (*error) {
      std::error_code ignored;
      std::filesystem::remove(to, ignored);
    }
  }
#endif
  return !*error;
}

bool validateCalibrationReport(const std::filesystem::path &path, QString *error) {
  QImageReader reader(QString::fromStdWString(path.wstring()), "PNG");
  reader.setDecideFormatFromContent(true);
  if (!reader.canRead()) {
    *error = QStringLiteral("校准映射报告不是可读取的 PNG：%1")
                 .arg(reader.errorString());
    return false;
  }
  const QImage image = reader.read();
  if (image.isNull()) {
    *error = QStringLiteral("校准映射报告 PNG 解码失败：%1")
                 .arg(reader.errorString());
    return false;
  }
  if (image.width() != kCalibrationMappingReportWidth ||
      image.height() != kCalibrationMappingReportHeight) {
    *error = QStringLiteral("校准映射报告尺寸无效：%1 × %2")
                 .arg(image.width())
                 .arg(image.height());
    return false;
  }
  error->clear();
  return true;
}

} // namespace

RecordingPackageResult packageRecordingSession(const std::filesystem::path &sessionDirectory) {
  RecordingPackageResult result;
  result.retainedSessionPath = sessionDirectory;
  std::error_code directoryError;
  if (sessionDirectory.empty() || !std::filesystem::is_directory(sessionDirectory, directoryError) ||
      directoryError) {
    result.error = QStringLiteral("录制暂存目录不存在：%1")
                       .arg(QString::fromStdWString(sessionDirectory.wstring()));
    return result;
  }

  const std::filesystem::path sourceReport =
      sessionDirectory / kCalibrationMappingReportFileName;
  QString reportValidationError;
  if (!validateCalibrationReport(sourceReport, &reportValidationError)) {
    result.error = reportValidationError;
    return result;
  }

  const SceneGazeExportResult gazeResult = writeSceneGazeCsv(sessionDirectory);
  if (!gazeResult.ok) {
    result.error = QStringLiteral("无法生成逐前视帧注视点 CSV：%1").arg(gazeResult.error);
    return result;
  }

  QString reservationError;
  const PackagePaths paths =
      reserveUniquePackagePaths(sessionDirectory, &reservationError);
  if (paths.finalPath.empty() || paths.partialPath.empty() ||
      paths.reportPath.empty() || paths.reportPartialPath.empty()) {
    result.error = reservationError.isEmpty()
                       ? QStringLiteral("无法创建唯一的 XDC 文件名")
                       : reservationError;
    return result;
  }
  PartialFileGuard partialGuard(paths.partialPath);

  const XdcWriteResult writeResult = writeXdcArchive(sessionDirectory, paths.partialPath);
  if (!writeResult.ok) {
    result.error = writeResult.error;
    return result;
  }
  QString validationError;
  if (!validateXdcArchive(paths.partialPath, &validationError)) {
    result.error = QStringLiteral("XDC 完整性校验失败：%1").arg(validationError);
    return result;
  }

  std::error_code syncError;
  if (!syncFileDurably(paths.partialPath, &syncError)) {
    result.error = QStringLiteral("无法将 XDC 数据持久化到磁盘：%1")
                       .arg(QString::fromStdString(syncError.message()));
    return result;
  }

  std::error_code copyError;
  if (!std::filesystem::copy_file(sourceReport, paths.reportPartialPath,
                                  std::filesystem::copy_options::none,
                                  copyError) ||
      copyError) {
    result.error = QStringLiteral("无法保存校准映射报告：%1")
                       .arg(QString::fromStdString(copyError.message()));
    return result;
  }
  PartialFileGuard reportPartialGuard(paths.reportPartialPath);
  if (!syncFileDurably(paths.reportPartialPath, &syncError)) {
    result.error = QStringLiteral("校准映射报告未能持久化到磁盘：%1")
                       .arg(QString::fromStdString(syncError.message()));
    return result;
  }
  if (!validateCalibrationReport(paths.reportPartialPath,
                                 &reportValidationError)) {
    result.error = reportValidationError;
    return result;
  }
  std::error_code reportRenameError;
  if (!renameDurably(paths.reportPartialPath, paths.reportPath,
                     &reportRenameError)) {
    result.error = QStringLiteral("无法完成校准映射报告保存：%1")
                       .arg(QString::fromStdString(reportRenameError.message()));
    return result;
  }
  reportPartialGuard.release();
  FinalFileGuard reportGuard(paths.reportPath);
  if (!syncFileDurably(paths.reportPath, &syncError)) {
    result.error = QStringLiteral("最终校准映射报告未能持久化到磁盘：%1")
                       .arg(QString::fromStdString(syncError.message()));
    return result;
  }
  if (!validateCalibrationReport(paths.reportPath, &reportValidationError)) {
    result.error = reportValidationError;
    return result;
  }

  std::error_code renameError;
  if (!renameDurably(paths.partialPath, paths.finalPath, &renameError)) {
    result.error = QStringLiteral("无法完成 XDC 文件保存：%1")
                       .arg(QString::fromStdString(renameError.message()));
    return result;
  }
  partialGuard.release();
  FinalFileGuard finalGuard(paths.finalPath);
  if (!syncFileDurably(paths.finalPath, &syncError)) {
    result.error = QStringLiteral("最终 XDC 文件未能持久化到磁盘：%1")
                       .arg(QString::fromStdString(syncError.message()));
    return result;
  }
  if (!validateXdcArchive(paths.finalPath, &validationError)) {
    result.error = QStringLiteral("最终 XDC 文件校验失败：%1").arg(validationError);
    return result;
  }

  result.ok = true;
  result.xdcPath = paths.finalPath;
  result.reportPath = paths.reportPath;
  result.outputDirectory = sessionDirectory;
  finalGuard.release();
  reportGuard.release();
  result.warning = cleanupSessionIntermediates(sessionDirectory);
  result.retainedSessionPath.clear();
  return result;
}

} // namespace etcap
