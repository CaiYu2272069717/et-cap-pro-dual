#include "recording_playback_data.h"

#include "xdc_container.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <set>
#include <utility>
#include <vector>

#include <QtCore/QByteArray>
#include <QtCore/QHash>
#include <QtCore/QStringDecoder>
#include <QtCore/QStringList>

namespace etcap {
namespace {

constexpr auto kSceneTimestampsName = "Scene_timestamps.csv";
constexpr auto kEyeTimestampsName = "Left Eye_timestamps.csv";
constexpr auto kRightEyeTimestampsName = "Right Eye_timestamps.csv";
constexpr auto kTrackingName = "eye_tracking.csv";
constexpr auto kRightTrackingName = "right_eye_tracking.csv";
constexpr auto kSceneVideoName = "Scene.mjpeg";
constexpr auto kEyeVideoName = "Left Eye.mjpeg";
constexpr auto kRightEyeVideoName = "Right Eye.mjpeg";
constexpr std::size_t kNoIndex = std::numeric_limits<std::size_t>::max();
constexpr qsizetype kMaxCsvFieldBytes = 1024 * 1024;
constexpr quint64 kMaxCsvRowBytes = 4ULL * 1024ULL * 1024ULL;
constexpr qsizetype kMaxCsvFieldsPerRow = 65536;
constexpr quint64 kMaxIndexEntries = 10000000ULL;
constexpr quint64 kMaxJpegBytes = 64ULL * 1024ULL * 1024ULL;

void setError(QString *error, const QString &message) {
  if (error != nullptr) {
    *error = message;
  }
}

bool decodeUtf8(const QByteArray &bytes, QString *value) {
  QStringDecoder decoder(QStringDecoder::Utf8);
  *value = decoder.decode(bytes);
  return !decoder.hasError();
}

bool buildHeaderMap(const QStringList &header, const QStringList &required,
                    QHash<QString, int> *columns, QString *error) {
  columns->clear();
  for (int index = 0; index < header.size(); ++index) {
    const QString &name = header.at(index);
    if (name.isEmpty() || columns->contains(name)) {
      setError(error, QStringLiteral("CSV has an empty or duplicate header: %1").arg(name));
      return false;
    }
    columns->insert(name, index);
  }
  for (const QString &name : required) {
    if (!columns->contains(name)) {
      setError(error, QStringLiteral("CSV is missing required header: %1").arg(name));
      return false;
    }
  }
  return true;
}

class StreamingCsvParser final {
public:
  using RowVisitor = std::function<bool(const QByteArrayList &, quint64, QString *)>;

  explicit StreamingCsvParser(RowVisitor visitor) : visitor_(std::move(visitor)) {}

  bool feed(QByteArrayView chunk, QString *error) {
    for (const char character : chunk) {
      if (skipLfAfterCr_) {
        skipLfAfterCr_ = false;
        if (character == '\n') {
          continue;
        }
      }
      sawInput_ = true;
      ++rowBytes_;
      if (rowBytes_ > kMaxCsvRowBytes) {
        setError(error, QStringLiteral("CSV logical row exceeds the 4 MiB limit"));
        return false;
      }
      if (character == '\0') {
        setError(error, QStringLiteral("CSV contains NUL bytes"));
        return false;
      }
      if (!consume(character, error)) {
        return false;
      }
    }
    return true;
  }

  bool finish(QString *error) {
    if (!sawInput_) {
      setError(error, QStringLiteral("CSV is empty"));
      return false;
    }
    if (quotePending_) {
      quotePending_ = false;
      quoted_ = false;
      closedQuote_ = true;
    }
    if (quoted_) {
      setError(error, QStringLiteral("CSV contains an unterminated quoted field"));
      return false;
    }
    if (!row_.empty() || !field_.isEmpty() || closedQuote_ || !atFieldStart_) {
      return finishRow(error);
    }
    return true;
  }

private:
  bool append(char character, QString *error) {
    if (field_.size() >= kMaxCsvFieldBytes) {
      setError(error, QStringLiteral("CSV field exceeds the 1 MiB limit"));
      return false;
    }
    field_.push_back(character);
    return true;
  }

  bool finishField(QString *error) {
    if (row_.size() >= kMaxCsvFieldsPerRow) {
      setError(error, QStringLiteral("CSV row has too many fields"));
      return false;
    }
    row_.push_back(std::move(field_));
    field_.clear();
    closedQuote_ = false;
    atFieldStart_ = true;
    return true;
  }

  bool finishRow(QString *error) {
    if (!finishField(error)) {
      return false;
    }
    ++rowNumber_;
    if (!visitor_(row_, rowNumber_, error)) {
      return false;
    }
    row_.clear();
    rowBytes_ = 0;
    return true;
  }

