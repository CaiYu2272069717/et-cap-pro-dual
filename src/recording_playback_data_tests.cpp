#include "recording_playback_data.h"
#include "xdc_container.h"

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <utility>

#include <QtCore/QBuffer>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QTemporaryDir>
#include <QtGui/QColor>
#include <QtGui/QImage>

namespace {

void require(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    std::exit(1);
  }
}

void writeFile(const QString &path, const QByteArray &bytes) {
  QFile file(path);
  require(file.open(QIODevice::WriteOnly | QIODevice::Truncate), "fixture file must open");
  require(file.write(bytes) == bytes.size(), "fixture file must be written completely");
  file.close();
}

QByteArray jpeg(int width, int height, const QColor &color) {
  QImage image(width, height, QImage::Format_RGB32);
  image.fill(color);
  QByteArray bytes;
  QBuffer buffer(&bytes);
  require(buffer.open(QIODevice::WriteOnly), "JPEG buffer must open");
  require(image.save(&buffer, "JPG", 91), "JPEG fixture must encode");
  return bytes;
}

QStringList trackingHeader(bool rightEye = false) {
  const QString persistedColumn = rightEye ? QStringLiteral("raw_right_eye_persisted")
                                           : QStringLiteral("raw_left_eye_persisted");
  const QString statusColumn = rightEye ? QStringLiteral("raw_right_eye_recording_status")
                                        : QStringLiteral("raw_left_eye_recording_status");
  return {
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
      QStringLiteral("mapped_gaze_v_px"), QStringLiteral("error")};
}

QByteArray csvRow(const QStringList &fields) {
  QByteArray result;
  for (int index = 0; index < fields.size(); ++index) {
    if (index > 0) {
      result.push_back(',');
    }
    QByteArray field = fields.at(index).toUtf8();
    if (field.contains(',') || field.contains('"') || field.contains('\r') || field.contains('\n')) {
      field.replace("\"", "\"\"");
      result.push_back('"');
      result.append(field);
      result.push_back('"');
    } else {
      result.append(field);
    }
  }
  result.push_back('\n');
  return result;
}

