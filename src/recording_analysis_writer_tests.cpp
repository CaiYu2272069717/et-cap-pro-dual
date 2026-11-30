#include "recording_analysis_writer.h"
#include "recording_session_path.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>

#include <QtCore/QFile>
#include <QtCore/QTemporaryDir>

namespace {

void require(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    std::exit(1);
  }
}

etcap::NearEyePreviewResult completeResult() {
  etcap::NearEyePreviewResult result;
  result.frame.sequence = 42;
  result.frame.steadySeconds = 123.75;
  result.frame.width = 640;
  result.frame.height = 480;
  result.frame.hasFrame = true;
  result.pupilDetected = true;
  result.pupil.valid = true;
  result.pupil.cx = 321.5;
  result.pupil.cy = 201.25;
  result.pupil.majorRadius = 24.0;
  result.pupil.minorRadius = 19.0;
  result.pupil.thetaRadians = 0.25;
  result.pupilRoi = QRect(200, 100, 240, 240);
  result.stable = true;
  result.stableSeconds = 1.5;
  result.diffMeanNorm = 0.0125;
  result.diffMaxNorm = 0.025;
  result.eyeModelValid = true;
  result.eyeModel.valid = true;
  result.eyeModel.status = "ok";
  result.eyeModel.sequence = 42;
  result.eyeModel.timestampSeconds = 123.75;
  result.eyeModel.confidence = 0.87;
  result.eyeModel.modelConfidence = 0.91;
  result.eyeModel.projectedSphere = {true, 320.0, 241.0, 105.0, 98.0, 0.11};
  result.eyeModel.projectedEllipse = {true, 322.0, 202.0, 23.5, 17.5, -0.22};
  result.eyeModel.sphereCenter = cv::Vec3d(1.25, -2.5, 33.75);
  result.eyeModel.sphereRadius = 10.4;
  result.eyeModel.circleCenter = cv::Vec3d(0.5, 1.0, 2.0);
  result.eyeModel.circleNormal = cv::Vec3d(0.1, -0.2, 0.97);
  result.eyeModel.circleRadius = 2.1;
  result.eyeModel.diameter3d = 4.2;
  result.eyeModel.phi = 0.13;
  result.eyeModel.theta = -0.18;
  return result;
}

QByteArray readFile(const QString &path) {
  QFile file(path);
  require(file.open(QIODevice::ReadOnly), "CSV file must be readable");
  return file.readAll();
}

QByteArrayList parseCsvRow(const QByteArray &line) {
  QByteArrayList fields;
  QByteArray field;
  bool quoted = false;
  for (int index = 0; index < line.size(); ++index) {
    const char character = line.at(index);
    if (quoted && character == '"' && index + 1 < line.size() && line.at(index + 1) == '"') {
      field.append('"');
      ++index;
    } else if (character == '"') {
      quoted = !quoted;
    } else if (character == ',' && !quoted) {
      fields.append(field);
      field.clear();
    } else {
      field.append(character);
    }
  }
  fields.append(field);
  return fields;
}

void requireNumber(const QByteArrayList &fields, int index, double expected, const char *message) {
  require(index < fields.size(), message);
  require(std::abs(fields.at(index).toDouble() - expected) < 1e-12, message);
}