  bool consume(char character, QString *error) {
    bool reprocess = true;
    while (reprocess) {
      reprocess = false;
      if (quotePending_) {
        quotePending_ = false;
        if (character == '"') {
          if (!append('"', error)) {
            return false;
          }
          continue;
        }
        quoted_ = false;
        closedQuote_ = true;
        reprocess = true;
        continue;
      }
      if (quoted_) {
        if (character == '"') {
          quotePending_ = true;
        } else if (!append(character, error)) {
          return false;
        }
        continue;
      }
      if (closedQuote_ && character != ',' && character != '\r' && character != '\n') {
        setError(error, QStringLiteral("CSV contains characters after a closing quote"));
        return false;
      }
      if (character == '"') {
        if (!atFieldStart_) {
          setError(error, QStringLiteral("CSV contains a quote inside an unquoted field"));
          return false;
        }
        quoted_ = true;
        atFieldStart_ = false;
      } else if (character == ',') {
        if (!finishField(error)) {
          return false;
        }
      } else if (character == '\r' || character == '\n') {
        if (!finishRow(error)) {
          return false;
        }
        skipLfAfterCr_ = character == '\r';
      } else {
        atFieldStart_ = false;
        if (!append(character, error)) {
          return false;
        }
      }
    }
    return true;
  }