QStringList trackingRow(std::uint32_t sequence, double steadySeconds, bool persisted,
                         bool detectionValid, int rotation, bool mappedValid,
                         int width = 6, int height = 4, bool rightEye = false) {
  const QStringList header = trackingHeader(rightEye);
  QStringList row(header.size(), QString());
  const auto set = [&](const char *name, const QString &value) {
    const int index = header.indexOf(QString::fromLatin1(name));
    require(index >= 0, "tracking fixture field must exist");
    row[index] = value;
  };
  set("eye_sequence", QString::number(sequence));
  set("eye_steady_seconds", QString::number(steadySeconds, 'f', 6));
  set("eye_width_px", QString::number(width));
  set("eye_height_px", QString::number(height));
  set("near_eye_input_rotation_degrees", QString::number(rotation));
  set(rightEye ? "raw_right_eye_persisted" : "raw_left_eye_persisted",
      persisted ? QStringLiteral("1") : QStringLiteral("0"));
  set(rightEye ? "raw_right_eye_recording_status" : "raw_left_eye_recording_status",
      persisted ? QStringLiteral("persisted") : QStringLiteral("unavailable"));
  set("pupil_detected", detectionValid ? QStringLiteral("1") : QStringLiteral("0"));
  set("pupil_valid", detectionValid ? QStringLiteral("1") : QStringLiteral("0"));
  set("eye_model_valid", detectionValid ? QStringLiteral("1") : QStringLiteral("0"));
  set("eye_model_status", detectionValid ? QStringLiteral("ok")
                                          : QStringLiteral("not_run, no pupil"));
  set("projected_sphere_valid", detectionValid ? QStringLiteral("1") : QStringLiteral("0"));
  set("projected_ellipse_valid", detectionValid ? QStringLiteral("1") : QStringLiteral("0"));
  set("mapping_model", QStringLiteral("map_t6"));
  set("mapped_gaze_valid", mappedValid ? QStringLiteral("1") : QStringLiteral("0"));
  if (detectionValid) {
    set("pupil_roi_x_px", QStringLiteral("0"));
    set("pupil_roi_y_px", QStringLiteral("0"));
    set("pupil_roi_width_px", QStringLiteral("6"));
    set("pupil_roi_height_px", QStringLiteral("4"));
    set("pupil_cx_px", QStringLiteral("3"));
    set("pupil_cy_px", QStringLiteral("2"));
    set("pupil_major_radius_px", QStringLiteral("1.5"));
    set("pupil_minor_radius_px", QStringLiteral("1"));
    set("pupil_theta_radians", QStringLiteral("0.25"));
    set("eye_model_sequence", QString::number(sequence));
    set("eye_model_timestamp_seconds", QString::number(steadySeconds, 'f', 6));
    set("eye_confidence", QStringLiteral("0.8"));
    set("eye_model_confidence", QStringLiteral("0.9"));
    set("projected_sphere_cx_px", QStringLiteral("3.1"));
    set("projected_sphere_cy_px", QStringLiteral("2.1"));
    set("projected_sphere_major_radius_px", QStringLiteral("2.5"));
    set("projected_sphere_minor_radius_px", QStringLiteral("2.0"));
    set("projected_sphere_theta_radians", QStringLiteral("0.1"));
    set("projected_ellipse_cx_px", QStringLiteral("3.2"));
    set("projected_ellipse_cy_px", QStringLiteral("1.9"));
    set("projected_ellipse_major_radius_px", QStringLiteral("1.4"));
    set("projected_ellipse_minor_radius_px", QStringLiteral("0.9"));
    set("projected_ellipse_theta_radians", QStringLiteral("-0.2"));
    set("sphere_center_x_mm", QStringLiteral("1"));
    set("sphere_center_y_mm", QStringLiteral("2"));
    set("sphere_center_z_mm", QStringLiteral("35"));
    set("sphere_radius_mm", QStringLiteral("10.4"));
    set("circle_center_x_mm", QStringLiteral("1.5"));
    set("circle_center_y_mm", QStringLiteral("2.5"));
    set("circle_center_z_mm", QStringLiteral("30"));
    set("circle_normal_x", QStringLiteral("0.1"));
    set("circle_normal_y", QStringLiteral("-0.2"));
    set("circle_normal_z", QStringLiteral("-0.97"));
    set("circle_radius_mm", QStringLiteral("2.1"));
    set("pupil_diameter_3d_mm", QStringLiteral("4.2"));
    set("gaze_phi_radians", QStringLiteral("0.13"));
    set("gaze_theta_radians", QStringLiteral("-0.18"));
  }
  if (mappedValid) {
    set("mapped_gaze_u_px", QStringLiteral("2.25"));
    set("mapped_gaze_v_px", QStringLiteral("1.75"));
  }
  return row;
}

struct FixtureOptions {
  bool includeRightEye = true;
  bool includeRightTracking = true;
  bool missingTrackingHeader = false;
  bool nonFiniteSceneTime = false;
  bool nonMonotonicSceneTime = false;
  bool overflowingSceneDuration = false;
  bool duplicateEyeSequence = false;
  bool excessiveSceneBytes = false;
  bool rawStatusMismatch = false;
  bool modelIdentityMismatch = false;
  bool eyeTrackingTimeMismatch = false;
  bool eyeTrackingSizeMismatch = false;
  bool crossChunkQuotedField = false;
  bool oversizedCsvField = false;
  int rotation = 180;
};

