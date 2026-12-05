#include "xdc_container.h"

#include "recording_artifacts.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>
#include <new>
#include <set>
#include <system_error>
#include <utility>
#include <vector>

#include <QtCore/QDateTime>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonParseError>
#include <QtCore/QJsonValue>

namespace etcap {
namespace {

constexpr quint64 kHeaderSize = 48;
constexpr quint32 kLegacyEntryCount = 7;
constexpr quint32 kBinocularEntryCount = 9;
constexpr quint32 kBinocularTrackingEntryCount = 10;
constexpr std::size_t kDirectoryRecordSize = 32;
constexpr std::size_t kCopyBufferSize = 1024U * 1024U;

const std::vector<QByteArray> &canonicalEntryNames(quint32 entryCount) {
  static const std::vector<QByteArray> legacyNames = {
      QByteArrayLiteral("manifest.json"),
      QByteArrayLiteral("Scene.mjpeg"),
      QByteArrayLiteral("Scene_timestamps.csv"),
      QByteArrayLiteral("Left Eye.mjpeg"),
      QByteArrayLiteral("Left Eye_timestamps.csv"),
      QByteArrayLiteral("eye_tracking.csv"),
      QByteArrayLiteral("active_mapping.json"),
  };
  static const std::vector<QByteArray> binocularNames = {
      QByteArrayLiteral("manifest.json"),
      QByteArrayLiteral("Scene.mjpeg"),
      QByteArrayLiteral("Scene_timestamps.csv"),
      QByteArrayLiteral("Left Eye.mjpeg"),
      QByteArrayLiteral("Left Eye_timestamps.csv"),
      QByteArrayLiteral("Right Eye.mjpeg"),
      QByteArrayLiteral("Right Eye_timestamps.csv"),
      QByteArrayLiteral("eye_tracking.csv"),
      QByteArrayLiteral("active_mapping.json"),
  };
  static const std::vector<QByteArray> binocularTrackingNames = {
      QByteArrayLiteral("manifest.json"),
      QByteArrayLiteral("Scene.mjpeg"),
      QByteArrayLiteral("Scene_timestamps.csv"),
      QByteArrayLiteral("Left Eye.mjpeg"),
      QByteArrayLiteral("Left Eye_timestamps.csv"),
      QByteArrayLiteral("Right Eye.mjpeg"),
      QByteArrayLiteral("Right Eye_timestamps.csv"),
      QByteArrayLiteral("eye_tracking.csv"),
      QByteArrayLiteral("right_eye_tracking.csv"),
      QByteArrayLiteral("active_mapping.json"),
  };
  if (entryCount == kBinocularTrackingEntryCount) {
    return binocularTrackingNames;
  }
  return entryCount == kBinocularEntryCount ? binocularNames : legacyNames;
}

const std::vector<QByteArray> &canonicalSourceNames(quint32 entryCount) {
  static const std::vector<QByteArray> legacyNames = {
      QByteArrayLiteral("Scene.mjpeg"),
      QByteArrayLiteral("Scene_timestamps.csv"),
      QByteArrayLiteral("Left Eye.mjpeg"),
      QByteArrayLiteral("Left Eye_timestamps.csv"),
      QByteArrayLiteral("eye_tracking.csv"),
      QByteArrayLiteral("active_mapping.json"),
  };
  static const std::vector<QByteArray> binocularNames = {
      QByteArrayLiteral("Scene.mjpeg"),
      QByteArrayLiteral("Scene_timestamps.csv"),
      QByteArrayLiteral("Left Eye.mjpeg"),
      QByteArrayLiteral("Left Eye_timestamps.csv"),
      QByteArrayLiteral("Right Eye.mjpeg"),
      QByteArrayLiteral("Right Eye_timestamps.csv"),
      QByteArrayLiteral("eye_tracking.csv"),
      QByteArrayLiteral("active_mapping.json"),
  };
  static const std::vector<QByteArray> binocularTrackingNames = {
      QByteArrayLiteral("Scene.mjpeg"),
      QByteArrayLiteral("Scene_timestamps.csv"),
      QByteArrayLiteral("Left Eye.mjpeg"),
      QByteArrayLiteral("Left Eye_timestamps.csv"),
      QByteArrayLiteral("Right Eye.mjpeg"),
      QByteArrayLiteral("Right Eye_timestamps.csv"),
      QByteArrayLiteral("eye_tracking.csv"),
      QByteArrayLiteral("right_eye_tracking.csv"),
      QByteArrayLiteral("active_mapping.json"),
  };
  if (entryCount == kBinocularTrackingEntryCount) {
    return binocularTrackingNames;
  }
  return entryCount == kBinocularEntryCount ? binocularNames : legacyNames;
}

const std::vector<QByteArray> &optionalAttachmentEntryNames() {
  static const std::vector<QByteArray> names = {
      QByteArrayLiteral("data.csv"),
      QByteArrayLiteral("calibration_mapping_report.png"),
      QByteArrayLiteral("calibration_report.json"),
      QByteArrayLiteral("calibration_samples.csv"),
      QByteArrayLiteral("calibration_result.json"),
      QByteArrayLiteral("quality_report.html"),
      QByteArrayLiteral("quality_report.json"),
      QByteArrayLiteral("session_meta.json"),
  };
  return names;
}

bool isOptionalAttachmentEntryName(const QByteArray &name) {
  const auto &names = optionalAttachmentEntryNames();
  return std::find(names.begin(), names.end(), name) != names.end();
}

void setError(QString *error, const QString &message) {
  if (error != nullptr) {
    *error = message;
  }
}

QString pathString(const std::filesystem::path &path) {
  const std::string utf8 = path.u8string();
  return QString::fromUtf8(utf8.data(), static_cast<int>(utf8.size()));
}

bool isRawStreamEntryName(const QByteArray &name) {
  return name == QByteArrayLiteral("Scene.mjpeg") ||
         name == QByteArrayLiteral("Scene_timestamps.csv") ||
         name == QByteArrayLiteral("Left Eye.mjpeg") ||
         name == QByteArrayLiteral("Left Eye_timestamps.csv") ||
         name == QByteArrayLiteral("Right Eye.mjpeg") ||
         name == QByteArrayLiteral("Right Eye_timestamps.csv");
}

std::filesystem::path pathFromName(const std::filesystem::path &directory,
                                   const QByteArray &name) {
  const std::filesystem::path fileName =
      std::filesystem::u8path(name.constData(), name.constData() + name.size());
  if (isRawStreamEntryName(name)) {
    const std::filesystem::path rawCandidate =
        directory / kRawStreamsDirectoryName / fileName;
    std::error_code rawError;
    if (std::filesystem::is_regular_file(rawCandidate, rawError) && !rawError) {
      return rawCandidate;
    }
  }
  return directory / fileName;
}

constexpr std::array<quint32, 256> makeCrcTable() {
  std::array<quint32, 256> table{};
  for (quint32 value = 0; value < table.size(); ++value) {
    quint32 crc = value;
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc >> 1U) ^ ((crc & 1U) != 0U ? 0xEDB88320U : 0U);
    }
    table[value] = crc;
  }
  return table;
}