  RowVisitor visitor_;
  QByteArrayList row_;
  QByteArray field_;
  quint64 rowNumber_ = 0;
  quint64 rowBytes_ = 0;
  bool sawInput_ = false;
  bool quoted_ = false;
  bool quotePending_ = false;
  bool closedQuote_ = false;
  bool atFieldStart_ = true;
  bool skipLfAfterCr_ = false;
};

using CsvRowVisitor = std::function<bool(const QStringList &, const QHash<QString, int> &,
                                         quint64, QString *)>;

bool streamCsvEntry(XdcArchive *archive, const QByteArray &name, const QStringList &required,
                    const CsvRowVisitor &rowVisitor, QString *error) {
  bool hasHeader = false;
  qsizetype columnCount = 0;
  QHash<QString, int> columns;
  QString parseError;
  StreamingCsvParser parser(
      [&](const QByteArrayList &encodedRow, quint64 rowNumber, QString *rowError) {
        QStringList row;
        row.reserve(encodedRow.size());
        for (const QByteArray &encodedField : encodedRow) {
          QString decodedField;
          if (!decodeUtf8(encodedField, &decodedField)) {
            setError(rowError, QStringLiteral("CSV contains invalid UTF-8"));
            return false;
          }
          row.push_back(std::move(decodedField));
        }
        if (!hasHeader) {
          if (!buildHeaderMap(row, required, &columns, rowError)) {
            return false;
          }
          hasHeader = true;
          columnCount = row.size();
          return true;
        }
        if (row.size() != columnCount) {
          setError(rowError, QStringLiteral("CSV row %1 has the wrong field count").arg(rowNumber));
          return false;
        }
        return rowVisitor(row, columns, rowNumber, rowError);
      });
  QString visitError;
  if (!archive->visitEntryChunks(
          name,
          [&](QByteArrayView chunk) {
            return parser.feed(chunk, &parseError);
          },
          &visitError)) {
    setError(error, parseError.isEmpty() ? visitError : parseError);
    return false;
  }
  if (!parser.finish(&parseError)) {
    setError(error, parseError);
    return false;
  }
  if (!hasHeader) {
    setError(error, QStringLiteral("CSV has no header row"));
    return false;
  }
  return true;
}

const QString &fieldAt(const QStringList &row, const QHash<QString, int> &columns,
                       const QString &name) {
  return row.at(columns.value(name));
}

bool parseUnsigned(const QString &text, quint64 maximum, quint64 *value) {
  if (text.isEmpty()) {
    return false;
  }
  for (const QChar character : text) {
    if (!character.isDigit()) {
      return false;
    }
  }
  bool ok = false;
  const quint64 parsed = text.toULongLong(&ok, 10);
  if (!ok || parsed > maximum) {
    return false;
  }
  *value = parsed;
  return true;
}

bool parseFiniteDouble(const QString &text, double *value) {
  if (text.isEmpty() || text.trimmed() != text) {
    return false;
  }
  bool ok = false;
  const double parsed = text.toDouble(&ok);
  if (!ok || !std::isfinite(parsed)) {
    return false;
  }
  *value = parsed;
  return true;
}

bool parseBoolean(const QString &text, bool *value) {
  if (text == QStringLiteral("0")) {
    *value = false;
    return true;
  }
  if (text == QStringLiteral("1")) {
    *value = true;
    return true;
  }
  return false;
}

struct IndexedVideoFrame {
  double steadySeconds = 0.0;
  std::uint32_t sequence = 0;
  int width = 0;
  int height = 0;
  quint64 offset = 0;
  quint64 bytes = 0;
};

bool parseTimestampIndex(XdcArchive *archive, const QByteArray &entryName, quint64 videoSize,
                         std::vector<IndexedVideoFrame> *orderedFrames,
                         std::map<std::uint32_t, IndexedVideoFrame> *keyedFrames,
                         quint64 *totalIndexEntries, QString *error) {
  const QStringList required{QStringLiteral("callback_steady_seconds"), QStringLiteral("sequence"),
                             QStringLiteral("width"), QStringLiteral("height"),
                             QStringLiteral("bytes")};
  quint64 offset = 0;
  double previousSteady = 0.0;
  bool hasPrevious = false;
  std::set<std::uint32_t> sequences;
  const bool parsed = streamCsvEntry(
      archive, entryName, required,
      [&](const QStringList &row, const QHash<QString, int> &columns, quint64 rowNumber,
          QString *rowError) {
        IndexedVideoFrame frame;
        quint64 sequence = 0;
        quint64 width = 0;
        quint64 height = 0;
        if (!parseFiniteDouble(fieldAt(row, columns, QStringLiteral("callback_steady_seconds")),
                               &frame.steadySeconds) ||
            !parseUnsigned(fieldAt(row, columns, QStringLiteral("sequence")),
                           std::numeric_limits<std::uint32_t>::max(), &sequence) ||
            !parseUnsigned(fieldAt(row, columns, QStringLiteral("width")),
                           std::numeric_limits<int>::max(), &width) || width == 0 ||
            !parseUnsigned(fieldAt(row, columns, QStringLiteral("height")),
                           std::numeric_limits<int>::max(), &height) || height == 0 ||
            !parseUnsigned(fieldAt(row, columns, QStringLiteral("bytes")),
                           std::numeric_limits<quint64>::max(), &frame.bytes) || frame.bytes == 0) {
          setError(rowError,
                   QStringLiteral("Timestamp CSV row %1 has invalid frame metadata").arg(rowNumber));
          return false;
        }
        if (frame.bytes > kMaxJpegBytes) {
          setError(rowError, QStringLiteral("Timestamp CSV row %1 JPEG exceeds the 64 MiB limit")
                                 .arg(rowNumber));
          return false;
        }
        if (hasPrevious && frame.steadySeconds <= previousSteady) {
          setError(rowError, QStringLiteral("Timestamp CSV steady times are not strictly increasing"));
          return false;
        }
        frame.sequence = static_cast<std::uint32_t>(sequence);
        if (!sequences.insert(frame.sequence).second) {
          setError(rowError, QStringLiteral("Timestamp CSV contains a duplicate sequence"));
          return false;
        }
        frame.width = static_cast<int>(width);
        frame.height = static_cast<int>(height);
        frame.offset = offset;
        if (offset > videoSize || frame.bytes > videoSize - offset) {
          setError(rowError, QStringLiteral("Timestamp CSV cumulative bytes exceed the MJPEG entry"));
          return false;
        }
        if (*totalIndexEntries >= kMaxIndexEntries) {
          setError(rowError, QStringLiteral("Playback index exceeds the 10,000,000 entry limit"));
          return false;
        }
        ++*totalIndexEntries;
        offset += frame.bytes;
        if (orderedFrames != nullptr) {
          orderedFrames->push_back(frame);
        }
        if (keyedFrames != nullptr) {
          keyedFrames->emplace(frame.sequence, frame);
        }
        previousSteady = frame.steadySeconds;
        hasPrevious = true;
        return true;
      },
      error);
  if (!parsed) {
    return false;
  }
  if (!hasPrevious) {
    setError(error, QStringLiteral("Timestamp CSV has no frame rows"));
    return false;
  }
  return true;
}

bool optionalFinite(const QStringList &row, const QHash<QString, int> &columns,
                    const QString &name, bool required, double *value) {
  const QString &text = fieldAt(row, columns, name);
  return required ? parseFiniteDouble(text, value) : text.isEmpty();
}

bool parseEllipse(const QStringList &row, const QHash<QString, int> &columns,
                  const QString &prefix, PlaybackEllipse *ellipse) {
  if (!parseBoolean(fieldAt(row, columns, prefix + QStringLiteral("_valid")), &ellipse->valid)) {
    return false;
  }
  if (!optionalFinite(row, columns, prefix + QStringLiteral("_cx_px"), ellipse->valid, &ellipse->cxPx) ||
      !optionalFinite(row, columns, prefix + QStringLiteral("_cy_px"), ellipse->valid, &ellipse->cyPx) ||
      !optionalFinite(row, columns, prefix + QStringLiteral("_major_radius_px"), ellipse->valid,
                      &ellipse->majorRadiusPx) ||
      !optionalFinite(row, columns, prefix + QStringLiteral("_minor_radius_px"), ellipse->valid,
                      &ellipse->minorRadiusPx) ||
      !optionalFinite(row, columns, prefix + QStringLiteral("_theta_radians"), ellipse->valid,
                      &ellipse->thetaRadians)) {
    return false;
  }
  return !ellipse->valid || (ellipse->majorRadiusPx > 0.0 && ellipse->minorRadiusPx > 0.0);
}

pye3d::Pye3dEllipse toPye3dEllipse(const PlaybackEllipse &ellipse) {
  return {ellipse.valid, ellipse.cxPx, ellipse.cyPx, ellipse.majorRadiusPx,
          ellipse.minorRadiusPx, ellipse.thetaRadians};
}

struct IndexedTrackingSample {
  PlaybackTrackingSample sample;
  std::size_t lastJoinableIndex = kNoIndex;
};

bool parseTrackingIndex(XdcArchive *archive, const QByteArray &entryName,
                        const std::map<std::uint32_t, IndexedVideoFrame> &eyeFrames,
                        bool rightEye,
                        std::vector<IndexedTrackingSample> *samples,
                        quint64 *totalIndexEntries, QString *error) {
  const QString persistedColumn = rightEye ? QStringLiteral("raw_right_eye_persisted")
                                           : QStringLiteral("raw_left_eye_persisted");
  const QString statusColumn = rightEye ? QStringLiteral("raw_right_eye_recording_status")
                                        : QStringLiteral("raw_left_eye_recording_status");
  const QStringList required{
      QStringLiteral("eye_sequence"), QStringLiteral("eye_steady_seconds"),
      QStringLiteral("eye_width_px"), QStringLiteral("eye_height_px"),
      QStringLiteral("near_eye_input_rotation_degrees"), persistedColumn, statusColumn,
      QStringLiteral("pupil_detected"), QStringLiteral("pupil_valid"),
      QStringLiteral("pupil_roi_x_px"), QStringLiteral("pupil_roi_y_px"),
      QStringLiteral("pupil_roi_width_px"), QStringLiteral("pupil_roi_height_px"),
      QStringLiteral("pupil_cx_px"), QStringLiteral("pupil_cy_px"),
      QStringLiteral("pupil_major_radius_px"), QStringLiteral("pupil_minor_radius_px"),
      QStringLiteral("pupil_theta_radians"), QStringLiteral("eye_model_valid"),
      QStringLiteral("eye_model_status"), QStringLiteral("eye_model_sequence"),
      QStringLiteral("eye_model_timestamp_seconds"), QStringLiteral("eye_confidence"),
      QStringLiteral("eye_model_confidence"), QStringLiteral("projected_sphere_valid"),
      QStringLiteral("projected_sphere_cx_px"), QStringLiteral("projected_sphere_cy_px"),
      QStringLiteral("projected_sphere_major_radius_px"), QStringLiteral("projected_sphere_minor_radius_px"),
      QStringLiteral("projected_sphere_theta_radians"), QStringLiteral("projected_ellipse_valid"),
      QStringLiteral("projected_ellipse_cx_px"), QStringLiteral("projected_ellipse_cy_px"),
      QStringLiteral("projected_ellipse_major_radius_px"), QStringLiteral("projected_ellipse_minor_radius_px"),
      QStringLiteral("projected_ellipse_theta_radians"), QStringLiteral("sphere_center_x_mm"),
      QStringLiteral("sphere_center_y_mm"), QStringLiteral("sphere_center_z_mm"),
      QStringLiteral("sphere_radius_mm"), QStringLiteral("circle_center_x_mm"),
      QStringLiteral("circle_center_y_mm"), QStringLiteral("circle_center_z_mm"),
      QStringLiteral("circle_normal_x"), QStringLiteral("circle_normal_y"),
      QStringLiteral("circle_normal_z"), QStringLiteral("circle_radius_mm"),
      QStringLiteral("pupil_diameter_3d_mm"), QStringLiteral("gaze_phi_radians"),
      QStringLiteral("gaze_theta_radians"), QStringLiteral("mapping_model"),
      QStringLiteral("mapped_gaze_valid"), QStringLiteral("mapped_gaze_u_px"),
      QStringLiteral("mapped_gaze_v_px")};
  samples->clear();
  double previousSteady = 0.0;
  bool hasPrevious = false;
  std::size_t lastJoinable = kNoIndex;
  return streamCsvEntry(
      archive, entryName, required,
      [&](const QStringList &row, const QHash<QString, int> &columns, quint64 rowNumber,
          QString *rowError) {
    QString *error = rowError;
    const std::size_t rowIndex = static_cast<std::size_t>(rowNumber - 2);
    PlaybackTrackingSample sample;
    quint64 sequence = 0;
    quint64 width = 0;
    quint64 height = 0;
    quint64 rotation = 0;
    if (!parseUnsigned(fieldAt(row, columns, QStringLiteral("eye_sequence")),
                       std::numeric_limits<std::uint32_t>::max(), &sequence) ||
        !parseFiniteDouble(fieldAt(row, columns, QStringLiteral("eye_steady_seconds")),
                           &sample.eyeSteadySeconds) ||
        !parseUnsigned(fieldAt(row, columns, QStringLiteral("eye_width_px")),
                       std::numeric_limits<int>::max(), &width) || width == 0 ||
        !parseUnsigned(fieldAt(row, columns, QStringLiteral("eye_height_px")),
                       std::numeric_limits<int>::max(), &height) || height == 0 ||
        !parseUnsigned(fieldAt(row, columns, QStringLiteral("near_eye_input_rotation_degrees")),
                       180, &rotation) || (rotation != 0 && rotation != 180) ||
        !parseBoolean(fieldAt(row, columns, persistedColumn), &sample.rawEyePersisted) ||
        !parseBoolean(fieldAt(row, columns, QStringLiteral("pupil_detected")), &sample.pupilDetected) ||
        !parseBoolean(fieldAt(row, columns, QStringLiteral("pupil_valid")), &sample.pupilValid)) {
      setError(error, QStringLiteral("Tracking CSV row %1 has invalid identity or flags").arg(rowIndex + 2));
      return false;
    }
    sample.eyeSequence = static_cast<std::uint32_t>(sequence);
    sample.nearEyeInputRotationDegrees = static_cast<int>(rotation);
    const QString &rawStatus = fieldAt(row, columns, statusColumn);
    const bool knownRawStatus = rawStatus == QStringLiteral("persisted") ||
                                rawStatus == QStringLiteral("dropped_by_writer_queue") ||
                                rawStatus == QStringLiteral("write_failed") ||
                                rawStatus == QStringLiteral("unavailable");
    if (!knownRawStatus || sample.rawEyePersisted != (rawStatus == QStringLiteral("persisted"))) {
      setError(error, QStringLiteral("Tracking CSV row %1 has inconsistent raw-eye persistence status")
                          .arg(rowIndex + 2));
      return false;
    }
    const auto rawEyeFrame = eyeFrames.find(sample.eyeSequence);
    if (sample.rawEyePersisted) {
      if (rawEyeFrame == eyeFrames.end() ||
          std::abs(rawEyeFrame->second.steadySeconds - sample.eyeSteadySeconds) > 1e-6 ||
          rawEyeFrame->second.width != static_cast<int>(width) ||
          rawEyeFrame->second.height != static_cast<int>(height)) {
        setError(error, QStringLiteral("Tracking CSV row %1 does not match its persisted raw-eye frame")
                            .arg(rowIndex + 2));
        return false;
      }
      sample.valid = true;
    }

    quint64 roiX = 0;
    quint64 roiY = 0;
    quint64 roiWidth = 0;
    quint64 roiHeight = 0;
    const QString &roiXText = fieldAt(row, columns, QStringLiteral("pupil_roi_x_px"));
    const bool hasRoi = !roiXText.isEmpty();
    if (hasRoi) {
      if (!parseUnsigned(roiXText, std::numeric_limits<int>::max(), &roiX) ||
          !parseUnsigned(fieldAt(row, columns, QStringLiteral("pupil_roi_y_px")),
                         std::numeric_limits<int>::max(), &roiY) ||
          !parseUnsigned(fieldAt(row, columns, QStringLiteral("pupil_roi_width_px")),
                         std::numeric_limits<int>::max(), &roiWidth) || roiWidth == 0 ||
          !parseUnsigned(fieldAt(row, columns, QStringLiteral("pupil_roi_height_px")),
                         std::numeric_limits<int>::max(), &roiHeight) || roiHeight == 0) {
        setError(error, QStringLiteral("Tracking CSV row %1 has an invalid pupil ROI").arg(rowIndex + 2));
        return false;
      }
      sample.pupilRoi = QRect(static_cast<int>(roiX), static_cast<int>(roiY),
                              static_cast<int>(roiWidth), static_cast<int>(roiHeight));
    } else if (!fieldAt(row, columns, QStringLiteral("pupil_roi_y_px")).isEmpty() ||
               !fieldAt(row, columns, QStringLiteral("pupil_roi_width_px")).isEmpty() ||
               !fieldAt(row, columns, QStringLiteral("pupil_roi_height_px")).isEmpty()) {
      setError(error, QStringLiteral("Tracking CSV row %1 has a partial pupil ROI").arg(rowIndex + 2));
      return false;
    }

    sample.pupilEllipse.valid = sample.pupilValid;
    if (!optionalFinite(row, columns, QStringLiteral("pupil_cx_px"), sample.pupilValid,
                        &sample.pupilEllipse.cxPx) ||
        !optionalFinite(row, columns, QStringLiteral("pupil_cy_px"), sample.pupilValid,
                        &sample.pupilEllipse.cyPx) ||
        !optionalFinite(row, columns, QStringLiteral("pupil_major_radius_px"), sample.pupilValid,
                        &sample.pupilEllipse.majorRadiusPx) ||
        !optionalFinite(row, columns, QStringLiteral("pupil_minor_radius_px"), sample.pupilValid,
                        &sample.pupilEllipse.minorRadiusPx) ||
        !optionalFinite(row, columns, QStringLiteral("pupil_theta_radians"), sample.pupilValid,
                        &sample.pupilEllipse.thetaRadians) ||
        (sample.pupilValid && (sample.pupilEllipse.majorRadiusPx <= 0.0 ||
                               sample.pupilEllipse.minorRadiusPx <= 0.0)) ||
        !parseEllipse(row, columns, QStringLiteral("projected_sphere"), &sample.projectedSphere) ||
        !parseEllipse(row, columns, QStringLiteral("projected_ellipse"), &sample.projectedEllipse) ||
        !parseBoolean(fieldAt(row, columns, QStringLiteral("eye_model_valid")), &sample.eyeModelValid)) {
      setError(error, QStringLiteral("Tracking CSV row %1 has invalid ellipse fields").arg(rowIndex + 2));
      return false;
    }

    pye3d::Pye3dResult &model = sample.eyeModel;
    model.valid = sample.eyeModelValid;
    model.status = fieldAt(row, columns, QStringLiteral("eye_model_status")).toStdString();
    model.projectedSphere = toPye3dEllipse(sample.projectedSphere);
    model.projectedEllipse = toPye3dEllipse(sample.projectedEllipse);
    quint64 modelSequence = 0;
    if (sample.eyeModelValid) {
      if (!parseUnsigned(fieldAt(row, columns, QStringLiteral("eye_model_sequence")),
                         std::numeric_limits<std::int64_t>::max(), &modelSequence) ||
          !parseFiniteDouble(fieldAt(row, columns, QStringLiteral("eye_model_timestamp_seconds")),
                             &model.timestampSeconds) ||
          !parseFiniteDouble(fieldAt(row, columns, QStringLiteral("eye_confidence")), &model.confidence) ||
          !parseFiniteDouble(fieldAt(row, columns, QStringLiteral("eye_model_confidence")),
                             &model.modelConfidence) ||
          !parseFiniteDouble(fieldAt(row, columns, QStringLiteral("sphere_center_x_mm")),
                             &model.sphereCenter[0]) ||
          !parseFiniteDouble(fieldAt(row, columns, QStringLiteral("sphere_center_y_mm")),
                             &model.sphereCenter[1]) ||
          !parseFiniteDouble(fieldAt(row, columns, QStringLiteral("sphere_center_z_mm")),
                             &model.sphereCenter[2]) ||
          !parseFiniteDouble(fieldAt(row, columns, QStringLiteral("sphere_radius_mm")),
                             &model.sphereRadius) || model.sphereRadius <= 0.0 ||
          !parseFiniteDouble(fieldAt(row, columns, QStringLiteral("circle_center_x_mm")),
                             &model.circleCenter[0]) ||
          !parseFiniteDouble(fieldAt(row, columns, QStringLiteral("circle_center_y_mm")),
                             &model.circleCenter[1]) ||
          !parseFiniteDouble(fieldAt(row, columns, QStringLiteral("circle_center_z_mm")),
                             &model.circleCenter[2]) ||
          !parseFiniteDouble(fieldAt(row, columns, QStringLiteral("circle_normal_x")),
                             &model.circleNormal[0]) ||
          !parseFiniteDouble(fieldAt(row, columns, QStringLiteral("circle_normal_y")),
                             &model.circleNormal[1]) ||
          !parseFiniteDouble(fieldAt(row, columns, QStringLiteral("circle_normal_z")),
                             &model.circleNormal[2]) ||
          !parseFiniteDouble(fieldAt(row, columns, QStringLiteral("circle_radius_mm")),
                             &model.circleRadius) || model.circleRadius <= 0.0 ||
          !parseFiniteDouble(fieldAt(row, columns, QStringLiteral("pupil_diameter_3d_mm")),
                             &model.diameter3d) || model.diameter3d <= 0.0 ||
          !parseFiniteDouble(fieldAt(row, columns, QStringLiteral("gaze_phi_radians")), &model.phi) ||
          !parseFiniteDouble(fieldAt(row, columns, QStringLiteral("gaze_theta_radians")), &model.theta)) {
        setError(error, QStringLiteral("Tracking CSV row %1 has invalid 3D model fields").arg(rowIndex + 2));
        return false;
      }
      model.sequence = static_cast<std::int64_t>(modelSequence);
      if (model.sequence != static_cast<std::int64_t>(sample.eyeSequence) ||
          std::abs(model.timestampSeconds - sample.eyeSteadySeconds) > 1e-6) {
        setError(error, QStringLiteral("Tracking CSV row %1 has 3D geometry from a different eye frame")
                            .arg(rowIndex + 2));
        return false;
      }
    }

    sample.mappingModel = fieldAt(row, columns, QStringLiteral("mapping_model"));
    if (!parseBoolean(fieldAt(row, columns, QStringLiteral("mapped_gaze_valid")),
                      &sample.mappedGazeValid)) {
      setError(error, QStringLiteral("Tracking CSV row %1 has an invalid mapped-gaze flag").arg(rowIndex + 2));
      return false;
    }
    double mappedX = 0.0;
    double mappedY = 0.0;
    if (!optionalFinite(row, columns, QStringLiteral("mapped_gaze_u_px"), sample.mappedGazeValid,
                        &mappedX) ||
        !optionalFinite(row, columns, QStringLiteral("mapped_gaze_v_px"), sample.mappedGazeValid,
                        &mappedY)) {
      setError(error, QStringLiteral("Tracking CSV row %1 has invalid mapped-gaze coordinates").arg(rowIndex + 2));
      return false;
    }
    sample.mappedGazePoint = QPointF(mappedX, mappedY);
    if (hasPrevious && sample.eyeSteadySeconds < previousSteady) {
      setError(error, QStringLiteral("Tracking CSV steady times are not ordered"));
      return false;
    }
    if (*totalIndexEntries >= kMaxIndexEntries) {
      setError(error, QStringLiteral("Playback index exceeds the 10,000,000 entry limit"));
      return false;
    }
    ++*totalIndexEntries;
    if (sample.valid) {
      lastJoinable = samples->size();
    }
    samples->push_back({std::move(sample), lastJoinable});
    previousSteady = samples->back().sample.eyeSteadySeconds;
    hasPrevious = true;
    return true;
  }, error);
}

void clearEyeGeometry(PlaybackTrackingSample *sample) {
  sample->valid = false;
  sample->pupilDetected = false;
  sample->pupilValid = false;
  sample->pupilRoi = QRect();
  sample->pupilEllipse = PlaybackEllipse{};
  sample->projectedSphere = PlaybackEllipse{};
  sample->projectedEllipse = PlaybackEllipse{};
  sample->eyeModelValid = false;
  sample->eyeModel = pye3d::Pye3dResult{};
}

template <typename T, typename Timestamp>
std::size_t latestNotAfter(const std::vector<T> &values, double time, Timestamp timestamp) {
  const auto iterator = std::upper_bound(values.begin(), values.end(), time,
                                         [&](double value, const T &item) {
                                           return value < timestamp(item);
                                         });
  if (iterator == values.begin()) {
    return kNoIndex;
  }
  return static_cast<std::size_t>(std::distance(values.begin(), iterator) - 1);
}

} // namespace

struct RecordingPlaybackData::Impl {
  XdcArchive archive;
  std::vector<IndexedVideoFrame> sceneFrames;
  std::map<std::uint32_t, IndexedVideoFrame> eyeFrames;
  std::vector<IndexedVideoFrame> rightEyeFrames;
  std::map<std::uint32_t, IndexedVideoFrame> rightEyeFramesBySequence;
  std::vector<IndexedTrackingSample> trackingSamples;
  std::vector<IndexedTrackingSample> rightTrackingSamples;
  double firstSceneSteadySeconds = 0.0;
  double duration = 0.0;
  std::uint32_t cachedSceneSequence = 0;
  QImage cachedSceneImage;
  bool hasCachedScene = false;
  std::uint32_t cachedEyeSequence = 0;
  QImage cachedEyeImage;
  bool hasCachedEye = false;
  std::uint32_t cachedRightEyeSequence = 0;
  QImage cachedRightEyeImage;
  bool hasCachedRightEye = false;
};

RecordingPlaybackData::RecordingPlaybackData() : impl_(std::make_unique<Impl>()) {}
RecordingPlaybackData::~RecordingPlaybackData() = default;
RecordingPlaybackData::RecordingPlaybackData(RecordingPlaybackData &&) noexcept = default;
RecordingPlaybackData &RecordingPlaybackData::operator=(RecordingPlaybackData &&) noexcept = default;

bool RecordingPlaybackData::open(const std::filesystem::path &path, QString *error) {
  auto candidate = std::make_unique<Impl>();
  if (!candidate->archive.open(path, error)) {
    return false;
  }

  quint64 totalIndexEntries = 0;
  if (!parseTimestampIndex(&candidate->archive, kSceneTimestampsName,
                           candidate->archive.entrySize(kSceneVideoName),
                           &candidate->sceneFrames, nullptr,
                           &totalIndexEntries, error) ||
      !parseTimestampIndex(&candidate->archive, kEyeTimestampsName,
                           candidate->archive.entrySize(kEyeVideoName),
                           nullptr, &candidate->eyeFrames,
                           &totalIndexEntries, error)) {
    return false;
  }
  if (candidate->archive.entrySize(kRightEyeVideoName) > 0 &&
      !parseTimestampIndex(&candidate->archive, kRightEyeTimestampsName,
                           candidate->archive.entrySize(kRightEyeVideoName),
                           &candidate->rightEyeFrames, &candidate->rightEyeFramesBySequence,
                           &totalIndexEntries, error)) {
    return false;
  }
  if (!parseTrackingIndex(&candidate->archive, kTrackingName, candidate->eyeFrames,
                           false,
                           &candidate->trackingSamples, &totalIndexEntries, error)) {
    return false;
  }
  if (candidate->archive.entrySize(kRightTrackingName) > 0 &&
      !parseTrackingIndex(&candidate->archive, kRightTrackingName,
                          candidate->rightEyeFramesBySequence, true,
                          &candidate->rightTrackingSamples, &totalIndexEntries, error)) {
    return false;
  }
  candidate->firstSceneSteadySeconds = candidate->sceneFrames.front().steadySeconds;
  candidate->duration = candidate->sceneFrames.back().steadySeconds - candidate->firstSceneSteadySeconds;
  if (!std::isfinite(candidate->duration) || candidate->duration < 0.0) {
    setError(error, QStringLiteral("Scene timestamp duration is outside the finite playback range"));
    return false;
  }
  impl_ = std::move(candidate);
  setError(error, QString());
  return true;
}

void RecordingPlaybackData::close() {
  impl_ = std::make_unique<Impl>();
}

bool RecordingPlaybackData::isOpen() const noexcept {
  return impl_ != nullptr && impl_->archive.isOpen();
}

QString RecordingPlaybackData::sessionName() const {
  if (!isOpen()) {
    return {};
  }
  return impl_->archive.manifest().value(QStringLiteral("session_name")).toString();
}

double RecordingPlaybackData::durationSeconds() const noexcept {
  return isOpen() ? impl_->duration : 0.0;
}

PlaybackFrame RecordingPlaybackData::frameAt(double seconds, QString *error) {
  PlaybackFrame result;
  if (!isOpen()) {
    setError(error, QStringLiteral("No XDC recording is open"));
    return result;
  }
  if (!std::isfinite(seconds)) {
    setError(error, QStringLiteral("Playback time must be finite"));
    return result;
  }

  const double clamped = std::clamp(seconds, 0.0, impl_->duration);
  const double absoluteSceneTime = impl_->firstSceneSteadySeconds + clamped;
  const std::size_t sceneIndex = latestNotAfter(
      impl_->sceneFrames, absoluteSceneTime,
      [](const IndexedVideoFrame &frame) { return frame.steadySeconds; });
  const IndexedVideoFrame &scene = impl_->sceneFrames.at(sceneIndex == kNoIndex ? 0 : sceneIndex);
  if (!impl_->hasCachedScene || impl_->cachedSceneSequence != scene.sequence) {
    const QByteArray jpeg = impl_->archive.readRange(kSceneVideoName, scene.offset, scene.bytes, error);
    const QImage decoded = QImage::fromData(jpeg, "JPG");
    if (decoded.isNull()) {
      setError(error, QStringLiteral("Selected scene JPEG could not be decoded"));
      return PlaybackFrame{};
    }
    impl_->cachedSceneImage = decoded;
    impl_->cachedSceneSequence = scene.sequence;
    impl_->hasCachedScene = true;
  }
  result.scene = {scene.sequence, scene.width, scene.height, impl_->cachedSceneImage, true};

  const auto selectRightEyeFrame = [&](const IndexedVideoFrame &rightEye) {
    if (!impl_->hasCachedRightEye || impl_->cachedRightEyeSequence != rightEye.sequence) {
      const QByteArray jpeg = impl_->archive.readRange(
          kRightEyeVideoName, rightEye.offset, rightEye.bytes, error);
      const QImage decoded = QImage::fromData(jpeg, "JPG");
      if (decoded.isNull()) {
        setError(error, QStringLiteral("Selected right near-eye JPEG could not be decoded"));
        return false;
      }
      impl_->cachedRightEyeImage = decoded;
      impl_->cachedRightEyeSequence = rightEye.sequence;
      impl_->hasCachedRightEye = true;
    }
    result.rightEye = {rightEye.sequence, rightEye.width, rightEye.height,
                       impl_->cachedRightEyeImage, true};
    return true;
  };

  if (!impl_->rightEyeFrames.empty()) {
    const std::size_t rightEyeIndex = latestNotAfter(
        impl_->rightEyeFrames, absoluteSceneTime,
        [](const IndexedVideoFrame &frame) { return frame.steadySeconds; });
    const IndexedVideoFrame &rightEye =
        impl_->rightEyeFrames.at(rightEyeIndex == kNoIndex ? 0 : rightEyeIndex);
    if (!selectRightEyeFrame(rightEye)) {
      return PlaybackFrame{};
    }
  }

  const std::size_t rightTrackingIndex = latestNotAfter(
      impl_->rightTrackingSamples, absoluteSceneTime,
      [](const IndexedTrackingSample &sample) { return sample.sample.eyeSteadySeconds; });
  if (rightTrackingIndex != kNoIndex) {
    const IndexedTrackingSample &active =
        impl_->rightTrackingSamples.at(rightTrackingIndex);
    result.rightTracking = active.sample;
    if (!active.sample.valid) {
      clearEyeGeometry(&result.rightTracking);
    }
    if (active.lastJoinableIndex != kNoIndex) {
      const std::uint32_t rightEyeSequence =
          impl_->rightTrackingSamples.at(active.lastJoinableIndex).sample.eyeSequence;
      const IndexedVideoFrame &rightEye =
          impl_->rightEyeFramesBySequence.at(rightEyeSequence);
      if (!selectRightEyeFrame(rightEye)) {
        return PlaybackFrame{};
      }
    }
  }

  const std::size_t trackingIndex = latestNotAfter(
      impl_->trackingSamples, absoluteSceneTime,
      [](const IndexedTrackingSample &sample) { return sample.sample.eyeSteadySeconds; });
  if (trackingIndex != kNoIndex) {
    const IndexedTrackingSample &active = impl_->trackingSamples.at(trackingIndex);
    result.tracking = active.sample;
    if (!active.sample.valid) {
      clearEyeGeometry(&result.tracking);
    }
    if (active.lastJoinableIndex != kNoIndex) {
      const std::uint32_t eyeSequence =
          impl_->trackingSamples.at(active.lastJoinableIndex).sample.eyeSequence;
      const IndexedVideoFrame &eye = impl_->eyeFrames.at(eyeSequence);
      if (!impl_->hasCachedEye || impl_->cachedEyeSequence != eye.sequence) {
        const QByteArray jpeg = impl_->archive.readRange(kEyeVideoName, eye.offset, eye.bytes, error);
        const QImage decoded = QImage::fromData(jpeg, "JPG");
        if (decoded.isNull()) {
          setError(error, QStringLiteral("Selected near-eye JPEG could not be decoded"));
          return PlaybackFrame{};
        }
        impl_->cachedEyeImage = decoded;
        impl_->cachedEyeSequence = eye.sequence;
        impl_->hasCachedEye = true;
      }
      result.eye = {eye.sequence, eye.width, eye.height, impl_->cachedEyeImage, true};
    }
  }
  setError(error, QString());
  return result;
}

PlaybackFrame RecordingPlaybackData::representativeFrame(bool requireRightEye,
                                                          QString *error) {
  if (!isOpen()) {
    setError(error, QStringLiteral("No XDC recording is open"));
    return {};
  }
  const std::array<double, 5> sampleFractions = {0.35, 0.10, 0.50, 0.75, 0.0};
  PlaybackFrame fallback;
  QString frameError;
  const double duration = durationSeconds();
  for (const double fraction : sampleFractions) {
    const double seconds =
        std::isfinite(duration) && duration > 0.0 ? duration * fraction : 0.0;
    frameError.clear();
    PlaybackFrame candidate = frameAt(seconds, &frameError);
    const bool hasSceneAndLeft =
        candidate.scene.valid && !candidate.scene.image.isNull() &&
        candidate.eye.valid && !candidate.eye.image.isNull();
    if (!hasSceneAndLeft) {
      continue;
    }
    if (!fallback.scene.valid) {
      fallback = candidate;
    }
    if (!requireRightEye ||
        (candidate.rightEye.valid && !candidate.rightEye.image.isNull())) {
      setError(error, QString());
      return candidate;
    }
  }
  if (!requireRightEye && fallback.scene.valid) {
    setError(error, QString());
    return fallback;
  }
  setError(error, requireRightEye
                      ? QStringLiteral("Recording has no representative frame with scene, left-eye, and right-eye video")
                      : frameError.isEmpty()
                            ? QStringLiteral("Recording has no representative scene and near-eye frame")
                            : frameError);
  return {};
}

} // namespace etcap
