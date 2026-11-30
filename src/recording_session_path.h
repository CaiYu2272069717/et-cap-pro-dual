#pragma once

#include <cstdint>
#include <filesystem>
#include <system_error>

#include <QtCore/QDateTime>
#include <QtCore/QString>

namespace etcap {

enum class SessionOutputKind { Calibration, Recording };

// Atomically claims a direct child of the shared output root. Start at the current
// millisecond, then try other four-digit slots without changing the final kind suffix.
[[nodiscard]] inline std::filesystem::path makeUniqueSessionOutputPath(
    const std::filesystem::path &outputRoot, const QString &modelPrefix,
    const QDateTime &startedAt, SessionOutputKind kind) {
  if (!startedAt.isValid()) {
    return {};
  }
  const QString timestamp = startedAt.toString(QStringLiteral("yyMMdd-HHmmss"));
  const QLatin1Char type(kind == SessionOutputKind::Calibration ? 'c' : 'r');
  constexpr std::uint32_t slotCount = 10000;
  const auto firstSlot = static_cast<std::uint32_t>(startedAt.time().msec());
  std::error_code rootError;
  std::filesystem::create_directories(outputRoot, rootError);
  if (rootError) {
    return {};
  }
  for (std::uint32_t offset = 0; offset < slotCount; ++offset) {
    const auto slot = (firstSlot + offset) % slotCount;
    const QString name = QStringLiteral("%1-%2-%3-%4")
                             .arg(modelPrefix, timestamp)
                             .arg(slot, 4, 10, QLatin1Char('0'))
                             .arg(type);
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