constexpr auto kCrcTable = makeCrcTable();

quint32 updateCrc32(quint32 crc, const char *data, std::size_t size) {
  for (std::size_t index = 0; index < size; ++index) {
    const auto byte = static_cast<unsigned char>(data[index]);
    crc = kCrcTable[(crc ^ byte) & 0xFFU] ^ (crc >> 8U);
  }
  return crc;
}

quint16 littleEndian16(const char *data) {
  const auto *bytes = reinterpret_cast<const unsigned char *>(data);
  return static_cast<quint16>(bytes[0]) |
         static_cast<quint16>(static_cast<quint16>(bytes[1]) << 8U);
}

quint32 littleEndian32(const char *data) {
  const auto *bytes = reinterpret_cast<const unsigned char *>(data);
  quint32 value = 0;
  for (int index = 0; index < 4; ++index) {
    value |= static_cast<quint32>(bytes[index]) << (index * 8U);
  }
  return value;
}

quint64 littleEndian64(const char *data) {
  const auto *bytes = reinterpret_cast<const unsigned char *>(data);
  quint64 value = 0;
  for (int index = 0; index < 8; ++index) {
    value |= static_cast<quint64>(bytes[index]) << (index * 8U);
  }
  return value;
}

void putLittleEndian16(char *data, quint16 value) {
  data[0] = static_cast<char>(value & 0xFFU);
  data[1] = static_cast<char>((value >> 8U) & 0xFFU);
}

void putLittleEndian32(char *data, quint32 value) {
  for (int index = 0; index < 4; ++index) {
    data[index] = static_cast<char>((value >> (index * 8U)) & 0xFFU);
  }
}

void putLittleEndian64(char *data, quint64 value) {
  for (int index = 0; index < 8; ++index) {
    data[index] = static_cast<char>((value >> (index * 8U)) & 0xFFU);
  }
}

bool writeBytes(std::ostream &output, const char *data, std::size_t size) {
  output.write(data, static_cast<std::streamsize>(size));
  return static_cast<bool>(output);
}

bool writeLittleEndian16(std::ostream &output, quint16 value) {
  std::array<char, 2> bytes{};
  putLittleEndian16(bytes.data(), value);
  return writeBytes(output, bytes.data(), bytes.size());
}

bool writeLittleEndian32(std::ostream &output, quint32 value) {
  std::array<char, 4> bytes{};
  putLittleEndian32(bytes.data(), value);
  return writeBytes(output, bytes.data(), bytes.size());
}

bool writeLittleEndian64(std::ostream &output, quint64 value) {
  std::array<char, 8> bytes{};
  putLittleEndian64(bytes.data(), value);
  return writeBytes(output, bytes.data(), bytes.size());
}

bool readExact(std::istream &input, char *data, std::size_t size) {
  if (size > static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max())) {
    return false;
  }
  input.read(data, static_cast<std::streamsize>(size));
  return input.gcount() == static_cast<std::streamsize>(size) && static_cast<bool>(input);
}

bool seekInput(std::istream &input, quint64 offset) {
  if (offset > static_cast<quint64>(std::numeric_limits<std::streamoff>::max())) {
    return false;
  }
  input.clear();
  input.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
  return static_cast<bool>(input);
}

bool rangeWithin(quint64 offset, quint64 size, quint64 limit) {
  return offset <= limit && size <= limit - offset;
}

