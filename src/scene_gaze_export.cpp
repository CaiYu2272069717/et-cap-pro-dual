#include "scene_gaze_export.h"

#include "recording_artifacts.h"

#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <limits>
#include <optional>
#include <set>
#include <system_error>

#include <QtCore/QByteArray>
#include <QtCore/QFile>
#include <QtCore/QHash>
#include <QtCore/QStringDecoder>
#include <QtCore/QStringList>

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

constexpr double kMaximumGazeAgeSeconds = 0.100;
constexpr auto kSceneTimestampsName = L"Scene_timestamps.csv";
constexpr auto kTrackingName = L"eye_tracking.csv";
constexpr auto kOutputName = L"data.csv";
constexpr auto kPartialName = L"data.csv.partial";
constexpr const char kGazeHeaderPrefix[] =
    "scene_frame_index,scene_sequence,scene_steady_seconds,scene_capture_time_seconds,"
    "scene_width_px,scene_height_px,"
    "gaze_sample_eye_sequence,gaze_sample_steady_seconds,gaze_sample_eye_capture_time_seconds,"
    "gaze_age_ms,mapping_source,"
    "mapped_gaze_valid,mapped_gaze_u_px,mapped_gaze_v_px";

const std::set<QString> &excludedTrackingColumns() {
  static const std::set<QString> columns = {
      QStringLiteral("eye_sequence"),
      QStringLiteral("eye_steady_seconds"),
      QStringLiteral("eye_capture_time_seconds"),
      QStringLiteral("mapping_active"),
      QStringLiteral("mapping_model"),
      QStringLiteral("mapped_gaze_valid"),
      QStringLiteral("mapped_gaze_u_px"),
      QStringLiteral("mapped_gaze_v_px"),
      QStringLiteral("mapping_source"),
      QStringLiteral("error"),
  };
  return columns;
}

void setError(SceneGazeExportResult *result, const QString &message) {
  result->error = message;
}

bool decodeUtf8(const QByteArray &bytes, QString *value) {
  QStringDecoder decoder(QStringDecoder::Utf8);
  *value = decoder.decode(bytes);
  return !decoder.hasError();
}

enum class ParseState {
  Complete,
  Incomplete,
  Invalid,
};

ParseState parseCsvRecord(const QByteArray &record, bool endOfFile, QStringList *fields,
                          QString *error) {
  fields->clear();
  QByteArray field;
  bool inQuotes = false;
  bool quoteClosed = false;
  bool fieldStarted = false;

  const auto finishField = [&] {
    QString decoded;
    if (!decodeUtf8(field, &decoded)) {
      *error = QStringLiteral("CSV contains invalid UTF-8");
      return false;
    }
    fields->push_back(std::move(decoded));
    field.clear();
    quoteClosed = false;
    fieldStarted = false;
    return true;
  };

  for (qsizetype index = 0; index < record.size(); ++index) {
    const char character = record.at(index);
    if (character == '\0') {
      *error = QStringLiteral("CSV contains NUL bytes");
      return ParseState::Invalid;
    }
    if (inQuotes) {
      if (character == '"') {
        if (index + 1 < record.size() && record.at(index + 1) == '"') {
          field.push_back('"');
          ++index;
        } else {
          inQuotes = false;
          quoteClosed = true;
        }
      } else {
        field.push_back(character);
      }
      continue;
    }
    if (quoteClosed && character != ',' && character != '\r' && character != '\n') {
      *error = QStringLiteral("CSV contains characters after a closing quote");
      return ParseState::Invalid;
    }
    if (character == '"') {
      if (fieldStarted || !field.isEmpty()) {
        *error = QStringLiteral("CSV contains a quote inside an unquoted field");
        return ParseState::Invalid;
      }
      inQuotes = true;
      fieldStarted = true;
    } else if (character == ',') {
      if (!finishField()) {
        return ParseState::Invalid;
      }
    } else if (character == '\r' || character == '\n') {
      if (!finishField()) {
        return ParseState::Invalid;
      }
      if (character == '\r' && index + 1 < record.size() && record.at(index + 1) == '\n') {
        ++index;
      }
      if (index + 1 != record.size()) {
        *error = QStringLiteral("CSV record contains bytes after its line ending");
        return ParseState::Invalid;
      }
      return ParseState::Complete;
    } else {
      fieldStarted = true;
      field.push_back(character);
    }
  }

  if (inQuotes) {
    if (!endOfFile) {
      return ParseState::Incomplete;
    }
    *error = QStringLiteral("CSV contains an unterminated quoted field");
    return ParseState::Invalid;
  }
  if (!endOfFile) {
    return ParseState::Incomplete;
  }
  if (!finishField()) {
    return ParseState::Invalid;
  }
  return ParseState::Complete;
}