std::filesystem::path makeArchive(const QString &root, const FixtureOptions &options = {}) {
  const QString sessionPath = QDir(root).filePath(QStringLiteral("session"));
  require(QDir().mkpath(sessionPath), "fixture session directory must be created");

  const QByteArray scene0 = jpeg(8, 5, QColor(240, 10, 10));
  const QByteArray scene1 = jpeg(9, 6, QColor(10, 240, 10));
  const QByteArray scene2 = jpeg(10, 7, QColor(10, 10, 240));
  const QByteArray eye0 = jpeg(6, 4, QColor(220, 220, 10));
  const QByteArray eye1 = jpeg(7, 5, QColor(10, 220, 220));
  const QByteArray eye2 = jpeg(8, 6, QColor(220, 10, 220));
  const QByteArray rightEye0 = jpeg(6, 4, QColor(240, 80, 20));
  const QByteArray rightEye1 = jpeg(7, 5, QColor(20, 80, 240));
  const QByteArray rightEye2 = jpeg(8, 6, QColor(80, 240, 20));
  writeFile(QDir(sessionPath).filePath(QStringLiteral("Scene.mjpeg")), scene0 + scene1 + scene2);
  writeFile(QDir(sessionPath).filePath(QStringLiteral("Left Eye.mjpeg")), eye0 + eye1 + eye2);
  if (options.includeRightEye) {
    writeFile(QDir(sessionPath).filePath(QStringLiteral("Right Eye.mjpeg")),
              rightEye0 + rightEye1 + rightEye2);
  }

  QByteArray sceneCsv("callback_steady_seconds,sequence,width,height,bytes\n");
  const QByteArray firstSceneTime = options.nonFiniteSceneTime
                                        ? QByteArray("nan")
                                        : options.overflowingSceneDuration
                                              ? QByteArray("-1.7976931348623157e308")
                                              : QByteArray("100.0");
  sceneCsv += firstSceneTime + ",10,8,5," +
              QByteArray::number(scene0.size() + (options.excessiveSceneBytes ? 1 : 0)) + "\n";
  sceneCsv += (options.nonMonotonicSceneTime
                   ? QByteArray("99.0")
                   : options.overflowingSceneDuration ? QByteArray("0") : QByteArray("101.0")) +
              ",11,9,6," + QByteArray::number(scene1.size()) + "\n";
  sceneCsv += (options.overflowingSceneDuration ? QByteArray("1.7976931348623157e308")
                                                : QByteArray("102.0")) +
              ",12,10,7," + QByteArray::number(scene2.size()) + "\n";
  writeFile(QDir(sessionPath).filePath(QStringLiteral("Scene_timestamps.csv")), sceneCsv);

  QByteArray eyeCsv("callback_steady_seconds,sequence,width,height,bytes\n");
  eyeCsv += "100.0,200,6,4," + QByteArray::number(eye0.size()) + "\n";
  eyeCsv += "101.0," + QByteArray(options.duplicateEyeSequence ? "200" : "201") +
            ",7,5," + QByteArray::number(eye1.size()) + "\n";
  eyeCsv += "102.0,203,8,6," + QByteArray::number(eye2.size()) + "\n";
  writeFile(QDir(sessionPath).filePath(QStringLiteral("Left Eye_timestamps.csv")), eyeCsv);

  if (options.includeRightEye) {
    QByteArray rightEyeCsv("callback_steady_seconds,sequence,width,height,bytes\n");
    rightEyeCsv += "100.2,300,6,4," + QByteArray::number(rightEye0.size()) + "\n";
    rightEyeCsv += "101.2,301,7,5," + QByteArray::number(rightEye1.size()) + "\n";
    rightEyeCsv += "101.7,302,8,6," + QByteArray::number(rightEye2.size()) + "\n";
    writeFile(QDir(sessionPath).filePath(QStringLiteral("Right Eye_timestamps.csv")), rightEyeCsv);
  }

  QStringList header = trackingHeader();
  if (options.missingTrackingHeader) {
    header.removeAll(QStringLiteral("near_eye_input_rotation_degrees"));
  }
  QByteArray trackingCsv = csvRow(header);
  const auto appendTracking = [&](QStringList row) {
    if (options.missingTrackingHeader) {
      row.removeAt(trackingHeader().indexOf(QStringLiteral("near_eye_input_rotation_degrees")));
    }
    trackingCsv += csvRow(row);
  };
  QStringList firstTrackingRow = trackingRow(200, 100.0, true, true, options.rotation, true);
  if (options.rawStatusMismatch) {
    firstTrackingRow[trackingHeader().indexOf(QStringLiteral("raw_left_eye_recording_status"))] =
        QStringLiteral("write_failed");
  }
  if (options.modelIdentityMismatch) {
    firstTrackingRow[trackingHeader().indexOf(QStringLiteral("eye_model_sequence"))] =
        QStringLiteral("999");
  }
  if (options.eyeTrackingTimeMismatch) {
    firstTrackingRow[trackingHeader().indexOf(QStringLiteral("eye_steady_seconds"))] =
        QStringLiteral("100.25");
    firstTrackingRow[trackingHeader().indexOf(QStringLiteral("eye_model_timestamp_seconds"))] =
        QStringLiteral("100.25");
  }
  if (options.eyeTrackingSizeMismatch) {
    firstTrackingRow[trackingHeader().indexOf(QStringLiteral("eye_width_px"))] =
        QStringLiteral("7");
  }
  const int errorColumn = trackingHeader().indexOf(QStringLiteral("error"));
  if (options.crossChunkQuotedField) {
    QStringList probeRow = firstTrackingRow;
    probeRow[errorColumn] = QStringLiteral(",");
    const QByteArray probe = csvRow(probeRow);
    const qsizetype quotedFieldMarker = probe.lastIndexOf(QByteArrayLiteral(",\""));
    require(quotedFieldMarker >= 0, "quoted tracking fixture marker must exist");
    const qsizetype contentStart =
        trackingCsv.size() + quotedFieldMarker + QByteArrayLiteral(",\"").size();
    constexpr qsizetype chunkBoundary = 1024 * 1024;
    const qsizetype quoteIndex = chunkBoundary - 1 - contentStart;
    require(quoteIndex > 8 && quoteIndex + 32 <= chunkBoundary,
            "quoted tracking fixture must fit the field limit");
    QString value(quoteIndex + 32, QLatin1Char('a'));
    value[quoteIndex / 2] = QLatin1Char(',');
    value[quoteIndex / 2 + 1] = QLatin1Char('\n');
    value[quoteIndex] = QLatin1Char('"');
    firstTrackingRow[errorColumn] = std::move(value);
  } else if (options.oversizedCsvField) {
    firstTrackingRow[errorColumn] = QString(1024 * 1024 + 1, QLatin1Char('x'));
  }
  appendTracking(firstTrackingRow);
  appendTracking(trackingRow(201, 101.0, true, false, options.rotation, false, 7, 5));
  appendTracking(trackingRow(202, 101.5, false, true, options.rotation, true));
  writeFile(QDir(sessionPath).filePath(QStringLiteral("eye_tracking.csv")), trackingCsv);
  if (options.includeRightEye && options.includeRightTracking) {
    QByteArray rightTrackingCsv = csvRow(trackingHeader(true));
    rightTrackingCsv += csvRow(trackingRow(300, 100.2, true, true, 0, false, 6, 4, true));
    rightTrackingCsv += csvRow(trackingRow(301, 101.2, true, false, 0, false, 7, 5, true));
    rightTrackingCsv += csvRow(trackingRow(302, 101.7, true, true, 0, false, 8, 6, true));
    writeFile(QDir(sessionPath).filePath(QStringLiteral("right_eye_tracking.csv")),
              rightTrackingCsv);
  }
  writeFile(QDir(sessionPath).filePath(QStringLiteral("active_mapping.json")), QByteArray("{}"));

  const QString archivePath = QDir(root).filePath(QStringLiteral("fixture.xdc"));
  const etcap::XdcWriteResult result = etcap::writeXdcArchive(
      std::filesystem::path(sessionPath.toStdWString()), std::filesystem::path(archivePath.toStdWString()));
  if (!result.ok) {
    std::cerr << result.error.toUtf8().constData() << '\n';
  }
  require(result.ok, "synthetic canonical session must package");
  return std::filesystem::path(archivePath.toStdWString());
}