QJsonObject makeManifest(const std::filesystem::path &sessionDirectory, quint32 canonicalEntryCount,
                         const std::vector<QByteArray> &attachments) {
  const bool binocular = canonicalEntryCount != kLegacyEntryCount;
  const bool hasRightTracking = canonicalEntryCount == kBinocularTrackingEntryCount;
  QJsonObject contents;
  contents.insert(QStringLiteral("scene_video"), QStringLiteral("Scene.mjpeg"));
  contents.insert(QStringLiteral("scene_timestamps"), QStringLiteral("Scene_timestamps.csv"));
  contents.insert(QStringLiteral("left_eye_video"), QStringLiteral("Left Eye.mjpeg"));
  contents.insert(QStringLiteral("left_eye_timestamps"),
                  QStringLiteral("Left Eye_timestamps.csv"));
  if (binocular) {
    contents.insert(QStringLiteral("right_eye_video"), QStringLiteral("Right Eye.mjpeg"));
    contents.insert(QStringLiteral("right_eye_timestamps"),
                    QStringLiteral("Right Eye_timestamps.csv"));
  }
  contents.insert(QStringLiteral("eye_tracking"), QStringLiteral("eye_tracking.csv"));
  if (hasRightTracking) {
    contents.insert(QStringLiteral("right_eye_tracking"),
                    QStringLiteral("right_eye_tracking.csv"));
  }
  contents.insert(QStringLiteral("active_mapping"), QStringLiteral("active_mapping.json"));

  QJsonObject manifest;
  manifest.insert(QStringLiteral("schema_version"),
                  hasRightTracking ? 3 : binocular ? 2 : 1);
  manifest.insert(QStringLiteral("application"), QStringLiteral("XDCLAB Eye Tracking"));
  manifest.insert(QStringLiteral("session_name"), pathString(sessionDirectory.filename()));
  manifest.insert(QStringLiteral("created_utc"),
                  QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
  manifest.insert(QStringLiteral("scene_time_base"),
                  QStringLiteral("callback_steady_seconds"));
  manifest.insert(QStringLiteral("tracking_schema"),
                  hasRightTracking ? QStringLiteral("eye_tracking_csv_v3")
                                   : QStringLiteral("eye_tracking_csv_v2"));
  manifest.insert(QStringLiteral("contents"), contents);
  if (!attachments.empty()) {
    QJsonArray attachmentArray;
    for (const QByteArray &name : attachments) {
      attachmentArray.append(QString::fromUtf8(name));
    }
    manifest.insert(QStringLiteral("attachments"), attachmentArray);
  }
  return manifest;
}

bool validateManifestObject(const QJsonObject &manifest, quint32 canonicalEntryCount,
                            const std::set<QByteArray> &actualAttachments, QString *error) {
  const bool binocular = canonicalEntryCount != kLegacyEntryCount;
  const bool hasRightTracking = canonicalEntryCount == kBinocularTrackingEntryCount;
  const QJsonValue schemaVersion = manifest.value(QStringLiteral("schema_version"));
  const double expectedSchemaVersion = hasRightTracking ? 3.0 : binocular ? 2.0 : 1.0;
  if (!schemaVersion.isDouble() || schemaVersion.toDouble() != expectedSchemaVersion) {
    setError(error, QStringLiteral("XDC manifest has an unsupported schema_version."));
    return false;
  }
  const QString application =
      manifest.value(QStringLiteral("application")).toString();
  if (application != QStringLiteral("XDCLAB Eye Tracking") &&
      application != QStringLiteral("XDCLAB CAP")) {
    setError(error, QStringLiteral("XDC manifest has an invalid application name."));
    return false;
  }
  const auto requiredString = [&manifest, error](const QString &key) {
    const QJsonValue value = manifest.value(key);
    if (!value.isString() || value.toString().isEmpty()) {
      setError(error, QStringLiteral("XDC manifest is missing %1.").arg(key));
      return false;
    }
    return true;
  };
  if (!requiredString(QStringLiteral("session_name")) ||
      !requiredString(QStringLiteral("created_utc")) ||
      !requiredString(QStringLiteral("tracking_schema"))) {
    return false;
  }
  if (manifest.value(QStringLiteral("scene_time_base")) !=
      QStringLiteral("callback_steady_seconds")) {
    setError(error, QStringLiteral("XDC manifest has an invalid scene time base."));
    return false;
  }

  const QJsonValue contentsValue = manifest.value(QStringLiteral("contents"));
  if (!contentsValue.isObject()) {
    setError(error, QStringLiteral("XDC manifest is missing its canonical contents."));
    return false;
  }
  const QJsonObject contents = contentsValue.toObject();
  std::vector<std::pair<QString, QString>> expected = {
      {QStringLiteral("scene_video"), QStringLiteral("Scene.mjpeg")},
      {QStringLiteral("scene_timestamps"), QStringLiteral("Scene_timestamps.csv")},
      {QStringLiteral("left_eye_video"), QStringLiteral("Left Eye.mjpeg")},
      {QStringLiteral("left_eye_timestamps"), QStringLiteral("Left Eye_timestamps.csv")},
      {QStringLiteral("eye_tracking"), QStringLiteral("eye_tracking.csv")},
      {QStringLiteral("active_mapping"), QStringLiteral("active_mapping.json")},
  };
  if (binocular) {
    expected.insert(expected.begin() + 4,
                    {QStringLiteral("right_eye_video"), QStringLiteral("Right Eye.mjpeg")});
    expected.insert(expected.begin() + 5,
                    {QStringLiteral("right_eye_timestamps"),
                     QStringLiteral("Right Eye_timestamps.csv")});
  }
  if (hasRightTracking) {
    expected.insert(expected.end() - 1,
                    {QStringLiteral("right_eye_tracking"),
                     QStringLiteral("right_eye_tracking.csv")});
  }
  if (contents.size() != static_cast<int>(expected.size())) {
    setError(error, QStringLiteral("XDC manifest content list is not canonical."));
    return false;
  }
  for (const auto &item : expected) {
    if (contents.value(item.first) != item.second) {
      setError(error, QStringLiteral("XDC manifest content name %1 is invalid.").arg(item.first));
      return false;
    }
  }
  const QJsonValue attachmentsValue = manifest.value(QStringLiteral("attachments"));
  if (actualAttachments.empty()) {
    if (!attachmentsValue.isUndefined() &&
        (!attachmentsValue.isArray() || !attachmentsValue.toArray().isEmpty())) {
      setError(error, QStringLiteral("XDC manifest attachments list does not match directory."));
      return false;
    }
  } else {
    if (!attachmentsValue.isArray()) {
      setError(error, QStringLiteral("XDC manifest is missing attachments list."));
      return false;
    }
    std::set<QByteArray> declaredAttachments;
    for (const QJsonValue &val : attachmentsValue.toArray()) {
      if (!val.isString()) {
        setError(error, QStringLiteral("XDC manifest contains a non-string attachment name."));
        return false;
      }
      declaredAttachments.insert(val.toString().toUtf8());
    }
    if (declaredAttachments != actualAttachments) {
      setError(error, QStringLiteral("XDC manifest attachments list does not match directory."));
      return false;
    }
  }
  return true;
}

QByteArrayList parseCsvRow(const QByteArray &line, bool *ok) {
  QByteArrayList fields;
  QByteArray field;
  bool quoted = false;
  bool quoteClosed = false;
  *ok = false;
  for (qsizetype index = 0; index < line.size(); ++index) {
    const char character = line.at(index);
    if (quoted) {
      if (character == '"') {
        if (index + 1 < line.size() && line.at(index + 1) == '"') {
          field.append('"');
          ++index;
        } else {
          quoted = false;
          quoteClosed = true;
        }
      } else {
        field.append(character);
      }
    } else if (character == ',') {
      fields.append(field);
      field.clear();
      quoteClosed = false;
    } else if (character == '"' && field.isEmpty() && !quoteClosed) {
      quoted = true;
    } else {
      if (quoteClosed) {
        return {};
      }
      field.append(character);
    }
  }
  if (quoted) {
    return {};
  }
  fields.append(field);
  *ok = true;
  return fields;
}

bool parseUnsigned(const QByteArray &text, quint64 *value) {
  if (text.isEmpty()) {
    return false;
  }
  quint64 result = 0;
  for (const char character : text) {
    if (character < '0' || character > '9') {
      return false;
    }
    const quint64 digit = static_cast<quint64>(character - '0');
    if (result > (std::numeric_limits<quint64>::max() - digit) / 10U) {
      return false;
    }
    result = result * 10U + digit;
  }
  *value = result;
  return true;
}

class TimestampCsvStreamValidator final {
public:
  TimestampCsvStreamValidator(QByteArray entryName, quint64 mjpegSize)
      : entryName_(std::move(entryName)), mjpegSize_(mjpegSize) {}

  bool feed(QByteArrayView chunk, QString *error) {
    for (const char character : chunk) {
      if (skipLfAfterCr_) {
        skipLfAfterCr_ = false;
        if (character == '\n') {
          continue;
        }
      }
      sawInput_ = true;
      if (character == '\0') {
        setError(error, QStringLiteral("XDC timestamp entry %1 contains NUL bytes.")
                            .arg(QString::fromUtf8(entryName_)));
        return false;
      }
      if (quotePending_) {
        quotePending_ = false;
        if (character == '"') {
          if (!append(character, error)) {
            return false;
          }
          continue;
        }
        quoted_ = false;
      }
      if (quoted_) {
        if (!append(character, error)) {
          return false;
        }
        if (character == '"') {
          quotePending_ = true;
        }
      } else if (character == '\r' || character == '\n') {
        if (!acceptRow(error)) {
          return false;
        }
        skipLfAfterCr_ = character == '\r';
      } else {
        if (!append(character, error)) {
          return false;
        }
        if (character == '"') {
          quoted_ = true;
        }
      }
    }
    return true;
  }

  bool finish(QString *error) {
    if (!sawInput_) {
      setError(error, QStringLiteral("XDC timestamp entry %1 is empty.")
                          .arg(QString::fromUtf8(entryName_)));
      return false;
    }
    if (quotePending_) {
      quotePending_ = false;
      quoted_ = false;
    }
    if (quoted_) {
      setError(error, QStringLiteral("XDC timestamp entry %1 has an unterminated quoted field.")
                          .arg(QString::fromUtf8(entryName_)));
      return false;
    }
    if (!logicalRow_.isEmpty() && !acceptRow(error)) {
      return false;
    }
    if (!hasHeader_ || rowCount_ == 0) {
      setError(error, QStringLiteral("XDC timestamp entry %1 has no frame rows.")
                          .arg(QString::fromUtf8(entryName_)));
      return false;
    }
    if (totalBytes_ != mjpegSize_) {
      setError(error, QStringLiteral("XDC timestamp bytes in %1 do not cover the MJPEG entry.")
                          .arg(QString::fromUtf8(entryName_)));
      return false;
    }
    return true;
  }

private:
  bool append(char character, QString *error) {
    constexpr qsizetype kMaxLogicalRowBytes = 4 * 1024 * 1024;
    if (logicalRow_.size() >= kMaxLogicalRowBytes) {
      setError(error, QStringLiteral("XDC timestamp entry %1 has a row over 4 MiB.")
                          .arg(QString::fromUtf8(entryName_)));
      return false;
    }
    logicalRow_.push_back(character);
    return true;
  }

  bool acceptRow(QString *error) {
    if (logicalRow_.isEmpty()) {
      return true;
    }
    bool ok = false;
    const QByteArrayList fields = parseCsvRow(logicalRow_, &ok);
    logicalRow_.clear();
    if (!ok) {
      setError(error, QStringLiteral("XDC timestamp entry %1 has a malformed row.")
                          .arg(QString::fromUtf8(entryName_)));
      return false;
    }
    constexpr qsizetype kMaxFieldBytes = 1024 * 1024;
    for (const QByteArray &field : fields) {
      if (field.size() > kMaxFieldBytes) {
        setError(error, QStringLiteral("XDC timestamp entry %1 has a field over 1 MiB.")
                            .arg(QString::fromUtf8(entryName_)));
        return false;
      }
    }
    if (!hasHeader_) {
      columnCount_ = fields.size();
      for (int index = 0; index < fields.size(); ++index) {
        if (fields.at(index) == QByteArrayLiteral("bytes")) {
          if (bytesColumn_ >= 0) {
            setError(error, QStringLiteral("XDC timestamp entry %1 repeats its bytes column.")
                                .arg(QString::fromUtf8(entryName_)));
            return false;
          }
          bytesColumn_ = index;
        }
      }
      if (bytesColumn_ < 0) {
        setError(error, QStringLiteral("XDC timestamp entry %1 has no bytes column.")
                            .arg(QString::fromUtf8(entryName_)));
        return false;
      }
      hasHeader_ = true;
      return true;
    }
    quint64 bytes = 0;
    if (fields.size() != columnCount_ || !parseUnsigned(fields.value(bytesColumn_), &bytes) ||
        bytes == 0) {
      setError(error, QStringLiteral("XDC timestamp entry %1 has a malformed row.")
                          .arg(QString::fromUtf8(entryName_)));
      return false;
    }
    if (totalBytes_ > mjpegSize_ || bytes > mjpegSize_ - totalBytes_) {
      setError(error, QStringLiteral("XDC timestamp bytes in %1 exceed the MJPEG entry.")
                          .arg(QString::fromUtf8(entryName_)));
      return false;
    }
    totalBytes_ += bytes;
    ++rowCount_;
    return true;
  }

  QByteArray entryName_;
  quint64 mjpegSize_ = 0;
  QByteArray logicalRow_;
  qsizetype columnCount_ = 0;
  int bytesColumn_ = -1;
  quint64 totalBytes_ = 0;
  quint64 rowCount_ = 0;
  bool sawInput_ = false;
  bool hasHeader_ = false;
  bool quoted_ = false;
  bool quotePending_ = false;
  bool skipLfAfterCr_ = false;
};

template <typename EntryType>
bool readEntryBytes(std::istream &input, const EntryType &entry, QByteArray *bytes,
                    QString *error) {
  if (entry.size > static_cast<quint64>(std::numeric_limits<qsizetype>::max())) {
    setError(error, QStringLiteral("XDC entry is too large for an in-memory read."));
    return false;
  }
  try {
    bytes->resize(static_cast<qsizetype>(entry.size));
  } catch (const std::bad_alloc &) {
    setError(error, QStringLiteral("XDC entry could not be allocated in memory."));
    return false;
  }
  if (!seekInput(input, entry.offset)) {
    setError(error, QStringLiteral("Could not seek to the XDC entry."));
    return false;
  }
  quint64 remaining = entry.size;
  quint64 copied = 0;
  while (remaining > 0) {
    const std::size_t chunk = static_cast<std::size_t>(
        std::min<quint64>(remaining, static_cast<quint64>(kCopyBufferSize)));
    if (!readExact(input, bytes->data() + static_cast<qsizetype>(copied), chunk)) {
      bytes->clear();
      setError(error, QStringLiteral("XDC entry is truncated."));
      return false;
    }
    copied += chunk;
    remaining -= chunk;
  }
  return true;
}

template <typename EntryType>
bool verifyEntryCrc(std::istream &input, const QByteArray &name, const EntryType &entry,
                    QString *error) {
  if (!seekInput(input, entry.offset)) {
    setError(error, QStringLiteral("Could not seek to XDC entry %1.")
                        .arg(QString::fromUtf8(name)));
    return false;
  }
  std::vector<char> buffer(kCopyBufferSize);
  quint64 remaining = entry.size;
  quint32 crc = 0xFFFFFFFFU;
  while (remaining > 0) {
    const std::size_t chunk = static_cast<std::size_t>(
        std::min<quint64>(remaining, static_cast<quint64>(buffer.size())));
    if (!readExact(input, buffer.data(), chunk)) {
      setError(error, QStringLiteral("XDC entry %1 is truncated.")
                          .arg(QString::fromUtf8(name)));
      return false;
    }
    crc = updateCrc32(crc, buffer.data(), chunk);
    remaining -= chunk;
  }
  crc ^= 0xFFFFFFFFU;
  if (crc != entry.crc32) {
    setError(error, QStringLiteral("XDC entry %1 failed CRC-32 validation.")
                        .arg(QString::fromUtf8(name)));
    return false;
  }
  return true;
}

} // namespace