class CsvReader final {
public:
  explicit CsvReader(const std::filesystem::path &path)
      : file_(QString::fromStdWString(path.wstring())), displayPath_(path) {}

  bool open(QString *error) {
    if (!file_.open(QIODevice::ReadOnly)) {
      *error = QStringLiteral("Unable to open CSV: %1")
                   .arg(QString::fromStdWString(displayPath_.wstring()));
      return false;
    }
    return true;
  }

  bool next(QStringList *row, bool *hasRow, QString *error) {
    *hasRow = false;
    QByteArray record;
    while (!file_.atEnd()) {
      const QByteArray line = file_.readLine();
      if (line.isEmpty() && file_.error() != QFileDevice::NoError) {
        *error = QStringLiteral("Unable to read CSV: %1")
                     .arg(QString::fromStdWString(displayPath_.wstring()));
        return false;
      }
      record.append(line);
      const ParseState state = parseCsvRecord(record, file_.atEnd(), row, error);
      if (state == ParseState::Invalid) {
        return false;
      }
      if (state == ParseState::Complete) {
        ++rowNumber_;
        *hasRow = true;
        return true;
      }
    }
    if (record.isEmpty()) {
      return true;
    }
    const ParseState state = parseCsvRecord(record, true, row, error);
    if (state != ParseState::Complete) {
      return false;
    }
    ++rowNumber_;
    *hasRow = true;
    return true;
  }

  [[nodiscard]] std::uint64_t rowNumber() const noexcept { return rowNumber_; }

private:
  QFile file_;
  std::filesystem::path displayPath_;
  std::uint64_t rowNumber_ = 0;
};

bool buildHeaderMap(const QStringList &header, const QStringList &required,
                    QHash<QString, int> *columns, QString *error) {
  columns->clear();
  for (int index = 0; index < header.size(); ++index) {
    const QString &name = header.at(index);
    if (name.isEmpty() || columns->contains(name)) {
      *error = QStringLiteral("CSV has an empty or duplicate header: %1").arg(name);
      return false;
    }
    columns->insert(name, index);
  }
  for (const QString &name : required) {
    if (!columns->contains(name)) {
      *error = QStringLiteral("CSV is missing required header: %1").arg(name);
      return false;
    }
  }
  return true;
}

bool parseUnsigned(const QString &text, std::uint64_t maximum, std::uint64_t *value) {
  if (text.isEmpty()) {
    return false;
  }
  for (const QChar character : text) {
    if (!character.isDigit()) {
      return false;
    }
  }
  bool ok = false;
  const qulonglong parsed = text.toULongLong(&ok, 10);
  if (!ok || parsed > maximum) {
    return false;
  }
  *value = parsed;
  return true;
}