void testWritesCompleteTrackingRow() {
  QTemporaryDir directory;
  require(directory.isValid(), "temporary directory must be valid");
  const QString path = directory.filePath(QStringLiteral("eye_tracking.csv"));

  etcap::RecordingAnalysisWriter writer;
  QString error;
  require(writer.start(std::filesystem::path(path.toStdWString()), 180, &error),
          "writer must open the tracking CSV");
  etcap::MappedGazeSample gaze{true, etcap::CalibrationModel::MapT6, true,
                                QPointF(1200.5, 456.25)};
  gaze.source = QStringLiteral("binocular");
  gaze.rightEyeValid = true;
  gaze.rightEye.valid = true;
  gaze.rightEye.eyeId = 0;
  gaze.rightEye.sequence = 43;
  gaze.rightEye.timestampSeconds = 123.751953125;
  gaze.rightEye.confidence = 0.86;
  gaze.rightEye.sphereCenter = cv::Vec3d(2.0, -1.0, 34.0);
  gaze.rightEye.circleNormal = cv::Vec3d(0.02, -0.03, 0.99);
  gaze.binocularValid = true;
  gaze.binocular.valid = true;
  gaze.binocular.status = "ok";
  gaze.binocular.timestampSeconds = 123.751;
  gaze.binocular.confidence = 0.865;
  gaze.binocular.eyeCentersScene =
      {cv::Vec3d(20.0, 15.0, -20.0), cv::Vec3d(-40.0, 15.0, -20.0)};
  gaze.binocular.gazeNormalsScene =
      {cv::Vec3d(-0.02, -0.01, 0.99), cv::Vec3d(0.04, -0.01, 0.99)};
  gaze.binocular.gazePointScene = cv::Vec3d(0.0, 0.0, 500.0);
  gaze.binocular.raySeparationMm = 0.25;
  require(writer.append(completeResult(), gaze, etcap::RawLeftEyeFrameStatus::Persisted, &error),
          "writer must append the complete row");
  require(writer.stop(&error), "writer must close the complete CSV");

  const QByteArray contents = readFile(path);
  const QByteArrayList lines = contents.split('\n');
  require(lines.size() >= 2, "CSV must contain one data row");
  const QByteArrayList header = parseCsvRow(lines.at(0));
  const QByteArrayList row = parseCsvRow(lines.at(1));
  const QByteArrayList expectedHeader{
      "eye_sequence", "eye_steady_seconds", "eye_capture_time_seconds", "eye_width_px", "eye_height_px",
      "near_eye_input_rotation_degrees", "raw_left_eye_persisted", "raw_left_eye_recording_status",
      "pupil_detected", "pupil_valid", "pupil_roi_x_px", "pupil_roi_y_px", "pupil_roi_width_px",
      "pupil_roi_height_px", "pupil_cx_px", "pupil_cy_px", "pupil_major_radius_px",
      "pupil_minor_radius_px", "pupil_theta_radians", "near_eye_stable", "near_eye_stable_seconds",
      "near_eye_diff_mean_norm", "near_eye_diff_max_norm", "eye_model_computed", "eye_model_valid",
      "eye_model_status", "eye_model_sequence", "eye_model_timestamp_seconds", "eye_confidence",
      "eye_model_confidence", "projected_sphere_valid", "projected_sphere_cx_px",
      "projected_sphere_cy_px", "projected_sphere_major_radius_px", "projected_sphere_minor_radius_px",
      "projected_sphere_theta_radians", "projected_ellipse_valid", "projected_ellipse_cx_px",
      "projected_ellipse_cy_px", "projected_ellipse_major_radius_px", "projected_ellipse_minor_radius_px",
      "projected_ellipse_theta_radians", "sphere_center_x_mm", "sphere_center_y_mm", "sphere_center_z_mm",
      "sphere_radius_mm", "circle_center_x_mm", "circle_center_y_mm", "circle_center_z_mm",
      "circle_normal_x", "circle_normal_y", "circle_normal_z", "circle_radius_mm",
      "pupil_diameter_3d_mm", "gaze_phi_radians", "gaze_theta_radians", "mapping_active",
      "mapping_model", "mapped_gaze_valid", "mapped_gaze_u_px", "mapped_gaze_v_px", "error",
      "mapping_source", "right_eye_valid", "right_eye_sequence", "right_eye_timestamp_seconds",
      "right_eye_confidence", "right_sphere_center_x_mm", "right_sphere_center_y_mm",
      "right_sphere_center_z_mm", "right_circle_normal_x", "right_circle_normal_y",
      "right_circle_normal_z", "binocular_valid", "binocular_timestamp_seconds",
      "binocular_confidence", "binocular_eye0_center_x_mm", "binocular_eye0_center_y_mm",
      "binocular_eye0_center_z_mm", "binocular_eye1_center_x_mm", "binocular_eye1_center_y_mm",
      "binocular_eye1_center_z_mm", "binocular_eye0_normal_x", "binocular_eye0_normal_y",
      "binocular_eye0_normal_z", "binocular_eye1_normal_x", "binocular_eye1_normal_y",
      "binocular_eye1_normal_z", "binocular_gaze_x_mm", "binocular_gaze_y_mm",
      "binocular_gaze_z_mm", "binocular_ray_separation_mm", "binocular_status",
      "binocular_eye_timestamp_delta_ms"};
  require(header == expectedHeader, "CSV header order must be stable and complete");
  require(row.size() == expectedHeader.size(), "CSV row must align with every header field");
  require(row.at(0) == "42" && row.at(5) == "180" && row.at(6) == "1" && row.at(7) == "persisted",
          "CSV row must preserve join, transform, and raw-frame status fields");
  require(row.at(8) == "1" && row.at(9) == "1" && row.at(19) == "1" && row.at(23) == "1" &&
              row.at(24) == "1" && row.at(25) == "ok" && row.at(30) == "1" && row.at(36) == "1" &&
              row.at(56) == "1" && row.at(57) == "map_t6" && row.at(58) == "1" && row.at(61).isEmpty(),
          "CSV row must preserve all validity and model fields at their declared indexes");
  requireNumber(row, 1, 123.75, "steady seconds must be indexed correctly");
  requireNumber(row, 3, 640.0, "width must be indexed correctly");
  requireNumber(row, 4, 480.0, "height must be indexed correctly");
  requireNumber(row, 10, 200.0, "ROI x must be indexed correctly");
  requireNumber(row, 11, 100.0, "ROI y must be indexed correctly");
  requireNumber(row, 12, 240.0, "ROI width must be indexed correctly");
  requireNumber(row, 13, 240.0, "ROI height must be indexed correctly");
  requireNumber(row, 14, 321.5, "pupil cx must be indexed correctly");
  requireNumber(row, 15, 201.25, "pupil cy must be indexed correctly");
  requireNumber(row, 16, 24.0, "pupil major radius must be indexed correctly");
  requireNumber(row, 17, 19.0, "pupil minor radius must be indexed correctly");
  requireNumber(row, 18, 0.25, "pupil orientation must be indexed correctly");
  requireNumber(row, 20, 1.5, "stability duration must be indexed correctly");
  requireNumber(row, 21, 0.0125, "stability mean must be indexed correctly");
  requireNumber(row, 22, 0.025, "stability max must be indexed correctly");
  requireNumber(row, 26, 42.0, "model sequence must be indexed correctly");
  requireNumber(row, 27, 123.75, "model timestamp must be indexed correctly");
  requireNumber(row, 28, 0.87, "model confidence must be indexed correctly");
  requireNumber(row, 29, 0.91, "model confidence must be indexed correctly");
  requireNumber(row, 31, 320.0, "projected sphere x must be indexed correctly");
  requireNumber(row, 32, 241.0, "projected sphere y must be indexed correctly");
  requireNumber(row, 33, 105.0, "projected sphere major radius must be indexed correctly");
  requireNumber(row, 34, 98.0, "projected sphere minor radius must be indexed correctly");
  requireNumber(row, 35, 0.11, "projected sphere orientation must be indexed correctly");
  requireNumber(row, 37, 322.0, "projected pupil x must be indexed correctly");
  requireNumber(row, 38, 202.0, "projected pupil y must be indexed correctly");
  requireNumber(row, 39, 23.5, "projected pupil major radius must be indexed correctly");
  requireNumber(row, 40, 17.5, "projected pupil minor radius must be indexed correctly");
  requireNumber(row, 41, -0.22, "projected pupil orientation must be indexed correctly");
  requireNumber(row, 42, 1.25, "sphere x must be indexed correctly");
  requireNumber(row, 43, -2.5, "sphere y must be indexed correctly");
  requireNumber(row, 44, 33.75, "sphere z must be indexed correctly");
  requireNumber(row, 45, 10.4, "sphere radius must be indexed correctly");
  requireNumber(row, 46, 0.5, "circle x must be indexed correctly");
  requireNumber(row, 47, 1.0, "circle y must be indexed correctly");
  requireNumber(row, 48, 2.0, "circle z must be indexed correctly");
  requireNumber(row, 49, 0.1, "normal x must be indexed correctly");
  requireNumber(row, 50, -0.2, "normal y must be indexed correctly");
  requireNumber(row, 51, 0.97, "normal z must be indexed correctly");
  requireNumber(row, 52, 2.1, "circle radius must be indexed correctly");
  requireNumber(row, 53, 4.2, "3D pupil diameter must be indexed correctly");
  requireNumber(row, 54, 0.13, "gaze phi must be indexed correctly");
  requireNumber(row, 55, -0.18, "gaze theta must be indexed correctly");
  requireNumber(row, 59, 1200.5, "mapped gaze u must be indexed correctly");
  requireNumber(row, 60, 456.25, "mapped gaze v must be indexed correctly");
  require(row.at(62) == "binocular" && row.at(63) == "1" && row.at(64) == "43" &&
              row.at(73) == "1",
          "CSV row must append mapping source and right/binocular identity fields");
  requireNumber(row, 65, 123.751953125, "right eye timestamp must be indexed correctly");
  requireNumber(row, 67, 2.0, "right eye sphere center must be indexed correctly");
  requireNumber(row, 74, 123.751, "binocular timestamp must be indexed correctly");
  requireNumber(row, 76, 20.0, "binocular right eye scene center must be indexed correctly");
  requireNumber(row, 79, -40.0, "binocular left eye scene center must be indexed correctly");
  requireNumber(row, 90, 500.0, "binocular gaze point must be indexed correctly");
  requireNumber(row, 91, 0.25, "binocular ray separation must be indexed correctly");
  require(row.at(92) == "ok", "binocular status must be indexed correctly");
  requireNumber(row, 93, 1.953125, "paired eye timestamp delta must be milliseconds");
}