XdcWriteResult writeXdcArchive(const std::filesystem::path &sessionDirectory,
                               const std::filesystem::path &partialPath) {
  XdcWriteResult result;
  std::error_code filesystemError;
  if (!std::filesystem::is_directory(sessionDirectory, filesystemError) || filesystemError) {
    result.error = QStringLiteral("Recording session directory does not exist: %1")
                       .arg(pathString(sessionDirectory));
    return result;
  }

  const std::filesystem::path normalizedOutput =
      std::filesystem::absolute(partialPath, filesystemError).lexically_normal();
  if (filesystemError) {
    result.error = QStringLiteral("Could not resolve the XDC output path: %1")
                       .arg(pathString(partialPath));
    return result;
  }

  const std::filesystem::path rightEyeVideo =
      pathFromName(sessionDirectory, QByteArrayLiteral("Right Eye.mjpeg"));
  const std::filesystem::path rightEyeTimestamps =
      pathFromName(sessionDirectory, QByteArrayLiteral("Right Eye_timestamps.csv"));
  const bool hasRightEyeVideo = QFileInfo(pathString(rightEyeVideo)).isFile();
  const bool hasRightEyeTimestamps = QFileInfo(pathString(rightEyeTimestamps)).isFile();
  if (hasRightEyeVideo != hasRightEyeTimestamps) {
    result.error = QStringLiteral("Recording session contains an incomplete right-eye stream pair.");
    return result;
  }
  const bool binocular = hasRightEyeVideo;
  const std::filesystem::path rightEyeTracking = sessionDirectory / L"right_eye_tracking.csv";
  const bool hasRightEyeTracking = QFileInfo(pathString(rightEyeTracking)).isFile();
  if (hasRightEyeTracking && !binocular) {
    result.error = QStringLiteral(
        "Recording session contains right-eye analysis without a right-eye stream pair.");
    return result;
  }
  const quint32 canonicalEntryCount =
      hasRightEyeTracking ? kBinocularTrackingEntryCount
                          : binocular ? kBinocularEntryCount : kLegacyEntryCount;
  const auto &canonicalSources = canonicalSourceNames(canonicalEntryCount);

  std::vector<QByteArray> sourceNames = canonicalSources;
  std::vector<std::filesystem::path> sourcePaths;
  sourcePaths.reserve(canonicalSources.size() + optionalAttachmentEntryNames().size());
  for (std::size_t index = 0; index < canonicalSources.size(); ++index) {
    const std::filesystem::path resolved = pathFromName(sessionDirectory, canonicalSources[index]);
    const std::filesystem::path normalizedSource =
        std::filesystem::absolute(resolved, filesystemError).lexically_normal();
    if (filesystemError) {
      result.error = QStringLiteral("Could not resolve recording input %1.")
                         .arg(QString::fromUtf8(canonicalSources[index]));
      return result;
    }
    if (normalizedSource == normalizedOutput) {
      result.error = QStringLiteral("XDC output must not overwrite a recording source file.");
      return result;
    }
    sourcePaths.push_back(resolved);
  }

  std::vector<QByteArray> includedAttachments;
  for (const QByteArray &attachmentName : optionalAttachmentEntryNames()) {
    const std::filesystem::path candidate = pathFromName(sessionDirectory, attachmentName);
    std::error_code attachError;
    if (!std::filesystem::is_regular_file(candidate, attachError) || attachError) {
      continue;
    }
    const std::filesystem::path normalizedSource =
        std::filesystem::absolute(candidate, attachError).lexically_normal();
    if (attachError || normalizedSource == normalizedOutput) {
      continue;
    }
    includedAttachments.push_back(attachmentName);
    sourceNames.push_back(attachmentName);
    sourcePaths.push_back(candidate);
  }

  const quint32 entryCount =
      canonicalEntryCount + static_cast<quint32>(includedAttachments.size());

  const auto removePartial = [&partialPath]() {
    std::error_code ignored;
    std::filesystem::remove(partialPath, ignored);
  };
  for (std::size_t index = 0; index < canonicalSources.size(); ++index) {
    filesystemError.clear();
    if (!std::filesystem::is_regular_file(sourcePaths[index], filesystemError) || filesystemError) {
      removePartial();
      result.error = QStringLiteral("Recording session is missing canonical entry %1.")
                         .arg(QString::fromUtf8(sourceNames[index]));
      return result;
    }
  }

  std::ofstream output(partialPath, std::ios::binary | std::ios::out | std::ios::trunc);
  if (!output.is_open()) {
    result.error = QStringLiteral("Could not create XDC partial file: %1")
                       .arg(pathString(partialPath));
    return result;
  }
  const auto fail = [&output, &removePartial, &result](const QString &message) {
    output.close();
    removePartial();
    result.ok = false;
    result.error = message;
    return result;
  };

  std::array<char, kHeaderSize> emptyHeader{};
  if (!writeBytes(output, emptyHeader.data(), emptyHeader.size())) {
    return fail(QStringLiteral("Could not write the XDC header placeholder."));
  }

  struct WriteEntry {
    QByteArray name;
    quint16 mediaType = 0;
    quint32 flags = 0;
    quint64 offset = 0;
    quint64 size = 0;
    quint32 crc32 = 0;
  };
  std::vector<WriteEntry> entries;
  entries.reserve(entryCount);
  quint64 outputOffset = kHeaderSize;

  const QByteArray manifestBytes =
      QJsonDocument(makeManifest(sessionDirectory, canonicalEntryCount, includedAttachments))
          .toJson(QJsonDocument::Compact);
  WriteEntry manifestEntry;
  manifestEntry.name = QByteArrayLiteral("manifest.json");
  manifestEntry.offset = outputOffset;
  manifestEntry.size = static_cast<quint64>(manifestBytes.size());
  quint32 manifestCrc = updateCrc32(0xFFFFFFFFU, manifestBytes.constData(),
                                    static_cast<std::size_t>(manifestBytes.size()));
  manifestEntry.crc32 = manifestCrc ^ 0xFFFFFFFFU;
  if (!writeBytes(output, manifestBytes.constData(), static_cast<std::size_t>(manifestBytes.size()))) {
    return fail(QStringLiteral("Could not write the XDC manifest."));
  }
  outputOffset += manifestEntry.size;
  entries.push_back(manifestEntry);

  std::vector<char> buffer(kCopyBufferSize);
  for (std::size_t index = 0; index < sourcePaths.size(); ++index) {
    WriteEntry entry;
    entry.name = sourceNames[index];
    entry.offset = outputOffset;
    std::ifstream input(sourcePaths[index], std::ios::binary);
    if (!input.is_open()) {
      return fail(QStringLiteral("Could not open recording input %1.")
                      .arg(QString::fromUtf8(entry.name)));
    }
    quint32 crc = 0xFFFFFFFFU;
    while (input) {
      input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
      const std::streamsize count = input.gcount();
      if (count > 0) {
        const auto unsignedCount = static_cast<std::size_t>(count);
        if (!writeBytes(output, buffer.data(), unsignedCount)) {
          return fail(QStringLiteral("Could not stream recording input %1 into XDC.")
                          .arg(QString::fromUtf8(entry.name)));
        }
        if (entry.size > std::numeric_limits<quint64>::max() -
                             static_cast<quint64>(unsignedCount)) {
          return fail(QStringLiteral("Recording input %1 is too large.")
                          .arg(QString::fromUtf8(entry.name)));
        }
        entry.size += static_cast<quint64>(unsignedCount);
        crc = updateCrc32(crc, buffer.data(), unsignedCount);
      }
    }
    if (!input.eof() || input.bad()) {
      return fail(QStringLiteral("Could not read recording input %1.")
                      .arg(QString::fromUtf8(entry.name)));
    }
    if (outputOffset > std::numeric_limits<quint64>::max() - entry.size) {
      return fail(QStringLiteral("XDC payload size overflow."));
    }
    outputOffset += entry.size;
    entry.crc32 = crc ^ 0xFFFFFFFFU;
    entries.push_back(entry);
  }

  const quint64 directoryOffset = outputOffset;
  for (const WriteEntry &entry : entries) {
    if (entry.name.isEmpty() || entry.name.size() > std::numeric_limits<quint16>::max()) {
      return fail(QStringLiteral("XDC entry name is too long."));
    }
    if (!writeLittleEndian16(output, static_cast<quint16>(entry.name.size())) ||
        !writeLittleEndian16(output, entry.mediaType) ||
        !writeLittleEndian32(output, entry.flags) ||
        !writeLittleEndian64(output, entry.offset) ||
        !writeLittleEndian64(output, entry.size) ||
        !writeLittleEndian32(output, entry.crc32) ||
        !writeLittleEndian32(output, 0) ||
        !writeBytes(output, entry.name.constData(), static_cast<std::size_t>(entry.name.size()))) {
      return fail(QStringLiteral("Could not write the XDC directory."));
    }
    const quint64 recordSize = kDirectoryRecordSize + static_cast<quint64>(entry.name.size());
    if (outputOffset > std::numeric_limits<quint64>::max() - recordSize) {
      return fail(QStringLiteral("XDC directory size overflow."));
    }
    outputOffset += recordSize;
  }
  const quint64 directorySize = outputOffset - directoryOffset;

  std::array<char, kHeaderSize> header{};
  std::memcpy(header.data(), "XDC1", 4);
  putLittleEndian16(header.data() + 4, 1);
  putLittleEndian16(header.data() + 6, 0);
  putLittleEndian32(header.data() + 8, 0);
  putLittleEndian32(header.data() + 12, entryCount);
  putLittleEndian64(header.data() + 16, manifestEntry.offset);
  putLittleEndian64(header.data() + 24, manifestEntry.size);
  putLittleEndian64(header.data() + 32, directoryOffset);
  putLittleEndian64(header.data() + 40, directorySize);
  output.seekp(0, std::ios::beg);
  if (!output || !writeBytes(output, header.data(), header.size())) {
    return fail(QStringLiteral("Could not finalize the XDC header."));
  }
  output.flush();
  if (!output) {
    return fail(QStringLiteral("Could not flush the XDC partial file."));
  }
  output.close();
  if (!output) {
    removePartial();
    result.error = QStringLiteral("Could not close the XDC partial file.");
    return result;
  }

  result.ok = true;
  result.error.clear();
  return result;
}