bool parseFinite(const QString &text, double *value) {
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

const QString &fieldAt(const QStringList &row, const QHash<QString, int> &columns,
                       const QString &name) {
  return row.at(columns.value(name));
}

struct SceneFrame {
  std::uint64_t frameIndex = 0;
  std::uint64_t sequence = 0;
  double steadySeconds = 0.0;
  double captureSeconds = 0.0;
  bool hasCaptureTime = false;
  std::uint64_t width = 0;
  std::uint64_t height = 0;
};

struct GazeSample {
  std::uint64_t eyeSequence = 0;
  double steadySeconds = 0.0;
  double captureSeconds = 0.0;
  bool hasCaptureTime = false;
  bool valid = false;
  double u = 0.0;
  double v = 0.0;
  QString source;
  QStringList allFields;
};

bool parseSceneFrame(const QStringList &row, const QHash<QString, int> &columns,
                     std::uint64_t rowNumber, SceneFrame *frame, QString *error) {
  if (row.size() != columns.size() ||
      !parseUnsigned(fieldAt(row, columns, QStringLiteral("frame_index")),
                     std::numeric_limits<std::uint64_t>::max(), &frame->frameIndex) ||
      !parseFinite(fieldAt(row, columns, QStringLiteral("callback_steady_seconds")),
                   &frame->steadySeconds) ||
      !parseUnsigned(fieldAt(row, columns, QStringLiteral("sequence")),
                     std::numeric_limits<std::uint32_t>::max(), &frame->sequence) ||
      !parseUnsigned(fieldAt(row, columns, QStringLiteral("width")),
                     std::numeric_limits<std::uint32_t>::max(), &frame->width) ||
      !parseUnsigned(fieldAt(row, columns, QStringLiteral("height")),
                     std::numeric_limits<std::uint32_t>::max(), &frame->height) ||
      frame->width == 0 || frame->height == 0) {
    *error = QStringLiteral("Scene timestamp CSV row %1 has invalid frame metadata")
                 .arg(rowNumber);
    return false;
  }
  if (columns.contains(QStringLiteral("uvc_capture_time_seconds"))) {
    const QString &captureText = fieldAt(row, columns, QStringLiteral("uvc_capture_time_seconds"));
    double captureSeconds = 0.0;
    if (parseFinite(captureText, &captureSeconds) && captureSeconds > 0.0) {
      frame->captureSeconds = captureSeconds;
      frame->hasCaptureTime = true;
    }
  }
  return true;
}

bool parseGazeSample(const QStringList &row, const QHash<QString, int> &columns,
                     std::uint64_t rowNumber, GazeSample *sample, QString *error) {
  if (row.size() != columns.size() ||
      !parseUnsigned(fieldAt(row, columns, QStringLiteral("eye_sequence")),
                     std::numeric_limits<std::uint32_t>::max(), &sample->eyeSequence) ||
      !parseFinite(fieldAt(row, columns, QStringLiteral("eye_steady_seconds")),
                   &sample->steadySeconds) ||
      !parseBoolean(fieldAt(row, columns, QStringLiteral("mapped_gaze_valid")),
                    &sample->valid)) {
    *error = QStringLiteral("Eye tracking CSV row %1 has invalid gaze identity or flags")
                 .arg(rowNumber);
    return false;
  }
  if (columns.contains(QStringLiteral("eye_capture_time_seconds"))) {
    const QString &captureText = fieldAt(row, columns, QStringLiteral("eye_capture_time_seconds"));
    double captureSeconds = 0.0;
    if (parseFinite(captureText, &captureSeconds) && captureSeconds > 0.0) {
      sample->captureSeconds = captureSeconds;
      sample->hasCaptureTime = true;
    }
  }
  sample->source = fieldAt(row, columns, QStringLiteral("mapping_source"));
  const QString &uText = fieldAt(row, columns, QStringLiteral("mapped_gaze_u_px"));
  const QString &vText = fieldAt(row, columns, QStringLiteral("mapped_gaze_v_px"));
  if (sample->valid) {
    if (!parseFinite(uText, &sample->u) || !parseFinite(vText, &sample->v)) {
      *error = QStringLiteral("Eye tracking CSV row %1 has invalid gaze coordinates")
                   .arg(rowNumber);
      return false;
    }
  } else if (!uText.isEmpty() || !vText.isEmpty()) {
    *error = QStringLiteral("Eye tracking CSV row %1 has coordinates for an invalid gaze")
                 .arg(rowNumber);
    return false;
  }
  sample->allFields = row;
  return true;
}

class ParsedGazeReader final {
public:
  explicit ParsedGazeReader(const std::filesystem::path &path) : reader_(path) {}

  bool open(QString *error) {
    if (!reader_.open(error)) {
      return false;
    }
    QStringList header;
    bool hasHeader = false;
    if (!reader_.next(&header, &hasHeader, error) || !hasHeader) {
      if (error->isEmpty()) {
        *error = QStringLiteral("Eye tracking CSV has no header");
      }
      return false;
    }
    trackingHeader_ = header;
    if (!buildHeaderMap(
            header,
            {QStringLiteral("eye_sequence"), QStringLiteral("eye_steady_seconds"),
             QStringLiteral("mapped_gaze_valid"), QStringLiteral("mapped_gaze_u_px"),
             QStringLiteral("mapped_gaze_v_px"), QStringLiteral("mapping_source")},
            &columns_, error)) {
      return false;
    }
    const auto &excluded = excludedTrackingColumns();
    for (int i = 0; i < header.size(); ++i) {
      if (excluded.find(header.at(i)) == excluded.end()) {
        nearEyeColumnIndices_.push_back(i);
      }
    }
    return true;
  }

  bool next(GazeSample *sample, bool *hasSample, QString *error) {
    QStringList row;
    if (!reader_.next(&row, hasSample, error) || !*hasSample) {
      return error->isEmpty();
    }
    if (!parseGazeSample(row, columns_, reader_.rowNumber(), sample, error)) {
      return false;
    }
    if (hasPrevious_ && sample->steadySeconds < previousSteadySeconds_) {
      *error = QStringLiteral("Eye tracking CSV timestamps are not ordered at row %1")
                   .arg(reader_.rowNumber());
      return false;
    }
    previousSteadySeconds_ = sample->steadySeconds;
    hasPrevious_ = true;
    return true;
  }

  const QStringList &trackingHeader() const { return trackingHeader_; }
  const std::vector<int> &nearEyeColumnIndices() const { return nearEyeColumnIndices_; }

private:
  CsvReader reader_;
  QHash<QString, int> columns_;
  QStringList trackingHeader_;
  std::vector<int> nearEyeColumnIndices_;
  double previousSteadySeconds_ = 0.0;
  bool hasPrevious_ = false;
};

void writeQuoted(std::ostream &stream, const QString &value) {
  stream.put('"');
  const QByteArray utf8 = value.toUtf8();
  for (const char character : utf8) {
    if (character == '"') {
      stream << "\"\"";
    } else {
      stream.put(character);
    }
  }
  stream.put('"');
}

void removePartial(const std::filesystem::path &path) {
  std::error_code ignored;
  std::filesystem::remove(path, ignored);
}

class PartialGuard final {
public:
  explicit PartialGuard(std::filesystem::path path) : path_(std::move(path)) {}
  ~PartialGuard() { removePartial(path_); }
  void release() noexcept { path_.clear(); }

private:
  std::filesystem::path path_;
};

bool replaceFile(const std::filesystem::path &from, const std::filesystem::path &to,
                 std::error_code *error) {
#ifdef Q_OS_WIN
  if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ==
      FALSE) {
    *error = std::error_code(static_cast<int>(GetLastError()), std::system_category());
    return false;
  }
  error->clear();
#else
  std::filesystem::rename(from, to, *error);
#endif
  return !*error;
}

} // namespace