void testPye3dResultLayoutMatchesWriterTranslationUnit() {
  QTemporaryDir directory;
  require(directory.isValid(), "ABI-layout temporary directory must be valid");
  const QString path = directory.filePath(QStringLiteral("eye_tracking.csv"));

  etcap::NearEyePreviewResult result = completeResult();
  result.eyeModel.calibrationReferenceActive = true;
  result.eyeModel.calibrationModelOffsetMm = 901.0;
  result.eyeModel.calibrationModelCandidateOffsetMm = 902.0;
  result.eyeModel.calibrationModelMaxCompensationMm = 903.0;
  result.eyeModel.calibrationModelSlipWarningThresholdMm = 904.0;
  result.eyeModel.calibrationModelSlipWarning = true;

  etcap::RecordingAnalysisWriter writer;
  QString error;
  require(writer.start(std::filesystem::path(path.toStdWString()), 0, &error),
          "writer must open the ABI-layout CSV");
  require(writer.append(result, {}, etcap::RawLeftEyeFrameStatus::Persisted, &error),
          "writer must append the ABI-layout row");
  require(writer.stop(&error), "writer must close the ABI-layout CSV");

  const QByteArrayList lines = readFile(path).split('\n');
  require(lines.size() >= 2, "ABI-layout CSV must contain one data row");
  const QByteArrayList row = parseCsvRow(lines.at(1));
  require(row.size() > 43, "ABI-layout CSV must contain the projected and sphere fields");
  requireNumber(row, 37, 322.0,
                "writer translation unit must use the current projected-ellipse layout");
  requireNumber(row, 42, 1.25,
                "writer translation unit must not interpret calibration metadata as sphere geometry");
  requireNumber(row, 44, 33.75,
                "writer translation unit must preserve the current sphere-center layout");
}