bool XdcArchive::open(const std::filesystem::path &path, QString *error) {
  close();
  setError(error, {});
  std::ifstream input(path, std::ios::binary);
  if (!input.is_open()) {
    setError(error, QStringLiteral("Could not open XDC file: %1").arg(pathString(path)));
    return false;
  }
  input.seekg(0, std::ios::end);
  const std::streamoff end = input.tellg();
  if (end < 0) {
    setError(error, QStringLiteral("Could not determine XDC file size."));
    return false;
  }
  const quint64 fileSize = static_cast<quint64>(end);
  if (fileSize < kHeaderSize || !seekInput(input, 0)) {
    setError(error, QStringLiteral("XDC file is truncated before its 48-byte header."));
    return false;
  }
  std::array<char, kHeaderSize> header{};
  if (!readExact(input, header.data(), header.size())) {
    setError(error, QStringLiteral("Could not read the complete XDC header."));
    return false;
  }
  if (std::memcmp(header.data(), "XDC1", 4) != 0) {
    setError(error, QStringLiteral("Unknown XDC magic; expected XDC1."));
    return false;
  }
  const quint16 majorVersion = littleEndian16(header.data() + 4);
  const quint16 minorVersion = littleEndian16(header.data() + 6);
  if (majorVersion != 1 || minorVersion != 0) {
    setError(error, QStringLiteral("Unsupported XDC version %1.%2.")
                        .arg(majorVersion)
                        .arg(minorVersion));
    return false;
  }
  if (littleEndian32(header.data() + 8) != 0) {
    setError(error, QStringLiteral("XDC v1 header flags must be zero."));
    return false;
  }
  const quint32 entryCount = littleEndian32(header.data() + 12);
  const quint32 maxAllowedEntries =
      kBinocularTrackingEntryCount +
      static_cast<quint32>(optionalAttachmentEntryNames().size());
  if (entryCount < kLegacyEntryCount || entryCount > maxAllowedEntries) {
    setError(error, QStringLiteral("XDC v1 entry count %1 is out of valid range.")
                        .arg(entryCount));
    return false;
  }

  const quint64 manifestOffset = littleEndian64(header.data() + 16);
  const quint64 manifestSize = littleEndian64(header.data() + 24);
  const quint64 directoryOffset = littleEndian64(header.data() + 32);
  const quint64 directorySize = littleEndian64(header.data() + 40);
  if (manifestOffset < kHeaderSize || !rangeWithin(manifestOffset, manifestSize, fileSize)) {
    setError(error, QStringLiteral("XDC manifest range is outside the file."));
    return false;
  }
  if (directoryOffset < kHeaderSize || !rangeWithin(directoryOffset, directorySize, fileSize) ||
      directorySize != fileSize - directoryOffset) {
    setError(error, QStringLiteral("XDC directory is not a complete end-of-file range."));
    return false;
  }

  std::map<QByteArray, Entry> parsedEntries;
  const auto &allKnownCanonicalNames = canonicalEntryNames(kBinocularTrackingEntryCount);
  quint64 remainingDirectory = directorySize;
  if (!seekInput(input, directoryOffset)) {
    setError(error, QStringLiteral("Could not seek to the XDC directory."));
    return false;
  }
  for (quint32 recordIndex = 0; recordIndex < entryCount; ++recordIndex) {
    if (remainingDirectory < kDirectoryRecordSize) {
      setError(error, QStringLiteral("XDC directory record is truncated."));
      return false;
    }
    std::array<char, kDirectoryRecordSize> record{};
    if (!readExact(input, record.data(), record.size())) {
      setError(error, QStringLiteral("Could not read an XDC directory record."));
      return false;
    }
    remainingDirectory -= kDirectoryRecordSize;
    const quint16 nameLength = littleEndian16(record.data());
    Entry entry;
    entry.mediaType = littleEndian16(record.data() + 2);
    entry.flags = littleEndian32(record.data() + 4);
    entry.offset = littleEndian64(record.data() + 8);
    entry.size = littleEndian64(record.data() + 16);
    entry.crc32 = littleEndian32(record.data() + 24);
    const quint32 reserved = littleEndian32(record.data() + 28);
    if (reserved != 0) {
      setError(error, QStringLiteral("XDC v1 directory reserved fields must be zero."));
      return false;
    }
    if (entry.flags != 0) {
      setError(error, QStringLiteral("XDC v1 entry flags must be zero."));
      return false;
    }
    if (nameLength == 0 || nameLength > remainingDirectory) {
      setError(error, QStringLiteral("XDC directory entry name is truncated."));
      return false;
    }
    QByteArray name(static_cast<qsizetype>(nameLength), Qt::Uninitialized);
    if (!readExact(input, name.data(), nameLength)) {
      setError(error, QStringLiteral("Could not read an XDC directory entry name."));
      return false;
    }
    remainingDirectory -= nameLength;
    if (name.contains('\0') || name.contains('/') || name.contains('\\') ||
        name.contains("..")) {
      setError(error, QStringLiteral("XDC directory contains an unsafe entry name."));
      return false;
    }
    const bool isCanonicalName =
        std::find(allKnownCanonicalNames.begin(), allKnownCanonicalNames.end(), name) !=
        allKnownCanonicalNames.end();
    if (!isCanonicalName && !isOptionalAttachmentEntryName(name)) {
      setError(error, QStringLiteral("XDC directory contains non-canonical entry %1.")
                          .arg(QString::fromUtf8(name)));
      return false;
    }
    if (parsedEntries.find(name) != parsedEntries.end()) {
      setError(error, QStringLiteral("XDC directory contains duplicate entry %1.")
                          .arg(QString::fromUtf8(name)));
      return false;
    }
    if (entry.offset < kHeaderSize || !rangeWithin(entry.offset, entry.size, fileSize) ||
        entry.offset > directoryOffset || entry.size > directoryOffset - entry.offset) {
      setError(error, QStringLiteral("XDC entry %1 has an out-of-file range.")
                          .arg(QString::fromUtf8(name)));
      return false;
    }
    parsedEntries.emplace(name, entry);
  }
  if (remainingDirectory != 0) {
    setError(error, QStringLiteral("XDC directory size does not match its declared records."));
    return false;
  }

  const bool hasRightEyeVideo = parsedEntries.count(QByteArrayLiteral("Right Eye.mjpeg")) > 0;
  const bool hasRightEyeTimestamps =
      parsedEntries.count(QByteArrayLiteral("Right Eye_timestamps.csv")) > 0;
  if (hasRightEyeVideo != hasRightEyeTimestamps) {
    setError(error, QStringLiteral("XDC directory contains an incomplete right-eye stream pair."));
    return false;
  }
  const bool binocular = hasRightEyeVideo;
  const bool hasRightTracking =
      parsedEntries.count(QByteArrayLiteral("right_eye_tracking.csv")) > 0;
  if (hasRightTracking && !binocular) {
    setError(error,
             QStringLiteral("XDC directory contains right_eye_tracking.csv without binocular video."));
    return false;
  }
  const quint32 canonicalEntryCount =
      hasRightTracking ? kBinocularTrackingEntryCount
                       : binocular ? kBinocularEntryCount : kLegacyEntryCount;
  const auto &expectedEntryNames = canonicalEntryNames(canonicalEntryCount);
  for (const QByteArray &name : expectedEntryNames) {
    if (parsedEntries.find(name) == parsedEntries.end()) {
      setError(error, QStringLiteral("XDC directory is missing canonical entry %1.")
                          .arg(QString::fromUtf8(name)));
      return false;
    }
  }
  std::set<QByteArray> actualAttachments;
  for (const auto &item : parsedEntries) {
    if (isOptionalAttachmentEntryName(item.first)) {
      actualAttachments.insert(item.first);
    }
  }
  if (parsedEntries.size() != canonicalEntryCount + actualAttachments.size()) {
    setError(error, QStringLiteral("XDC directory contains unexpected entries."));
    return false;
  }

  const Entry &manifestEntry = parsedEntries.at(QByteArrayLiteral("manifest.json"));
  if (manifestEntry.offset != manifestOffset || manifestEntry.size != manifestSize) {
    setError(error, QStringLiteral("XDC header manifest range does not match the directory."));
    return false;
  }

  std::vector<std::pair<QByteArray, Entry>> rangedEntries;
  rangedEntries.reserve(parsedEntries.size());
  for (const auto &item : parsedEntries) {
    if (item.second.size != 0) {
      rangedEntries.push_back(item);
    }
  }
  std::sort(rangedEntries.begin(), rangedEntries.end(),
            [](const auto &left, const auto &right) {
              return left.second.offset < right.second.offset;
            });
  for (std::size_t index = 1; index < rangedEntries.size(); ++index) {
    const Entry &previous = rangedEntries[index - 1].second;
    const Entry &current = rangedEntries[index].second;
    if (current.offset < previous.offset + previous.size) {
      setError(error, QStringLiteral("XDC payload entries overlap."));
      return false;
    }
  }

  for (const auto &item : parsedEntries) {
    if (item.first == QByteArrayLiteral("Scene_timestamps.csv") ||
        item.first == QByteArrayLiteral("Left Eye_timestamps.csv") ||
        item.first == QByteArrayLiteral("Right Eye_timestamps.csv")) {
      continue;
    }
    if (!verifyEntryCrc(input, item.first, item.second, error)) {
      return false;
    }
  }

  QByteArray manifestBytes;
  if (!readEntryBytes(input, manifestEntry, &manifestBytes, error)) {
    return false;
  }
  QJsonParseError parseError;
  const QJsonDocument manifestDocument = QJsonDocument::fromJson(manifestBytes, &parseError);
  if (parseError.error != QJsonParseError::NoError || !manifestDocument.isObject()) {
    setError(error, QStringLiteral("XDC manifest.json is malformed JSON."));
    return false;
  }
  const QJsonObject parsedManifest = manifestDocument.object();
  if (!validateManifestObject(parsedManifest, canonicalEntryCount, actualAttachments, error)) {
    return false;
  }

  path_ = path;
  entries_ = std::move(parsedEntries);
  manifest_ = parsedManifest;
  const auto validateTimestamps = [this, error](const QByteArray &timestampName,
                                                 const QByteArray &videoName) {
    TimestampCsvStreamValidator validator(timestampName, entrySize(videoName));
    QString parseError;
    QString visitError;
    if (!visitEntryChunks(
            timestampName,
            [&](QByteArrayView chunk) {
              return validator.feed(chunk, &parseError);
            },
            &visitError)) {
      setError(error, parseError.isEmpty() ? visitError : parseError);
      return false;
    }
    if (!validator.finish(&parseError)) {
      setError(error, parseError);
      return false;
    }
    return true;
  };
  if (!validateTimestamps(QByteArrayLiteral("Scene_timestamps.csv"),
                          QByteArrayLiteral("Scene.mjpeg")) ||
      !validateTimestamps(QByteArrayLiteral("Left Eye_timestamps.csv"),
                          QByteArrayLiteral("Left Eye.mjpeg")) ||
      (binocular &&
       !validateTimestamps(QByteArrayLiteral("Right Eye_timestamps.csv"),
                           QByteArrayLiteral("Right Eye.mjpeg")))) {
    const QString validationError = error != nullptr ? *error : QString();
    close();
    setError(error, validationError);
    return false;
  }
  return true;
}

