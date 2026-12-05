#pragma once

#include <cstdint>
#include <filesystem>
#include <system_error>

#include <QtCore/QDateTime>
#include <QtCore/QString>

namespace etcap {

enum class SessionOutputKind { Calibration, Recording };

[[nodiscard]] inline QString sanitizeSessionToken(const QString &raw) {
  QString out;
  out.reserve(raw.size());
  for (const QChar ch : raw.trimmed()) {
    if (ch.isSpace() || ch == QLatin1Char('-') || ch == QLatin1Char('/') ||
        ch == QLatin1Char('\\') || ch == QLatin1Char(':') || ch == QLatin1Char('*') ||
        ch == QLatin1Char('?') || ch == QLatin1Char('"') || ch == QLatin1Char('<') ||
        ch == QLatin1Char('>') || ch == QLatin1Char('|')) {
      continue;
    }
    out.append(ch);
  }
  return out;
}

// Atomically claims a direct child of the shared output root named:
//   <device><yyyyMMddHHmmss><subjectId> (no hyphens).
// Collisions within the same second append a compact numeric suffix (1, 2, ...).
[[nodiscard]] inline std::filesystem::path makeUniqueSessionOutputPath(
    const std::filesystem::path &outputRoot, const QString &modelPrefix,
    const QDateTime &startedAt, SessionOutputKind kind,
    const QString &subjectId = {}) {
  Q_UNUSED(kind);
  if (!startedAt.isValid()) {
    return {};
  }
  QString cleanPrefix = sanitizeSessionToken(modelPrefix);
  if (cleanPrefix.isEmpty()) {
    cleanPrefix = QStringLiteral("xdc");
  }
  const QString timestamp = startedAt.toString(QStringLiteral("yyyyMMddHHmmss"));
  const QString cleanSubject = sanitizeSessionToken(subjectId);
  const QString baseName = QStringLiteral("%1%2%3").arg(cleanPrefix, timestamp, cleanSubject);

  std::error_code rootError;
  std::filesystem::create_directories(outputRoot, rootError);
  if (rootError) {
    return {};
  }
  constexpr std::uint32_t kMaxSlots = 10000;
  for (std::uint32_t offset = 0; offset < kMaxSlots; ++offset) {
    const QString name = offset == 0 ? baseName : (baseName + QString::number(offset));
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