void testWritesMissingValuesAsEmptyCells() {
  QTemporaryDir directory;
  require(directory.isValid(), "temporary directory must be valid");
  const QString path = directory.filePath(QStringLiteral("eye_tracking.csv"));

  etcap::NearEyePreviewResult result;
  result.frame.sequence = 7;
  result.frame.steadySeconds = 12.0;
  result.frame.width = 640;
  result.frame.height = 480;
  result.frame.hasFrame = true;
  result.pupilDetected = false;
  result.pupil.valid = false;
  result.pupil.cx = std::numeric_limits<double>::quiet_NaN();
  result.eyeModelValid = false;
  result.eyeModel.status = "not_run, \"no pupil\"";
  result.eyeModel.sphereCenter[0] = std::numeric_limits<double>::infinity();
  result.eyeModel.projectedSphere = {true, std::numeric_limits<double>::quiet_NaN(), 2.0, 3.0, 4.0, 5.0};
  result.eyeModel.projectedEllipse = {false, 1.0, 2.0, 3.0, 4.0, 5.0};
  result.error = QStringLiteral("pupil detector \"failed\", retry");

  etcap::RecordingAnalysisWriter writer;
  QString error;
  require(writer.start(std::filesystem::path(path.toStdWString()), 0, &error),
          "writer must open the tracking CSV");
  const etcap::MappedGazeSample gaze{false, etcap::CalibrationModel::None, false,
                                      QPointF(std::numeric_limits<double>::quiet_NaN(),
                                              std::numeric_limits<double>::infinity())};
  require(writer.append(result, gaze, etcap::RawLeftEyeFrameStatus::DroppedByWriterQueue, &error),
          "writer must append an invalid result row");
  require(writer.stop(&error), "writer must close the invalid-result CSV");

  const QByteArray contents = readFile(path);
  const QByteArray lower = contents.toLower();
  require(contents.contains("0,0") && contents.contains("not_run, \"\"no pupil\"\"") &&
              contents.contains("pupil detector \"\"failed\"\", retry"),
          "invalid result flags and escaped status/error text must remain present");
  require(!lower.contains("nan") && !lower.contains("inf"),
          "unavailable numeric cells must never serialize nan or inf");
  const QByteArrayList row = parseCsvRow(contents.split('\n').at(1));
  require(row.size() == 94 && row.at(92).isEmpty() && row.at(93).isEmpty(),
          "missing binocular diagnostics must use empty cells");
  require(row.at(30) == "0" && row.at(36) == "0", "invalid projected ellipse validity flags must be zero");
  for (int index = 31; index <= 35; ++index) {
    require(row.at(index).isEmpty(), "invalid projected sphere numeric cells must be empty");
  }
  for (int index = 37; index <= 41; ++index) {
    require(row.at(index).isEmpty(), "invalid projected pupil numeric cells must be empty");
  }
}