void testSynchronisationAndGeometry() {
  QTemporaryDir directory;
  require(directory.isValid(), "temporary directory must be valid");
  const std::filesystem::path archivePath = makeArchive(directory.path());

  etcap::RecordingPlaybackData data;
  QString error;
  require(data.open(archivePath, &error), "valid playback data must open");
  const etcap::PlaybackFrame representative =
      data.representativeFrame(true, &error);
  require(representative.scene.valid && representative.eye.valid &&
              representative.rightEye.valid && error.isEmpty(),
          "binocular demo representative frame must contain all three video streams");
  require(std::abs(data.durationSeconds() - 2.0) < 1e-12,
          "scene timestamps must own playback duration");

  const etcap::PlaybackFrame first = data.frameAt(0.4, &error);
  require(first.scene.valid && first.scene.sequence == 10,
          "scene lookup must use the latest prior timestamp");
  require(first.scene.sourceWidth == 8 && first.scene.sourceHeight == 5,
          "scene source dimensions must come from its timestamp row");
  require(first.rightEye.valid && first.rightEye.sequence == 300,
          "right-eye lookup must use the latest prior right-eye timestamp");
  require(first.rightTracking.valid && first.rightTracking.eyeSequence == 300 &&
              first.rightTracking.pupilValid && first.rightTracking.eyeModelValid,
          "right-eye analysis must join the exact persisted right-eye frame");
  require(first.tracking.eyeSequence == 200 && first.tracking.pupilValid &&
              first.tracking.projectedSphere.valid && first.tracking.projectedEllipse.valid &&
              first.tracking.eyeModelValid && first.tracking.mappedGazeValid &&
              first.tracking.nearEyeInputRotationDegrees == 180,
          "valid tracking fields must be preserved for playback drawing");

  const etcap::PlaybackFrame invalid = data.frameAt(1.1, &error);
  require(invalid.tracking.eyeSequence == 201,
          "tracking lookup must use the latest prior steady timestamp");
  require(invalid.eye.valid && invalid.eye.sequence == 201,
          "near-eye lookup must join the exact persisted sequence");
  require(invalid.rightEye.valid && invalid.rightEye.sequence == 300,
          "right-eye lookup must remain on its prior frame before the next timestamp");
  require(invalid.rightTracking.valid && invalid.rightTracking.eyeSequence == 300,
          "right-eye overlay must remain paired with the displayed prior frame");
  require(!invalid.tracking.pupilValid && !invalid.tracking.eyeModelValid &&
              !invalid.tracking.mappedGazeValid,
          "invalid detection and gaze rows must clear their overlays immediately");

  const etcap::PlaybackFrame unavailable = data.frameAt(1.8, &error);
  require(unavailable.eye.valid && unavailable.eye.sequence == 201,
          "an unjoinable raw result must not pretend to own an eye frame");
  require(unavailable.rightEye.valid && unavailable.rightEye.sequence == 302,
          "right-eye lookup must advance independently of left-eye analysis rows");
  require(unavailable.rightTracking.valid && unavailable.rightTracking.eyeSequence == 302 &&
              unavailable.rightTracking.pupilValid,
          "right-eye overlay must advance with its own analysis timeline");
  require(unavailable.tracking.eyeSequence == 202 && !unavailable.tracking.valid &&
              !unavailable.tracking.pupilValid && !unavailable.tracking.eyeModelValid,
          "unjoinable tracking geometry must not be applied to the held eye image");
  require(unavailable.tracking.mappedGazeValid,
          "scene mapped gaze must continue to follow the active tracking row");

  require(data.frameAt(-20.0).scene.sequence == 10, "negative playback time must clamp to zero");
  require(data.frameAt(20.0).scene.sequence == 12, "late playback time must clamp to duration");
  data.close();
  require(!data.isOpen(), "close must release the archive");
}

