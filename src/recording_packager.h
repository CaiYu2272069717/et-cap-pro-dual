#pragma once

#include <filesystem>

#include <QtCore/QString>

namespace etcap {

struct RecordingPackageResult {
  bool ok = false;
  std::filesystem::path xdcPath;
  std::filesystem::path reportPath;
  std::filesystem::path outputDirectory;
  std::filesystem::path retainedSessionPath;
  QString error;
  QString warning;
};

[[nodiscard]] RecordingPackageResult packageRecordingSession(
    const std::filesystem::path &sessionDirectory);

} // namespace etcap