void testWritesRightEyeTrackingHeader() {
  QTemporaryDir directory;
  require(directory.isValid(), "right-eye temporary directory must be valid");
  const QString path = directory.filePath(QStringLiteral("right_eye_tracking.csv"));

  etcap::RecordingAnalysisWriter writer;
  QString error;
  require(writer.start(std::filesystem::path(path.toStdWString()), 0,
                       etcap::RecordedEyeRole::Right, &error),
          "writer must open the right-eye tracking CSV");
  require(writer.append(completeResult(), {}, etcap::RawEyeFrameStatus::Persisted, &error),
          "writer must append the right-eye tracking row");
  require(writer.stop(&error), "writer must close the right-eye tracking CSV");

  const QByteArray header = readFile(path).split('\n').at(0);
  require(header.contains("raw_right_eye_persisted") &&
              header.contains("raw_right_eye_recording_status") &&
              !header.contains("raw_left_eye_persisted"),
          "right-eye analysis must identify its own raw stream in the CSV header");
}

void testUnavailableBinocularTimingStaysEmpty() {
  const auto writeRow = [](const etcap::NearEyePreviewResult &result,
                           const etcap::MappedGazeSample &gaze) {
    QTemporaryDir directory;
    require(directory.isValid(), "temporary timing directory must be valid");
    const QString path = directory.filePath(QStringLiteral("eye_tracking.csv"));
    etcap::RecordingAnalysisWriter writer;
    QString error;
    require(writer.start(std::filesystem::path(path.toStdWString()), 0, &error),
            "writer must open the timing CSV");
    require(writer.append(result, gaze, etcap::RawLeftEyeFrameStatus::Persisted, &error),
            "writer must append the timing row");
    require(writer.stop(&error), "writer must close the timing CSV");
    return parseCsvRow(readFile(path).split('\n').at(1));
  };
  const auto completeBinocularGaze = [] {
    etcap::MappedGazeSample gaze;
    gaze.rightEyeValid = true;
    gaze.rightEye.valid = true;
    gaze.rightEye.eyeId = 0;
    gaze.rightEye.sequence = 43;
    gaze.rightEye.timestampSeconds = 123.751953125;
    gaze.rightEye.confidence = 0.9;
    gaze.rightEye.circleNormal = cv::Vec3d(0.0, 0.0, 1.0);
    gaze.binocularValid = true;
    gaze.binocular.valid = true;
    gaze.binocular.status = "ok";
    return gaze;
  };

  auto result = completeResult();
  auto gaze = completeBinocularGaze();
  gaze.rightEyeValid = false;
  require(writeRow(result, gaze).at(93).isEmpty(),
          "a binocular result without a valid right-eye datum must not invent timing");

  result = completeResult();
  result.frame.hasFrame = false;
  gaze = completeBinocularGaze();
  require(writeRow(result, gaze).at(93).isEmpty(),
          "a binocular result without the current left frame must not invent timing");

  result = completeResult();
  gaze = completeBinocularGaze();
  gaze.rightEye.timestampSeconds = std::numeric_limits<double>::quiet_NaN();
  require(writeRow(result, gaze).at(93).isEmpty(),
          "a non-finite right-eye timestamp must remain empty");
}

