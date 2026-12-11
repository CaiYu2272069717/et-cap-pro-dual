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
    if (ch.isSpace() || ch == QLatin1Char('-') || ch == QLatin1Char('+') ||
        ch == QLatin1Char('.') || ch == QLatin1Char('/') ||
        ch == QLatin1Char('\\') || ch == QLatin1Char(':') || ch == QLatin1Char('*') ||
        ch == QLatin1Char('?') || ch == QLatin1Char('"') || ch == QLatin1Char('<') ||
        ch == QLatin1Char('>') || ch == QLatin1Char('|')) {
      continue;
    }
    out.append(ch);
  }
  return out;
}

[[nodiscard]] inline bool validateSubjectIdInput(const QString &raw,
                                                 QString *cleaned = nullptr,
                                                 QString *error = nullptr) {
  const QString trimmed = raw.trimmed();
  if (trimmed.isEmpty()) {
    if (error != nullptr) {
      *error = QStringLiteral("请输入被试编号（例如：001 或 S01）");
    }
    return false;
  }
  for (const QChar ch : trimmed) {
    const ushort u = ch.unicode();
    const bool asciiDigit = (u >= '0' && u <= '9');
    const bool asciiUpper = (u >= 'A' && u <= 'Z');
    const bool asciiLower = (u >= 'a' && u <= 'z');
    const bool underscore = (u == '_');
    if (!asciiDigit && !asciiUpper && !asciiLower && !underscore) {
      if (error != nullptr) {
        *error = QStringLiteral("被试编号仅支持英文字母、数字和下划线，不能包含 -、+、.、/、* 等特殊符号");
      }
      return false;
    }
  }
  if (cleaned != nullptr) {
    *cleaned = trimmed;
  }
  if (error != nullptr) {
    error->clear();
  }
  return true;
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
