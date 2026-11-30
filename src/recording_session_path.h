#pragma once

#include <cstdint>
#include <filesystem>
#include <system_error>

#include <QtCore/QDateTime>
#include <QtCore/QString>

namespace etcap {

// Atomically claims and returns a new child directory. Milliseconds make normal rapid restarts
// distinct; create_directory makes the suffix selection safe across concurrent app instances.
[[nodiscard]] inline std::filesystem::path makeUniqueRecordingSessionPath(
    const std::filesystem::path &outputRoot, const QDateTime &startedAt) {
  const QString baseName = startedAt.toString(QStringLiteral("yyyyMMdd-HHmmss-zzz"));
  std::error_code rootError;
  std::filesystem::create_directories(outputRoot, rootError);
  if (rootError) {
    return {};
  }
  for (std::uint32_t suffix = 0; suffix < 1000000; ++suffix) {
    const QString name = suffix == 0 ? baseName
                                     : QStringLiteral("%1-%2").arg(baseName).arg(suffix, 3, 10, QLatin1Char('0'));
    const std::filesystem::path candidate = outputRoot / name.toStdWString();
    std::error_code error;
    const bool created = std::filesystem::create_directory(candidate, error);
    if (error) {
      return {};
    }
    if (created) {
      return candidate;
    }
  }
  return {};
}

} // namespace etcap