void testValidityFlagsRequireFiniteValues() {
  QTemporaryDir directory;
  require(directory.isValid(), "temporary directory must be valid");
  const QString path = directory.filePath(QStringLiteral("eye_tracking.csv"));

  etcap::NearEyePreviewResult result = completeResult();
  result.pupil.cx = std::numeric_limits<double>::quiet_NaN();
  result.eyeModel.sphereCenter[0] = std::numeric_limits<double>::infinity();
  const etcap::MappedGazeSample gaze{true, etcap::CalibrationModel::MapT6, true,
                                      QPointF(std::numeric_limits<double>::quiet_NaN(), 4.0)};

  etcap::RecordingAnalysisWriter writer;
  QString error;
  require(writer.start(std::filesystem::path(path.toStdWString()), 0, &error), "writer must open the tracking CSV");
  require(writer.append(result, gaze, etcap::RawLeftEyeFrameStatus::WriteFailed, &error),
          "writer must append a finite-gated row");
  require(writer.stop(&error), "writer must close a finite-gated row");

  const QByteArrayList lines = readFile(path).split('\n');
  const QByteArrayList row = parseCsvRow(lines.at(1));
  require(row.at(6) == "0" && row.at(7) == "write_failed" && row.at(9) == "0" && row.at(24) == "0" &&
              row.at(58) == "0" && row.at(14).isEmpty() && row.at(42).isEmpty() && row.at(59).isEmpty(),
          "persisted validity flags must not claim invalid non-finite values are usable");
}