void XdcArchive::close() {
  path_.clear();
  entries_.clear();
  manifest_ = {};
}

bool XdcArchive::isOpen() const noexcept {
  return !path_.empty() && entries_.size() >= kLegacyEntryCount;
}

QList<QByteArray> XdcArchive::entryNames() const {
  QList<QByteArray> names;
  names.reserve(static_cast<qsizetype>(entries_.size()));
  for (const auto &item : entries_) {
    names.push_back(item.first);
  }
  return names;
}

quint64 XdcArchive::entrySize(const QByteArray &name) const {
  const auto found = entries_.find(name);
  return found == entries_.end() ? 0 : found->second.size;
}

QByteArray XdcArchive::readEntry(const QByteArray &name, QString *error) {
  setError(error, {});
  const auto found = entries_.find(name);
  if (!isOpen() || found == entries_.end()) {
    setError(error, QStringLiteral("XDC entry %1 is not available.").arg(QString::fromUtf8(name)));
    return {};
  }
  std::ifstream input(path_, std::ios::binary);
  if (!input.is_open()) {
    setError(error, QStringLiteral("Could not reopen XDC file for reading."));
    return {};
  }
  QByteArray bytes;
  if (!readEntryBytes(input, found->second, &bytes, error)) {
    return {};
  }
  quint32 crc = updateCrc32(0xFFFFFFFFU, bytes.constData(), static_cast<std::size_t>(bytes.size()));
  crc ^= 0xFFFFFFFFU;
  if (crc != found->second.crc32) {
    setError(error, QStringLiteral("XDC entry %1 failed CRC-32 validation.")
                        .arg(QString::fromUtf8(name)));
    return {};
  }
  return bytes;
}