void testLegacySingleEyePlaybackRemainsReadable() {
  QTemporaryDir directory;
  require(directory.isValid(), "legacy playback temporary directory must be valid");
  FixtureOptions options;
  options.includeRightEye = false;
  const std::filesystem::path archivePath = makeArchive(directory.path(), options);
  etcap::RecordingPlaybackData data;
  QString error;
  require(data.open(archivePath, &error), "legacy single-eye playback data must still open");
  const etcap::PlaybackFrame frame = data.frameAt(0.4, &error);
  require(frame.eye.valid && !frame.rightEye.valid,
          "legacy playback must expose its left eye without inventing a right eye");
  error.clear();
  const etcap::PlaybackFrame rejectedDemo =
      data.representativeFrame(true, &error);
  require(!rejectedDemo.scene.valid && !error.isEmpty(),
          "binocular demo selection must reject a recording without right-eye video");
  error.clear();
  const etcap::PlaybackFrame monocularDemo =
      data.representativeFrame(false, &error);
  require(monocularDemo.scene.valid && monocularDemo.eye.valid &&
              !monocularDemo.rightEye.valid && error.isEmpty(),
          "monocular representative selection must preserve legacy playback support");
}

void testSchemaTwoRightVideoRemainsReadableWithoutOverlay() {
  QTemporaryDir directory;
  require(directory.isValid(), "schema-v2 playback temporary directory must be valid");
  FixtureOptions options;
  options.includeRightTracking = false;
  const std::filesystem::path archivePath = makeArchive(directory.path(), options);
  etcap::RecordingPlaybackData data;
  QString error;
  require(data.open(archivePath, &error), "schema-v2 binocular playback data must still open");
  const etcap::PlaybackFrame frame = data.frameAt(0.4, &error);
  require(frame.rightEye.valid && !frame.rightTracking.valid,
          "schema-v2 playback must show right video without inventing right overlay data");
}