void testEyeModelIdentityMismatchClearsModelGeometry() {
  QTemporaryDir directory;
  require(directory.isValid(), "temporary directory must be valid");
  const QString path = directory.filePath(QStringLiteral("eye_tracking.csv"));

  etcap::NearEyePreviewResult result = completeResult();
  result.eyeModel.sequence = 41;
  result.eyeModel.timestampSeconds = result.frame.steadySeconds + 0.01;

  etcap::RecordingAnalysisWriter writer;
  QString error;
  require(writer.start(std::filesystem::path(path.toStdWString()), 0, &error),
          "writer must open the identity-mismatch CSV");
  const etcap::MappedGazeSample gaze{true, etcap::CalibrationModel::MapT6, true, QPointF(1.0, 2.0)};
  require(writer.append(result, gaze, etcap::RawLeftEyeFrameStatus::Persisted, &error),
          "writer must append an identity-mismatch row honestly");
  require(writer.stop(&error), "writer must close the identity-mismatch CSV");

  const QByteArrayList row = parseCsvRow(readFile(path).split('\n').at(1));
  require(row.at(24) == "0" && row.at(30) == "0" && row.at(36) == "0",
          "a model from another eye frame must not claim valid 3D or projected geometry");
  for (int index = 31; index <= 41; ++index) {
    if (index != 36) {
      require(row.at(index).isEmpty(), "identity-mismatched projected numeric cells must be empty");
    }
  }
}

void testCalibrationAndRecordingPathsAreSiblings() {
  QTemporaryDir directory;
  require(directory.isValid(), "temporary directory must be valid");
  const QDateTime timestamp = QDateTime::fromString(QStringLiteral("20260728-120000-123"),
                                                    QStringLiteral("yyyyMMdd-HHmmss-zzz"));
  const std::filesystem::path root(directory.path().toStdWString());
  const auto claim = [&](etcap::SessionOutputKind kind) {
    return etcap::makeUniqueSessionOutputPath(root, QStringLiteral("lite"), timestamp, kind);
  };
  const auto calibration = claim(etcap::SessionOutputKind::Calibration);
  const auto recording = claim(etcap::SessionOutputKind::Recording);
  require(calibration == root / L"lite-260728-120000-0123-c" &&
              std::filesystem::is_directory(calibration),
          "calibration directory must be created directly under the output root with a -c suffix");
  require(recording == root / L"lite-260728-120000-0123-r" &&
              std::filesystem::is_directory(recording),
          "recording directory must be a sibling with a -r suffix");
  require(!std::filesystem::exists(root / L"calibration"),
          "a new calibration must not create a wrapper directory");

  const auto oldCalibration = root / L"calibration" / L"20260728-120000-screen_nine";
  const auto oldRecording = root / L"20260728-120000-123";
  std::filesystem::create_directories(oldCalibration);
  std::filesystem::create_directory(oldRecording);
  const auto nextCalibration = claim(etcap::SessionOutputKind::Calibration);
  const auto nextRecording = claim(etcap::SessionOutputKind::Recording);
  require(nextCalibration == root / L"lite-260728-120000-0124-c" &&
              std::filesystem::is_directory(nextCalibration) &&
              nextRecording == root / L"lite-260728-120000-0124-r" &&
              std::filesystem::is_directory(nextRecording),
          "same-millisecond collisions must claim new slots and keep the final kind suffix");
  require(std::filesystem::is_directory(oldCalibration) && std::filesystem::is_directory(oldRecording),
          "claiming new sessions must leave existing layouts in place");
}

} // namespace

int main() {
  testWritesCompleteTrackingRow();
  testPye3dResultLayoutMatchesWriterTranslationUnit();
  testWritesRightEyeTrackingHeader();
  testWritesMissingValuesAsEmptyCells();
  testUnavailableBinocularTimingStaysEmpty();
  testValidityFlagsRequireFiniteValues();
  testEyeModelIdentityMismatchClearsModelGeometry();
  testCalibrationAndRecordingPathsAreSiblings();
  std::cout << "recording analysis writer tests passed\n";
  return 0;
}