bool XdcArchive::visitEntryChunks(const QByteArray &name,
                                  const XdcEntryChunkVisitor &visitor,
                                  QString *error) {
  setError(error, {});
  const auto found = entries_.find(name);
  if (!isOpen() || found == entries_.end()) {
    setError(error, QStringLiteral("XDC entry %1 is not available.").arg(QString::fromUtf8(name)));
    return false;
  }
  if (!visitor) {
    setError(error, QStringLiteral("XDC entry chunk visitor is empty."));
    return false;
  }
  std::ifstream input(path_, std::ios::binary);
  if (!input.is_open() || !seekInput(input, found->second.offset)) {
    setError(error, QStringLiteral("Could not reopen XDC entry %1 for streaming.")
                        .arg(QString::fromUtf8(name)));
    return false;
  }

  std::vector<char> buffer(kCopyBufferSize);
  quint64 remaining = found->second.size;
  quint32 crc = 0xFFFFFFFFU;
  while (remaining > 0) {
    const std::size_t chunk = static_cast<std::size_t>(
        std::min<quint64>(remaining, static_cast<quint64>(buffer.size())));
    if (!readExact(input, buffer.data(), chunk)) {
      setError(error, QStringLiteral("XDC entry %1 is truncated while streaming.")
                          .arg(QString::fromUtf8(name)));
      return false;
    }
    crc = updateCrc32(crc, buffer.data(), chunk);
    if (!visitor(QByteArrayView(buffer.data(), static_cast<qsizetype>(chunk)))) {
      setError(error, QStringLiteral("XDC entry %1 chunk visitor rejected the data.")
                          .arg(QString::fromUtf8(name)));
      return false;
    }
    remaining -= static_cast<quint64>(chunk);
  }
  crc ^= 0xFFFFFFFFU;
  if (crc != found->second.crc32) {
    setError(error, QStringLiteral("XDC entry %1 failed CRC-32 validation while streaming.")
                        .arg(QString::fromUtf8(name)));
    return false;
  }
  return true;
}

QByteArray XdcArchive::readRange(const QByteArray &name, quint64 relativeOffset,
                                 quint64 length, QString *error) {
  setError(error, {});
  const auto found = entries_.find(name);
  if (!isOpen() || found == entries_.end()) {
    setError(error, QStringLiteral("XDC entry %1 is not available.").arg(QString::fromUtf8(name)));
    return {};
  }
  const Entry &entry = found->second;
  if (relativeOffset > entry.size || length > entry.size - relativeOffset) {
    setError(error, QStringLiteral("Requested XDC range exceeds entry %1.")
                        .arg(QString::fromUtf8(name)));
    return {};
  }
  Entry range = entry;
  range.offset += relativeOffset;
  range.size = length;
  std::ifstream input(path_, std::ios::binary);
  if (!input.is_open()) {
    setError(error, QStringLiteral("Could not reopen XDC file for range reading."));
    return {};
  }
  QByteArray bytes;
  if (!readEntryBytes(input, range, &bytes, error)) {
    return {};
  }
  return bytes;
}

QJsonObject XdcArchive::manifest() const {
  return manifest_;
}

bool validateXdcArchive(const std::filesystem::path &path, QString *error) {
  XdcArchive archive;
  return archive.open(path, error);
}

} // namespace etcap