void requireRejected(const FixtureOptions &options, const char *message,
                     const QString &expectedError = {}) {
  QTemporaryDir directory;
  require(directory.isValid(), "temporary directory must be valid");
  const std::filesystem::path archivePath = makeArchive(directory.path(), options);
  etcap::RecordingPlaybackData data;
  QString error;
  require(!data.open(archivePath, &error) && !error.isEmpty(), message);
  require(expectedError.isEmpty() || error.contains(expectedError),
          "rejection must preserve its specific parse error");
}

void testCrossChunkQuotedCsv() {
  QTemporaryDir directory;
  require(directory.isValid(), "temporary directory must be valid");
  FixtureOptions options;
  options.crossChunkQuotedField = true;
  const std::filesystem::path archivePath = makeArchive(directory.path(), options);
  etcap::RecordingPlaybackData data;
  QString error;
  require(data.open(archivePath, &error),
          "quoted CSV fields spanning chunks, escaped quotes, and embedded newlines must parse");
  const etcap::PlaybackFrame frame = data.frameAt(0.0, &error);
  require(frame.tracking.valid && frame.tracking.eyeSequence == 200,
          "cross-chunk optional text must not disturb indexed tracking fields");
}

void testMalformedCsvIsRejected() {
  FixtureOptions options;
  options.missingTrackingHeader = true;
  requireRejected(options, "missing tracking headers must be rejected");

  options = FixtureOptions{};
  options.nonFiniteSceneTime = true;
  requireRejected(options, "non-finite scene timestamps must be rejected");

  options = FixtureOptions{};
  options.nonMonotonicSceneTime = true;
  requireRejected(options, "non-monotonic scene timestamps must be rejected");

  options = FixtureOptions{};
  options.overflowingSceneDuration = true;
  requireRejected(options, "an overflowing scene duration must be rejected",
                  QStringLiteral("finite playback range"));

  options = FixtureOptions{};
  options.duplicateEyeSequence = true;
  requireRejected(options, "duplicate eye sequences must be rejected");

  options = FixtureOptions{};
  options.excessiveSceneBytes = true;
  requireRejected(options, "timestamp byte ranges beyond MJPEG must be rejected");

  options = FixtureOptions{};
  options.rotation = 90;
  requireRejected(options, "unsupported near-eye input rotations must be rejected");

  options = FixtureOptions{};
  options.rawStatusMismatch = true;
  requireRejected(options, "raw-eye persisted flag and terminal status must agree");

  options = FixtureOptions{};
  options.modelIdentityMismatch = true;
  requireRejected(options, "3D model identity must match the joined eye frame");

  options = FixtureOptions{};
  options.eyeTrackingTimeMismatch = true;
  requireRejected(options, "tracking steady time must match the persisted raw-eye frame");

  options = FixtureOptions{};
  options.eyeTrackingSizeMismatch = true;
  requireRejected(options, "tracking dimensions must match the persisted raw-eye frame");

  options = FixtureOptions{};
  options.oversizedCsvField = true;
  requireRejected(options, "CSV fields above the memory bound must be rejected",
                  QStringLiteral("1 MiB"));
}

} // namespace

int main() {
  testSynchronisationAndGeometry();
  testLegacySingleEyePlaybackRemainsReadable();
  testSchemaTwoRightVideoRemainsReadableWithoutOverlay();
  testCrossChunkQuotedCsv();
  testMalformedCsvIsRejected();
  std::cout << "recording playback data tests passed\n";
  return 0;
}