SceneGazeExportResult writeSceneGazeCsv(const std::filesystem::path &sessionDirectory) {
  SceneGazeExportResult result;
  const std::filesystem::path outputPath = sessionDirectory / kOutputName;
  const std::filesystem::path partialPath = sessionDirectory / kPartialName;
  PartialGuard partialGuard(partialPath);

  const std::filesystem::path rawSceneTimestampsPath =
      sessionDirectory / kRawStreamsDirectoryName / kSceneTimestampsName;
  std::error_code rawTimestampsError;
  const std::filesystem::path sceneTimestampsPath =
      (std::filesystem::is_regular_file(rawSceneTimestampsPath, rawTimestampsError) &&
       !rawTimestampsError)
          ? rawSceneTimestampsPath
          : (sessionDirectory / kSceneTimestampsName);
  CsvReader sceneReader(sceneTimestampsPath);
  QString error;
  if (!sceneReader.open(&error)) {
    setError(&result, error);
    return result;
  }
  QStringList sceneHeader;
  bool hasSceneHeader = false;
  if (!sceneReader.next(&sceneHeader, &hasSceneHeader, &error) || !hasSceneHeader) {
    setError(&result, error.isEmpty() ? QStringLiteral("Scene timestamp CSV has no header") : error);
    return result;
  }
  QHash<QString, int> sceneColumns;
  if (!buildHeaderMap(sceneHeader,
                      {QStringLiteral("frame_index"),
                       QStringLiteral("callback_steady_seconds"), QStringLiteral("sequence"),
                       QStringLiteral("width"), QStringLiteral("height")},
                      &sceneColumns, &error)) {
    setError(&result, error);
    return result;
  }

  ParsedGazeReader gazeReader(sessionDirectory / kTrackingName);
  if (!gazeReader.open(&error)) {
    setError(&result, error);
    return result;
  }

  // Buffer the first few frames from each stream to calibrate the camera clock offset.
  constexpr int kMaxCalibrationFrames = 10;
  std::vector<SceneFrame> bufferedScenes;
  std::vector<GazeSample> bufferedGazes;
  {
    QStringList row;
    bool hasRow = false;
    for (int i = 0; i < kMaxCalibrationFrames; ++i) {
      if (!sceneReader.next(&row, &hasRow, &error)) {
        setError(&result, error);
        return result;
      }
      if (!hasRow) break;
      SceneFrame scene;
      if (!parseSceneFrame(row, sceneColumns, sceneReader.rowNumber(), &scene, &error)) {
        setError(&result, error);
        return result;
      }
      bufferedScenes.push_back(scene);
    }
  }
  {
    GazeSample sample;
    bool hasSample = false;
    for (int i = 0; i < kMaxCalibrationFrames; ++i) {
      if (!gazeReader.next(&sample, &hasSample, &error)) {
        setError(&result, error);
        return result;
      }
      if (!hasSample) break;
      bufferedGazes.push_back(sample);
    }
  }

  // Calibrate the offset between the two camera clocks using the buffered frames.
  // Find the pair with closest steady_seconds where both have valid capture times,
  // then compute: offset = scene.captureSeconds - eye.captureSeconds.
  // This puts eye timestamps into the scene camera's clock domain.
  double eyeToSceneOffset = 0.0;
  bool useCameraTime = false;
  {
    double bestDiff = std::numeric_limits<double>::max();
    for (const SceneFrame &scene : bufferedScenes) {
      if (!scene.hasCaptureTime) continue;
      for (const GazeSample &gaze : bufferedGazes) {
        if (!gaze.hasCaptureTime) continue;
        const double diff = std::abs(scene.steadySeconds - gaze.steadySeconds);
        if (diff < bestDiff && diff < 0.100) {
          bestDiff = diff;
          eyeToSceneOffset = scene.captureSeconds - gaze.captureSeconds;
          useCameraTime = true;
        }
      }
    }
  }

  auto sceneMatchingTime = [useCameraTime](const SceneFrame &s) {
    return useCameraTime && s.hasCaptureTime ? s.captureSeconds : s.steadySeconds;
  };
  auto eyeMatchingTime = [useCameraTime, eyeToSceneOffset](const GazeSample &g) {
    return useCameraTime && g.hasCaptureTime ? g.captureSeconds + eyeToSceneOffset
                                             : g.steadySeconds;
  };

  std::ofstream output(partialPath, std::ios::out | std::ios::trunc | std::ios::binary);
  if (!output.is_open()) {
    setError(&result, QStringLiteral("Unable to create data CSV: %1")
                          .arg(QString::fromStdWString(partialPath.wstring())));
    return result;
  }
  output << kGazeHeaderPrefix;
  for (int index : gazeReader.nearEyeColumnIndices()) {
    output << ',';
    writeQuoted(output, gazeReader.trackingHeader().at(index));
  }
  output << '\n';

  // Process buffered scene frames first, then stream the rest.
  std::size_t bufferedSceneIndex = 0;
  std::size_t bufferedGazeIndex = 0;
  std::optional<GazeSample> latestGaze;
  bool hasPreviousScene = false;
  double previousSceneSteadySeconds = 0.0;
  std::uint64_t expectedFrameIndex = 0;

  // Helper to consume buffered gaze samples up to the given scene matching time.
  auto consumeBufferedGazes = [&](double sceneTime) {
    while (bufferedGazeIndex < bufferedGazes.size()) {
      GazeSample &gaze = bufferedGazes[bufferedGazeIndex];
      if (eyeMatchingTime(gaze) > sceneTime) break;
      latestGaze = gaze;
      ++bufferedGazeIndex;
    }
  };

  // Helper to consume streamed gaze samples (after buffer is exhausted).
  GazeSample nextGaze;
  bool hasNextGaze = false;
  bool gazeStreamStarted = false;
  auto ensureGazeStream = [&]() {
    if (gazeStreamStarted) return;
    gazeStreamStarted = true;
    // Read remaining gaze samples that were not buffered.
    if (bufferedGazeIndex < bufferedGazes.size()) {
      // There are still buffered gazes; the stream hasn't been touched yet.
      // Read the first post-buffer gaze sample.
      GazeSample sample;
      bool hasSample = false;
      if (!gazeReader.next(&sample, &hasSample, &error)) {
        return;
      }
      if (hasSample) {
        nextGaze = sample;
        hasNextGaze = true;
      }
    }
  };
  auto consumeStreamedGazes = [&](double sceneTime) {
    ensureGazeStream();
    while (hasNextGaze && eyeMatchingTime(nextGaze) <= sceneTime) {
      latestGaze = nextGaze;
      if (!gazeReader.next(&nextGaze, &hasNextGaze, &error)) {
        return;
      }
    }
  };

  auto processSceneFrame = [&](const SceneFrame &scene) {
    if (scene.frameIndex != expectedFrameIndex) {
      setError(&result, QStringLiteral("Scene frame_index is not contiguous at CSV row %1")
                            .arg(sceneReader.rowNumber()));
      return false;
    }
    if (hasPreviousScene && scene.steadySeconds <= previousSceneSteadySeconds) {
      setError(&result,
               QStringLiteral("Scene timestamp CSV times are not strictly increasing at row %1")
                   .arg(sceneReader.rowNumber()));
      return false;
    }

    const double sceneTime = sceneMatchingTime(scene);
    consumeBufferedGazes(sceneTime);
    consumeStreamedGazes(sceneTime);

    output << scene.frameIndex << ',' << scene.sequence << ',' << std::setprecision(17)
           << scene.steadySeconds << ',';
    if (scene.hasCaptureTime) {
      output << std::setprecision(17) << scene.captureSeconds;
    }
    output << ',' << scene.width << ',' << scene.height << ',';

    bool outputGazeValid = false;
    if (latestGaze.has_value()) {
      const double sceneRefSeconds = useCameraTime && scene.hasCaptureTime
                                         ? scene.captureSeconds
                                         : scene.steadySeconds;
      const double gazeRefSeconds = useCameraTime && latestGaze->hasCaptureTime
                                        ? latestGaze->captureSeconds + eyeToSceneOffset
                                        : latestGaze->steadySeconds;
      const double ageSeconds = sceneRefSeconds - gazeRefSeconds;
      output << latestGaze->eyeSequence << ',' << std::setprecision(17)
             << latestGaze->steadySeconds << ',';
      if (latestGaze->hasCaptureTime) {
        output << std::setprecision(17) << latestGaze->captureSeconds;
      }
      output << ',' << ageSeconds * 1000.0 << ',';
      writeQuoted(output, latestGaze->source.isEmpty() ? QStringLiteral("none")
                                                       : latestGaze->source);
      outputGazeValid = latestGaze->valid && ageSeconds >= 0.0 &&
                        ageSeconds <= kMaximumGazeAgeSeconds + 1e-12;
      output << ',' << (outputGazeValid ? '1' : '0') << ',';
      if (outputGazeValid) {
        output << std::setprecision(17) << latestGaze->u << ',' << latestGaze->v;
        ++result.validGazeCount;
      } else {
        output << ',';
      }
      for (int index : gazeReader.nearEyeColumnIndices()) {
        output << ',';
        if (index < latestGaze->allFields.size()) {
          writeQuoted(output, latestGaze->allFields.at(index));
        }
      }
    } else {
      output << ",,,,\"none\",0,,";
      for (std::size_t i = 0; i < gazeReader.nearEyeColumnIndices().size(); ++i) {
        output << ',';
      }
    }
    output << '\n';
    if (!output) {
      setError(&result, QStringLiteral("Unable to write data CSV"));
      return false;
    }

    ++result.sceneFrameCount;
    ++expectedFrameIndex;
    previousSceneSteadySeconds = scene.steadySeconds;
    hasPreviousScene = true;
    return true;
  };

  // Process buffered scene frames.
  for (; bufferedSceneIndex < bufferedScenes.size(); ++bufferedSceneIndex) {
    if (!processSceneFrame(bufferedScenes[bufferedSceneIndex])) {
      return result;
    }
  }

  // Stream remaining scene frames.
  while (true) {
    QStringList row;
    bool hasRow = false;
    if (!sceneReader.next(&row, &hasRow, &error)) {
      setError(&result, error);
      return result;
    }
    if (!hasRow) {
      break;
    }
    SceneFrame scene;
    if (!parseSceneFrame(row, sceneColumns, sceneReader.rowNumber(), &scene, &error)) {
      setError(&result, error);
      return result;
    }
    if (!processSceneFrame(scene)) {
      return result;
    }
  }

  if (!hasPreviousScene) {
    setError(&result, QStringLiteral("Scene timestamp CSV has no frame rows"));
    return result;
  }
  // Drain any remaining gaze samples to keep the reader happy.
  ensureGazeStream();
  while (hasNextGaze) {
    if (!gazeReader.next(&nextGaze, &hasNextGaze, &error)) {
      setError(&result, error);
      return result;
    }
  }

  output.flush();
  if (!output) {
    setError(&result, QStringLiteral("Unable to flush data CSV"));
    return result;
  }
  output.close();
  if (!output) {
    setError(&result, QStringLiteral("Unable to close data CSV"));
    return result;
  }

  std::error_code renameError;
  if (!replaceFile(partialPath, outputPath, &renameError)) {
    setError(&result, QStringLiteral("Unable to finalize data CSV: %1")
                          .arg(QString::fromStdString(renameError.message())));
    return result;
  }
  partialGuard.release();
  result.ok = true;
  result.dataCsvPath = outputPath;
  return result;
}

} // namespace etcap
