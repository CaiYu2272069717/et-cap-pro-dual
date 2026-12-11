#include "calibration_models.h"
#include "calibration_report.h"
#include "binocular_gaze.h"
#include "recording_artifacts.h"

#include <cmath>
#include <cstdlib>
#include <iostream>

#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTemporaryDir>
#include <QtGui/QColor>
#include <QtGui/QGuiApplication>
#include <QtGui/QImage>

namespace {

void require(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    std::exit(1);
  }
}

etcap::SceneCameraIntrinsics testIntrinsics() {
  etcap::SceneCameraIntrinsics intrinsics;
  intrinsics.valid = true;
  intrinsics.imageWidth = 1920;
  intrinsics.imageHeight = 1080;
  intrinsics.K = cv::Matx33d(1000.0, 0.0, 960.0, 0.0, 1000.0, 540.0, 0.0, 0.0, 1.0);
  return intrinsics;
}

std::vector<etcap::NinePointSample> makePinholeSamples() {
  std::vector<etcap::NinePointSample> samples;
  int pointIndex = 1;
  for (int row = 0; row < 4; ++row) {
    for (int column = 0; column < 4; ++column, ++pointIndex) {
      const double x = (column - 1.5) * 0.12;
      const double y = (row - 1.5) * 0.10;
      for (int sampleIndex = 1;
           sampleIndex <= etcap::kCalibrationSamplesRequiredPerPoint; ++sampleIndex) {
        etcap::NinePointSample sample;
        sample.pointIndex = pointIndex;
        sample.sampleIndex = sampleIndex;
        sample.targetPx = QPointF(960.0 + 1000.0 * x, 540.0 + 1000.0 * y);
        sample.circleNormalEye = cv::Vec3d(x, y, 1.0);
        sample.phiRadians = x;
        sample.thetaRadians = y;
        sample.eyeSequence = static_cast<quint32>(pointIndex * 10 + sampleIndex);
        sample.sceneSequence = sample.eyeSequence;
        samples.push_back(sample);
      }
    }
  }
  return samples;
}

std::vector<etcap::NinePointSample> makeQuadraticSamples() {
  std::vector<etcap::NinePointSample> samples;
  int pointIndex = 1;
  for (int row = 0; row < 4; ++row) {
    for (int column = 0; column < 4; ++column, ++pointIndex) {
      const double phi = (column - 1.5) * 0.18;
      const double theta = (row - 1.5) * 0.14;
      const double u = 960.0 + 520.0 * phi + 160.0 * theta + 700.0 * phi * theta +
                       220.0 * phi * phi;
      const double v = 540.0 + 90.0 * phi - 580.0 * theta + 420.0 * theta * theta;
      for (int sampleIndex = 1;
           sampleIndex <= etcap::kCalibrationSamplesRequiredPerPoint; ++sampleIndex) {
        etcap::NinePointSample sample;
        sample.pointIndex = pointIndex;
        sample.sampleIndex = sampleIndex;
        sample.targetPx = QPointF(u, v);
        sample.circleNormalEye = cv::Vec3d(phi, theta, 1.0);
        sample.phiRadians = phi;
        sample.thetaRadians = theta;
        samples.push_back(sample);
      }
    }
  }
  return samples;
}

QPointF quadraticTarget(double phi, double theta) {
  return QPointF(960.0 + 520.0 * phi + 160.0 * theta + 700.0 * phi * theta +
                     220.0 * phi * phi,
                 540.0 + 90.0 * phi - 580.0 * theta + 420.0 * theta * theta);
}

cv::Vec3d pye3dNormal(double phi, double theta) {
  return cv::Vec3d(std::sin(theta) * std::cos(phi), std::cos(theta),
                   std::sin(theta) * std::sin(phi));
}

etcap::BinocularRigExtrinsics cyclopeanTestRig() {
  etcap::BinocularRigExtrinsics rig;
  rig.valid = true;
  rig.eyeCameraToScene[0](0, 3) = 30.0;
  rig.eyeCameraToScene[1](0, 3) = -30.0;
  return rig;
}

std::vector<etcap::BinocularCalibrationSample> makeCyclopeanQuadraticSamples(
    const std::vector<etcap::NinePointSample> &targets) {
  std::vector<etcap::BinocularCalibrationSample> samples;
  samples.reserve(targets.size());
  for (std::size_t index = 0; index < targets.size(); ++index) {
    const etcap::NinePointSample &target = targets[index];
    const cv::Vec3d fusedNormal =
        pye3dNormal(target.phiRadians, 1.2 + target.thetaRadians);
    etcap::BinocularCalibrationSample sample;
    sample.eye0.valid = true;
    sample.eye0.eyeId = 0;
    sample.eye0.sphereCenter = cv::Vec3d(2.0, 1.0, 3.0);
    sample.eye0.circleNormal = fusedNormal * 2.0;
    sample.eye0.phiRadians = target.phiRadians;
    sample.eye0.thetaRadians = 1.2 + target.thetaRadians;
    sample.eye0.confidence = 0.8;
    sample.eye0.timestampSeconds = 10.0 + static_cast<double>(index) * 0.01;
    sample.eye1.valid = true;
    sample.eye1.eyeId = 1;
    sample.eye1.sphereCenter = cv::Vec3d(-2.0, 3.0, 5.0);
    sample.eye1.circleNormal = fusedNormal * 0.5;
    sample.eye1.phiRadians = target.phiRadians;
    sample.eye1.thetaRadians = 1.2 + target.thetaRadians;
    sample.eye1.confidence = 1.0;
    sample.eye1.timestampSeconds = sample.eye0.timestampSeconds + 0.005;
    samples.push_back(sample);
  }
  return samples;
}

void testMapT6SelectionAndSerialization() {
  auto samples = makePinholeSamples();
  samples.front().nearEye2dStable = true;
  samples.front().nearEyeStableSeconds = 1.25;
  samples.front().nearEyeDiffMeanNorm = 0.012;
  samples.front().nearEyeDiffMaxNorm = 0.031;
  samples.front().pupilCenterPx = QPointF(245.0, 188.0);
  samples.front().pupilMajorRadiusPx = 34.0;
  samples.front().pupilMinorRadiusPx = 26.0;
  samples.front().pupilThetaRadians = 0.10;
  samples.front().gazeModelConfidence = 0.92;
  samples.front().targetRadiusPx = 18.0;
  samples.front().targetConfidence = 0.88;
  samples[1].nearEye2dStable = false;
  samples[1].nearEyeRoiGatePassed = true;
  samples[1].leftNearEyeRoiStable = false;
  samples[1].rightNearEyeRoiStable = true;
  samples[1].rightNearEyeStableSeconds = 0.75;
  samples[1].rightNearEyeDiffMeanNorm = 0.021;
  samples[1].rightNearEyeDiffMaxNorm = 0.049;
  const etcap::ModelComparison comparison =
      etcap::fitAndSelectCalibrationModels(samples, testIntrinsics());
  require(comparison.mapT6.report.valid, "MapT6 must fit pinhole samples");
  require(comparison.quadratic.report.valid, "quadratic model must fit pinhole samples");
  require(comparison.selected == etcap::CalibrationModel::MapT6,
          "MapT6 must win the pinhole model comparison");
  require(std::isfinite(comparison.mapT6.report.validationMeanAngularErrorDeg) &&
              std::isfinite(comparison.mapT6.report.validationP95AngularErrorDeg),
          "MapT6 must report finite angular validation errors");
  require(comparison.mapT6.report.validationP95AngularErrorDeg < 0.01,
          "exact synthetic pinhole data must have near-zero angular validation error");
  QPointF mapPrediction;
  require(comparison.predict(cv::Vec3d(0.0, 0.0, 0.0), cv::Vec3d(0.15, 0.12, 1.0), 0.15, 0.12,
                             &mapPrediction),
          "selected MapT6 model must predict a live gaze point");
  require(std::hypot(mapPrediction.x() - 1110.0, mapPrediction.y() - 660.0) < 1.0,
          "MapT6 live prediction must match the synthetic scene point");
  const QString mapStatus = comparison.statusText();
  require(mapStatus.contains(QStringLiteral("MapT6")) && mapStatus.contains(QStringLiteral("二次模型")),
          "status text must report both model evaluations");
  require(mapStatus.contains(QStringLiteral("留点验证 16 折/80 对")) &&
              mapStatus.contains(QStringLiteral("最终拟合 80 对")),
          "status text must state the leave-point-out validation and final refit counts");

  QTemporaryDir directory;
  require(directory.isValid(), "temporary result directory");
  QString error;
  etcap::BinocularGazeModel binocularModel;
  binocularModel.valid = true;
  binocularModel.status = "ok";
  binocularModel.sampleCount = etcap::kCalibrationRequiredSampleCount;
  binocularModel.residualCost = 0.125;
  binocularModel.meanAngularErrorDeg = 0.75;
  binocularModel.meanPixelErrorPx = 8.25;
  binocularModel.p95PixelErrorPx = 12.50;
  binocularModel.pixelErrorSampleCount = etcap::kCalibrationRequiredSampleCount;
  binocularModel.rigSourcePath = "config/eye_fisheye_calibration.yaml";
  binocularModel.eyeCameraToScene0 = cv::Matx44d::eye();
  binocularModel.eyeCameraToScene1 = cv::Matx44d::eye();
  binocularModel.eyeCameraToScene0(0, 3) = 20.0;
  binocularModel.eyeCameraToScene1(0, 3) = -40.0;
  binocularModel.gazeCorrectionScene0 = cv::Matx33d::eye();
  binocularModel.gazeCorrectionScene1 = cv::Matx33d::eye();
  binocularModel.gazeCorrectionScene0(0, 1) = 0.01;
  binocularModel.gazeCorrectionScene1(1, 0) = -0.02;
  require(etcap::writeNinePointCalibrationResult(directory.path().toStdWString(), QStringLiteral("screen_nine"),
                                                   samples, comparison, &binocularModel, &error),
          "calibration result must serialize");
  require(QFileInfo::exists(directory.path() + QStringLiteral("/calibration_result.json")),
          "result json must exist");
  QFile json(directory.path() + QStringLiteral("/calibration_result.json"));
  require(json.open(QIODevice::ReadOnly), "result json must be readable");
  const QByteArray jsonContents = json.readAll();
  require(jsonContents.contains("\"samples_per_point\": 5") &&
              jsonContents.contains("\"validation_fold_count\": 16") &&
              jsonContents.contains("\"validation_p95_angular_error_deg\":") &&
              jsonContents.contains("\"p95_pixel_error_px\": 12.5") &&
              jsonContents.contains("\"pixel_error_sample_count\": 80"),
          "result json must persist the five-sample leave-point-out protocol");
  const QJsonObject resultJson = QJsonDocument::fromJson(jsonContents).object();
  require(resultJson.value(QStringLiteral("near_eye_roi_stability_gate")).toString() ==
                  QStringLiteral("15_frame_roi_diff_max_le_0.020") &&
              resultJson.value(QStringLiteral("near_eye_2d_stability_gate")).toString() ==
                  QStringLiteral("legacy_alias_of_near_eye_roi_stability_gate") &&
              resultJson.value(QStringLiteral("board_detection_gate")).toString() ==
                  QStringLiteral("requires_near_eye_roi_stability"),
          "result json must describe the ROI-only 0.020 stability gate");
  const QJsonObject binocularJson =
      resultJson.value(QStringLiteral("pupil_labs_binocular_3d")).toObject();
  require(binocularJson.value(QStringLiteral("valid")).toBool() &&
              binocularJson.value(QStringLiteral("sample_count")).toInt() ==
                  etcap::kCalibrationRequiredSampleCount &&
              binocularJson.value(QStringLiteral("eye0_right_camera_to_scene"))
                      .toArray()
                      .size() == 16 &&
              binocularJson.value(QStringLiteral("eye1_left_camera_to_scene"))
                      .toArray()
                      .size() == 16 &&
              binocularJson.value(QStringLiteral("eye0_right_gaze_correction_scene"))
                      .toArray()
                      .size() == 9 &&
              binocularJson.value(QStringLiteral("eye1_left_gaze_correction_scene"))
                      .toArray()
                      .size() == 9 &&
              binocularJson.value(QStringLiteral("rig_source_path")).toString() ==
                  QStringLiteral("config/eye_fisheye_calibration.yaml") &&
              binocularJson.value(QStringLiteral("rig_extrinsics_fixed")).toBool(),
          "result json must separate fixed Lite poses from calibrated gaze corrections");
  require(binocularJson.value(QStringLiteral("implementation")).toString() ==
                  QStringLiteral(
                      "pupil_labs_core_model3d_binocular_cpp_port_lite_measured_rig") &&
              binocularJson.value(QStringLiteral("source_revision")).toString() ==
                  QString::fromLatin1(etcap::kPupilLabsBinocularSourceRevision) &&
              binocularJson.value(QStringLiteral("minimum_pupil_confidence")).toDouble() == 0.6 &&
              binocularJson.value(QStringLiteral("initial_gaze_depth_mm")).toDouble() == 500.0 &&
              binocularJson.value(QStringLiteral("residual_threshold")).toDouble() == 1000.0,
          "calibration JSON must identify the exact Pupil Labs contract");
  QFile csv(directory.path() + QStringLiteral("/calibration_samples.csv"));
  require(csv.open(QIODevice::ReadOnly), "samples csv must be readable");
  const QByteArray csvContents = csv.readAll();
  require(csvContents.contains("near_eye_2d_stable") &&
              csvContents.contains("near_eye_roi_gate_passed") &&
              csvContents.contains("left_near_eye_roi_stable") &&
              csvContents.contains("right_near_eye_roi_stable") &&
              csvContents.contains("right_near_eye_diff_max_norm") &&
              csvContents.contains("gaze_model_confidence") && csvContents.contains("target_confidence"),
          "samples csv must contain gaze, ROI stability, and target telemetry");
  require(csvContents.contains("1.25") && csvContents.contains("0.92"),
          "samples csv must serialize quality telemetry values");
  const QList<QByteArray> csvLines = csvContents.split('\n');
  require(csvLines.size() >= 3, "samples csv must contain the right-only ROI fixture row");
  const QList<QByteArray> csvColumns = csvLines[0].trimmed().split(',');
  const QList<QByteArray> rightOnlyRow = csvLines[2].trimmed().split(',');
  const auto csvValue = [&](const QByteArray &name) {
    const qsizetype columnIndex = csvColumns.indexOf(name);
    require(columnIndex >= 0 && columnIndex < rightOnlyRow.size(),
            "requested ROI telemetry column must exist in the right-only fixture row");
    return rightOnlyRow[columnIndex];
  };
  require(csvValue("near_eye_roi_gate_passed") == "1" &&
              csvValue("left_near_eye_roi_stable") == "0" &&
              csvValue("right_near_eye_roi_stable") == "1" &&
              std::abs(csvValue("right_near_eye_diff_max_norm").toDouble() - 0.049) < 1e-12,
          "right-only ROI acceptance must remain explicit in the exported calibration sample");

  require(etcap::writeActiveMappingSnapshot(directory.path().toStdWString(), comparison.selected,
                                             comparison, 180, &error),
          "active mapping snapshot must serialize");
  QFile snapshot(directory.path() + QStringLiteral("/active_mapping.json"));
  require(snapshot.open(QIODevice::ReadOnly), "active mapping snapshot must be readable");
  QJsonParseError snapshotParseError;
  const QJsonDocument snapshotDocument = QJsonDocument::fromJson(snapshot.readAll(), &snapshotParseError);
  require(snapshotParseError.error == QJsonParseError::NoError && snapshotDocument.isObject(),
          "active mapping snapshot must contain valid JSON");
  const QJsonObject snapshotRoot = snapshotDocument.object();
  require(snapshotRoot.value(QStringLiteral("schema_version")).toInt() == 2,
           "active mapping snapshot schema version");
  require(snapshotRoot.value(QStringLiteral("near_eye_input_rotation_degrees")).toInt() == 180,
          "active mapping snapshot must declare the near-eye analysis coordinate transform");
  require(snapshotRoot.value(QStringLiteral("active")).toBool(),
          "selected valid model must be active in the snapshot");
  require(snapshotRoot.value(QStringLiteral("selected_model")).toString() ==
              QStringLiteral("map_t6"),
          "active mapping snapshot must identify MapT6");
  const QJsonObject mapT6 = snapshotRoot.value(QStringLiteral("map_t6")).toObject();
  require(mapT6.value(QStringLiteral("rvec_scene_eye")).toArray().size() == 3 &&
              mapT6.value(QStringLiteral("tvec_scene_eye")).toArray().size() == 3,
          "MapT6 snapshot must contain complete extrinsics");
  const QJsonObject sceneIntrinsics = mapT6.value(QStringLiteral("scene_intrinsics")).toObject();
  require(sceneIntrinsics.value(QStringLiteral("camera_matrix")).toArray().size() == 9,
          "MapT6 snapshot must contain the complete scene camera matrix");
  const QJsonObject quadratic = snapshotRoot.value(QStringLiteral("gaze_angles_quadratic")).toObject();
  require(quadratic.value(QStringLiteral("u_coefficients")).toArray().size() == 6 &&
              quadratic.value(QStringLiteral("v_coefficients")).toArray().size() == 6,
          "active mapping snapshot must preserve both quadratic coefficient arrays");

  QTemporaryDir inactiveDirectory;
  require(inactiveDirectory.isValid(), "temporary inactive mapping directory");
  const etcap::ModelComparison inactiveComparison;
  require(etcap::writeActiveMappingSnapshot(inactiveDirectory.path().toStdWString(),
                                             etcap::CalibrationModel::None, inactiveComparison, 0, &error),
          "inactive mapping snapshot must serialize");
  QFile inactiveSnapshot(inactiveDirectory.path() + QStringLiteral("/active_mapping.json"));
  require(inactiveSnapshot.open(QIODevice::ReadOnly), "inactive mapping snapshot must be readable");
  const QJsonDocument inactiveDocument = QJsonDocument::fromJson(inactiveSnapshot.readAll());
  require(inactiveDocument.isObject(), "inactive mapping snapshot must contain valid JSON");
  const QJsonObject inactiveRoot = inactiveDocument.object();
  require(!inactiveRoot.value(QStringLiteral("active")).toBool() &&
              inactiveRoot.value(QStringLiteral("selected_model")).toString() == QStringLiteral("none"),
          "inactive mapping snapshot must not claim an active predictor");

  QTemporaryDir invalidDirectory;
  require(invalidDirectory.isValid(), "temporary invalid mapping directory");
  require(etcap::writeActiveMappingSnapshot(invalidDirectory.path().toStdWString(),
                                             etcap::CalibrationModel::MapT6, inactiveComparison, 180, &error),
          "invalid requested mapping snapshot must serialize");
  QFile invalidSnapshot(invalidDirectory.path() + QStringLiteral("/active_mapping.json"));
  require(invalidSnapshot.open(QIODevice::ReadOnly), "invalid mapping snapshot must be readable");
  const QJsonDocument invalidDocument = QJsonDocument::fromJson(invalidSnapshot.readAll());
  require(invalidDocument.isObject(), "invalid mapping snapshot must contain valid JSON");
  const QJsonObject invalidRoot = invalidDocument.object();
  require(!invalidRoot.value(QStringLiteral("active")).toBool() &&
              invalidRoot.value(QStringLiteral("selected_model")).toString() == QStringLiteral("none") &&
              invalidRoot.value(QStringLiteral("requested_model")).toString() == QStringLiteral("map_t6") &&
              invalidRoot.value(QStringLiteral("status")).toString() == QStringLiteral("inactive") &&
              !invalidRoot.value(QStringLiteral("status_reason")).toString().isEmpty(),
          "invalid requested mapping snapshot must describe why it is inactive");
}

void testCalibrationMappingReports() {
  const auto samples = makePinholeSamples();
  const etcap::SceneCameraIntrinsics intrinsics = testIntrinsics();
  const etcap::ModelComparison comparison =
      etcap::fitAndSelectCalibrationModels(samples, intrinsics);
  QTemporaryDir monocularDirectory;
  require(monocularDirectory.isValid(), "temporary monocular report directory");
  QString error;
  require(etcap::writeCalibrationMappingReport(
              monocularDirectory.path().toStdWString(), comparison.selected,
              samples, comparison, {}, &error),
          "monocular calibration mapping report must render");
  const QImage monocularReport(
      monocularDirectory.path() + QLatin1Char('/') +
      QString::fromLatin1(etcap::kCalibrationMappingReportFileName));
  require(!monocularReport.isNull() &&
              monocularReport.size() == QSize(
                  etcap::kCalibrationMappingReportWidth,
                  etcap::kCalibrationMappingReportHeight),
          "calibration mapping report must be a readable image at the documented size");
  require(monocularReport.text(QStringLiteral("etcap.report_type")) ==
                  QStringLiteral("calibration_mapping_error") &&
              monocularReport.text(QStringLiteral("etcap.model")) ==
                  QStringLiteral("map_t6") &&
              monocularReport.text(QStringLiteral("etcap.sample_count")) ==
                  QString::number(etcap::kCalibrationRequiredSampleCount),
          "monocular report must identify its model and plotted sample count");

  // The synthetic 4×4 fixture has a marker at each of these plotted centers.
  // Look only on the left stroke, away from the green point-number labels.
  int targetNumber = 0;
  for (const int y : {417, 466, 516, 565}) {
    for (const int x : {466, 525, 585, 644}) {
      ++targetNumber;
      int greenPixels = 0;
      for (int dy = -6; dy <= 6; ++dy) {
        for (int dx = -11; dx <= -6; ++dx) {
          const QColor pixel = monocularReport.pixelColor(x + dx, y + dy);
          if (pixel.green() > 100 && pixel.green() - pixel.red() > 50 &&
              pixel.green() - pixel.blue() > 40) {
            ++greenPixels;
          }
        }
      }
      if (greenPixels < 6) {
        std::cerr << "Missing green target ring for point " << targetNumber << '\n';
      }
      require(greenPixels >= 6, "the PNG must draw a green ring at each of the 16 targets");
    }
  }

  std::vector<etcap::BinocularCalibrationSample> geometrySamples;
  geometrySamples.reserve(samples.size());
  const cv::Vec3d eye0Center(-32.5, 0.0, 0.0);
  const cv::Vec3d eye1Center(32.5, 0.0, 0.0);
  for (std::size_t index = 0; index < samples.size(); ++index) {
    cv::Vec3d sceneRay;
    require(etcap::scenePixelToUnitRay(samples[index].targetPx, intrinsics,
                                       &sceneRay),
            "geometry report target must convert to a scene ray");
    const cv::Vec3d target = sceneRay * 1200.0;
    etcap::BinocularCalibrationSample binocularSample;
    binocularSample.sceneRay = sceneRay;
    binocularSample.eye0.valid = true;
    binocularSample.eye0.eyeId = 0;
    binocularSample.eye0.sequence = static_cast<std::int64_t>(index * 2);
    binocularSample.eye0.timestampSeconds = static_cast<double>(index) / 120.0;
    binocularSample.eye0.confidence = 1.0;
    binocularSample.eye0.sphereCenter = eye0Center;
    binocularSample.eye0.circleNormal =
        (target - eye0Center) / cv::norm(target - eye0Center);
    binocularSample.eye1.valid = true;
    binocularSample.eye1.eyeId = 1;
    binocularSample.eye1.sequence = static_cast<std::int64_t>(index * 2 + 1);
    binocularSample.eye1.timestampSeconds = binocularSample.eye0.timestampSeconds;
    binocularSample.eye1.confidence = 1.0;
    binocularSample.eye1.sphereCenter = eye1Center;
    binocularSample.eye1.circleNormal =
        (target - eye1Center) / cv::norm(target - eye1Center);
    geometrySamples.push_back(binocularSample);
  }
  etcap::BinocularGazeModel geometryModel;
  geometryModel.valid = true;
  geometryModel.status = "ok";
  geometryModel.sampleCount = static_cast<int>(geometrySamples.size());
  geometryModel.residualCost = 0.125;
  geometryModel.meanAngularErrorDeg = 0.25;
  geometryModel.meanPixelErrorPx = 1.25;
  geometryModel.p95PixelErrorPx = 2.50;
  etcap::CalibrationMappingReportContext geometryContext;
  geometryContext.binocularSamples = &geometrySamples;
  geometryContext.binocularModel = &geometryModel;
  geometryContext.sceneIntrinsics = &intrinsics;
  QTemporaryDir geometryDirectory;
  require(geometryDirectory.isValid() &&
              etcap::writeCalibrationMappingReport(
                  geometryDirectory.path().toStdWString(), comparison.selected,
                  samples, comparison, geometryContext, &error),
          "Pupil Labs geometry mapping report must render");
  const QImage geometryReport(
      geometryDirectory.path() + QLatin1Char('/') +
      QString::fromLatin1(etcap::kCalibrationMappingReportFileName));
  require(!geometryReport.isNull() &&
              geometryReport.text(QStringLiteral("etcap.model")) ==
                  QStringLiteral("pupil_labs_binocular_3d"),
          "geometry report must identify the active primary mapping model");
  etcap::ActiveMappingSnapshotContext geometrySnapshotContext;
  geometrySnapshotContext.kind =
      etcap::ActiveMappingSnapshotKind::PupilLabsGeometry;
  geometrySnapshotContext.binocularModel = &geometryModel;
  geometrySnapshotContext.sceneIntrinsics = &intrinsics;
  geometrySnapshotContext.rightNearEyeInputRotationDegrees = 180;
  require(etcap::writeActiveMappingSnapshot(
              geometryDirectory.path().toStdWString(), comparison.selected,
              comparison, 0, geometrySnapshotContext, &error),
          "Pupil Labs geometry snapshot must serialize");
  QFile geometrySnapshot(
      geometryDirectory.path() + QStringLiteral("/active_mapping.json"));
  require(geometrySnapshot.open(QIODevice::ReadOnly),
          "Pupil Labs geometry snapshot must be readable");
  const QJsonObject geometrySnapshotRoot =
      QJsonDocument::fromJson(geometrySnapshot.readAll()).object();
  require(geometrySnapshotRoot.value(QStringLiteral("schema_version")).toInt() == 3 &&
              geometrySnapshotRoot.value(QStringLiteral("active")).toBool() &&
              geometrySnapshotRoot.value(QStringLiteral("selected_model")).toString() ==
                  QStringLiteral("pupil_labs_binocular_3d") &&
              geometrySnapshotRoot.value(QStringLiteral("right_near_eye_input_rotation_degrees"))
                      .toInt() == 180 &&
              geometrySnapshotRoot.value(QStringLiteral("pupil_labs_binocular_3d"))
                      .toObject()
                      .value(QStringLiteral("valid"))
                      .toBool() &&
              geometrySnapshotRoot.value(QStringLiteral("scene_intrinsics"))
                      .toObject()
                      .value(QStringLiteral("camera_matrix"))
                      .toArray()
                      .size() == 9,
          "geometry snapshot must preserve the active binocular model and intrinsics");

  const auto cyclopeanTargets = makeQuadraticSamples();
  const auto cyclopeanSamples =
      makeCyclopeanQuadraticSamples(cyclopeanTargets);
  const etcap::CyclopeanQuadraticModel cyclopeanModel =
      etcap::fitCyclopeanQuadraticModel(cyclopeanTargets, cyclopeanSamples,
                                        intrinsics, cyclopeanTestRig());
  etcap::CalibrationMappingReportContext cyclopeanContext;
  cyclopeanContext.binocularSamples = &cyclopeanSamples;
  cyclopeanContext.cyclopeanModel = &cyclopeanModel;
  cyclopeanContext.sceneIntrinsics = &intrinsics;
  QTemporaryDir cyclopeanDirectory;
  require(cyclopeanDirectory.isValid() &&
              etcap::writeCalibrationMappingReport(
                  cyclopeanDirectory.path().toStdWString(),
                  etcap::CalibrationModel::None, cyclopeanTargets,
                  etcap::ModelComparison{}, cyclopeanContext, &error),
          "cyclopean quadratic mapping report must render");
  const QImage cyclopeanReport(
      cyclopeanDirectory.path() + QLatin1Char('/') +
      QString::fromLatin1(etcap::kCalibrationMappingReportFileName));
  require(!cyclopeanReport.isNull() &&
              cyclopeanReport.text(QStringLiteral("etcap.model")) ==
                  QStringLiteral("cyclopean_quadratic"),
          "cyclopean report must identify the active fused mapping model");
  etcap::ActiveMappingSnapshotContext cyclopeanSnapshotContext;
  cyclopeanSnapshotContext.kind =
      etcap::ActiveMappingSnapshotKind::CyclopeanQuadratic;
  cyclopeanSnapshotContext.cyclopeanModel = &cyclopeanModel;
  cyclopeanSnapshotContext.sceneIntrinsics = &intrinsics;
  require(etcap::writeActiveMappingSnapshot(
              cyclopeanDirectory.path().toStdWString(),
              etcap::CalibrationModel::None, etcap::ModelComparison{}, 180,
              cyclopeanSnapshotContext, &error),
          "cyclopean quadratic snapshot must serialize");
  QFile cyclopeanSnapshot(
      cyclopeanDirectory.path() + QStringLiteral("/active_mapping.json"));
  require(cyclopeanSnapshot.open(QIODevice::ReadOnly),
          "cyclopean quadratic snapshot must be readable");
  const QJsonObject cyclopeanSnapshotRoot =
      QJsonDocument::fromJson(cyclopeanSnapshot.readAll()).object();
  const QJsonObject serializedCyclopean =
      cyclopeanSnapshotRoot.value(QStringLiteral("cyclopean_quadratic"))
          .toObject();
  require(cyclopeanSnapshotRoot.value(QStringLiteral("active")).toBool() &&
              cyclopeanSnapshotRoot.value(QStringLiteral("selected_model")).toString() ==
                  QStringLiteral("cyclopean_quadratic") &&
              serializedCyclopean.value(QStringLiteral("valid")).toBool() &&
              serializedCyclopean.value(QStringLiteral("rig"))
                      .toObject()
                      .value(QStringLiteral("eye0_right_camera_to_scene"))
                      .toArray()
                      .size() == 16 &&
              serializedCyclopean.value(QStringLiteral("mapping"))
                      .toObject()
                      .value(QStringLiteral("u_coefficients"))
                      .toArray()
                      .size() == 6,
          "cyclopean snapshot must preserve the fused predictor and rig geometry");

  QTemporaryDir emptyDirectory;
  const std::vector<etcap::NinePointSample> emptySamples;
  require(emptyDirectory.isValid() &&
              !etcap::writeCalibrationMappingReport(
                  emptyDirectory.path().toStdWString(), comparison.selected,
                  emptySamples, comparison, {}, &error) &&
              !error.isEmpty(),
          "empty calibration input must fail report generation cleanly");
}

void testQuadraticSelectionAndFallback() {
  const auto samples = makeQuadraticSamples();
  const etcap::ModelComparison comparison =
      etcap::fitAndSelectCalibrationModels(samples, testIntrinsics());
  require(comparison.mapT6.report.valid, "MapT6 must still produce a candidate");
  require(comparison.quadratic.report.valid, "quadratic model must fit synthetic quadratic samples");
  require(comparison.selected == etcap::CalibrationModel::GazeAnglesQuadratic,
          "quadratic model must win quadratic samples");
  QPointF quadraticPrediction;
  require(comparison.predict(cv::Vec3d(0.0, 0.0, 0.0), cv::Vec3d(0.25, 0.20, 1.0), 0.25, 0.20,
                             &quadraticPrediction),
          "selected quadratic model must predict a live gaze point");
  require(std::hypot(quadraticPrediction.x() - 1170.75, quadraticPrediction.y() - 463.3) < 1.0,
          "quadratic live prediction must match the synthetic scene point");
  etcap::ModelComparison forcedMapSelection = comparison;
  forcedMapSelection.selected = etcap::CalibrationModel::MapT6;
  forcedMapSelection.mapT6.report.valid = false;
  QPointF unavailableAutoPrediction;
  require(!forcedMapSelection.predict(cv::Vec3d(0.0, 0.0, 0.0), cv::Vec3d(0.25, 0.20, 1.0),
                                      0.25, 0.20, &unavailableAutoPrediction),
          "the forced unavailable auto-selected MapT6 model must not predict");
  QPointF explicitlyRequestedQuadraticPrediction;
  require(forcedMapSelection.predict(etcap::CalibrationModel::GazeAnglesQuadratic,
                                     cv::Vec3d(0.0, 0.0, 0.0), cv::Vec3d(0.25, 0.20, 1.0),
                                     0.25, 0.20, &explicitlyRequestedQuadraticPrediction),
          "an explicitly requested valid quadratic model must bypass the unavailable auto-selected MapT6 model");
  require(std::hypot(explicitlyRequestedQuadraticPrediction.x() - 1170.75,
                     explicitlyRequestedQuadraticPrediction.y() - 463.3) < 1.0,
          "explicitly requested quadratic prediction must match the synthetic scene point");
  require(comparison.statusText().contains(QStringLiteral("注视角二次模型")),
          "status text must name the selected quadratic model");

  auto withoutNormals = samples;
  for (etcap::NinePointSample &sample : withoutNormals) {
    sample.circleNormalEye = cv::Vec3d(0.0, 0.0, 0.0);
  }
  const etcap::ModelComparison fallback =
      etcap::fitAndSelectCalibrationModels(withoutNormals, testIntrinsics());
  require(!fallback.mapT6.report.valid, "MapT6 must reject missing normals");
  require(fallback.quadratic.report.valid, "quadratic model must remain usable without normals");
  require(fallback.selected == etcap::CalibrationModel::GazeAnglesQuadratic,
          "quadratic must be selected as fallback");
  QPointF invalidMapPrediction;
  require(!fallback.mapT6.predict(cv::Vec3d(0.0, 0.0, 0.0), cv::Vec3d(0.0, 0.0, 0.0),
                                   &invalidMapPrediction),
          "MapT6 prediction must reject an invalid gaze normal");
}

void testQuadraticRejectsZeroVarianceGaze() {
  auto samples = makeQuadraticSamples();
  for (etcap::NinePointSample &sample : samples) {
    sample.phiRadians = 0.10;
    sample.thetaRadians = -0.10;
  }
  const etcap::ModelComparison comparison =
      etcap::fitAndSelectCalibrationModels(samples, testIntrinsics());
  require(!comparison.quadratic.report.valid,
          "quadratic model must reject calibration data with zero gaze-angle variance");
}

void testCyclopeanObservationUsesSceneCenterAndNormalAverage() {
  etcap::BinocularRigExtrinsics rig;
  rig.valid = true;
  rig.eyeCameraToScene[0] = cv::Matx44d(
      0.0, 0.0, 1.0, 10.0,
      0.0, 1.0, 0.0, 0.0,
      -1.0, 0.0, 0.0, 0.0,
      0.0, 0.0, 0.0, 1.0);
  rig.eyeCameraToScene[1](0, 3) = -10.0;

  cv::Vec3d expectedNormal(0.3, 0.4, std::sqrt(0.75));
  expectedNormal /= cv::norm(expectedNormal);
  etcap::BinocularEyeObservation rightEye;
  rightEye.valid = true;
  rightEye.eyeId = 0;
  rightEye.sphereCenter = cv::Vec3d(1.0, 2.0, 3.0);
  rightEye.circleNormal =
      cv::Vec3d(-expectedNormal[2], expectedNormal[1], expectedNormal[0]);
  rightEye.confidence = 0.8;
  rightEye.timestampSeconds = 4.0;
  etcap::BinocularEyeObservation leftEye;
  leftEye.valid = true;
  leftEye.eyeId = 1;
  leftEye.sphereCenter = cv::Vec3d(5.0, 6.0, 7.0);
  leftEye.circleNormal = expectedNormal * 3.0;
  leftEye.confidence = 1.0;
  leftEye.timestampSeconds = 4.02;

  etcap::CyclopeanObservation fused;
  require(etcap::makeCyclopeanObservation(rig, rightEye, leftEye, &fused) &&
              fused.valid,
          "valid binocular geometry must produce a Cyclopean observation");
  require(cv::norm(fused.centerScene - cv::Vec3d(4.0, 4.0, 3.0)) < 1e-12,
          "Cyclopean center must average both transformed eye centers");
  require(cv::norm(fused.gazeNormalScene - expectedNormal) < 1e-12,
          "Cyclopean direction must normalize each transformed normal before averaging");
  require(std::abs(fused.phiRadians -
                   std::atan2(expectedNormal[2], expectedNormal[0])) < 1e-12 &&
              std::abs(fused.thetaRadians - std::acos(expectedNormal[1])) < 1e-12,
          "Cyclopean angles must follow the pye3d spherical convention");
}

void testCyclopeanQuadraticFitsAndPredictsFusedNormal() {
  const auto targets = makeQuadraticSamples();
  const auto binocularSamples = makeCyclopeanQuadraticSamples(targets);
  const etcap::CyclopeanQuadraticModel model =
      etcap::fitCyclopeanQuadraticModel(targets, binocularSamples,
                                        testIntrinsics(), cyclopeanTestRig());
  require(model.valid && model.eyes[0].report.valid &&
              model.eyes[1].report.valid && model.mapping.report.valid,
          "right, left, and fused six-term models must all fit");
  require(model.eyes[0].report.trainingCount ==
              etcap::kCalibrationRequiredSampleCount &&
              model.eyes[1].report.trainingCount ==
              etcap::kCalibrationRequiredSampleCount &&
              model.mapping.report.trainingCount ==
              etcap::kCalibrationRequiredSampleCount &&
              model.mapping.report.validationFoldCount == etcap::kCalibrationPointCount &&
              model.mapping.report.validationP95AngularErrorDeg < 1e-5,
          "all three models must use the same synchronized samples");

  const double phi = 0.125;
  const double sourceTheta = -0.08;
  etcap::BinocularEyeObservation rightEye = binocularSamples.front().eye0;
  etcap::BinocularEyeObservation leftEye = binocularSamples.front().eye1;
  rightEye.circleNormal = pye3dNormal(phi, 1.2 + sourceTheta) * 2.0;
  leftEye.circleNormal = pye3dNormal(phi, 1.2 + sourceTheta) * 0.5;
  rightEye.phiRadians = phi;
  rightEye.thetaRadians = 1.2 + sourceTheta;
  leftEye.phiRadians = phi;
  leftEye.thetaRadians = 1.2 + sourceTheta;
  rightEye.timestampSeconds = 20.0;
  leftEye.timestampSeconds = 20.02;
  const etcap::CyclopeanQuadraticLivePrediction prediction =
      etcap::predictCyclopeanQuadraticLive(model, rightEye, leftEye, 0.100);
  const QPointF expected = quadraticTarget(phi, sourceTheta);
  require(prediction.eyeValid[0] && prediction.eyeValid[1] && prediction.valid &&
              std::hypot(prediction.eyePoints[0].x() - expected.x(),
                         prediction.eyePoints[0].y() - expected.y()) < 1e-5 &&
              std::hypot(prediction.eyePoints[1].x() - expected.x(),
                         prediction.eyePoints[1].y() - expected.y()) < 1e-5 &&
              std::hypot(prediction.point.x() - expected.x(),
                         prediction.point.y() - expected.y()) < 1e-5,
          "live mapping must expose independent right, left, and fused points");

  leftEye.timestampSeconds = 20.2;
  const etcap::CyclopeanQuadraticLivePrediction unsynchronized =
      etcap::predictCyclopeanQuadraticLive(model, rightEye, leftEye, 0.100);
  require(unsynchronized.eyeValid[0] && unsynchronized.eyeValid[1] &&
              !unsynchronized.valid,
          "separated eyes must remain visible without a fused point");

  rightEye.valid = false;
  leftEye.timestampSeconds = 20.02;
  const etcap::CyclopeanQuadraticLivePrediction rightInvalid =
      etcap::predictCyclopeanQuadraticLive(model, rightEye, leftEye, 0.100);
  require(!rightInvalid.eyeValid[0] && rightInvalid.eyeValid[1] &&
              !rightInvalid.valid,
          "an invalid right eye must not hide the independently mapped left point");
}

void testFiveSamplesUseLeaveOneCalibrationPointOutValidation() {
  const auto samples = makePinholeSamples();
  const etcap::ModelComparison comparison =
      etcap::fitAndSelectCalibrationModels(samples, testIntrinsics());
  require(comparison.mapT6.report.validationFoldCount == etcap::kCalibrationPointCount,
          "MapT6 must validate one held-out calibration point in every fold");
  require(comparison.mapT6.report.validationCount == etcap::kCalibrationRequiredSampleCount,
          "MapT6 validation must include all five held-out samples from all points");
  require(comparison.mapT6.report.trainingCount == etcap::kCalibrationRequiredSampleCount,
          "the live MapT6 model must be refit using all five-per-point samples");
  require(comparison.quadratic.report.validationFoldCount == etcap::kCalibrationPointCount,
          "quadratic validation must use the same held-point folds");
  require(comparison.quadratic.report.validationCount == etcap::kCalibrationRequiredSampleCount,
          "quadratic validation must include all five held-out samples from all nine points");
  require(comparison.quadratic.report.trainingCount == etcap::kCalibrationRequiredSampleCount,
          "the live quadratic model must be refit using all five-per-point samples");
}

void testCalibrationSampleSetRequiresFiveUniqueSamplesAtEveryPoint() {
  auto samples = makePinholeSamples();
  QString error;
  require(etcap::hasCompleteCalibrationSampleSet(samples, &error),
          "nine points with sample indices one through five must be complete");

  samples.pop_back();
  require(!etcap::hasCompleteCalibrationSampleSet(samples, &error),
          "a 44-sample calibration set must not enter model training");

  samples = makePinholeSamples();
  samples.back().sampleIndex = 4;
  require(!etcap::hasCompleteCalibrationSampleSet(samples, &error),
          "duplicate sample indices must not satisfy the 45-sample contract");
}

void testScenePixelToUnitRayUsesUndistortedIntrinsics() {
  cv::Vec3d ray;
  require(etcap::scenePixelToUnitRay(QPointF(1060.0, 340.0), testIntrinsics(), &ray),
          "scene pixel must convert to a unit camera ray");
  cv::Vec3d expected(0.1, -0.2, 1.0);
  expected /= cv::norm(expected);
  require(cv::norm(ray - expected) < 1e-12,
          "scene unit ray must follow the calibrated pinhole coordinates");
}

void testLiteCalibrationRequiresItsFixedRecordingMapping() {
  require(etcap::hasRequiredCalibrationMapping(
              false, etcap::CalibrationModel::MapT6, false),
          "monocular calibration must accept its selected mapping");
  require(!etcap::hasRequiredCalibrationMapping(
              false, etcap::CalibrationModel::None, true),
          "monocular calibration must reject a missing selected mapping");
  require(etcap::hasRequiredCalibrationMapping(
              true, etcap::CalibrationModel::None, true),
          "binocular Lite calibration must accept the fixed cyclopean mapping");
  require(!etcap::hasRequiredCalibrationMapping(
              true, etcap::CalibrationModel::MapT6, false),
          "a diagnostic geometry fit must not complete binocular Lite calibration");
}


void testCxCy2UvQuadraticModelAndJson() {
  // Ground truth: u = 120 + 2.5*cx - 0.8*cy + 0.004*cx^2 - 0.002*cy^2 (no cx*cy term)
  //               v = 80  - 0.6*cx + 1.9*cy - 0.001*cx^2 + 0.003*cy^2
  const std::array<double, 5> trueU = {120.0, 2.5, -0.8, 0.004, -0.002};
  const std::array<double, 5> trueV = {80.0, -0.6, 1.9, -0.001, 0.003};
  auto evalTrue = [&](double cx, double cy) {
    return QPointF(
        trueU[0] + trueU[1] * cx + trueU[2] * cy + trueU[3] * cx * cx + trueU[4] * cy * cy,
        trueV[0] + trueV[1] * cx + trueV[2] * cy + trueV[3] * cx * cx + trueV[4] * cy * cy);
  };

  // Fewer than 5 detected points must fail cleanly.
  std::vector<etcap::CxCyCalibrationPoint> tooFew;
  for (int i = 0; i < 4; ++i) {
    const double cx = 200.0 + i * 40.0;
    const double cy = 180.0 + i * 25.0;
    const QPointF uv = evalTrue(cx, cy);
    tooFew.push_back({i + 1, cx, cy, uv.x(), uv.y()});
  }
  const etcap::CxCy2UvQuadraticModel failModel = etcap::fitCxCy2UvQuadraticModel(tooFew);
  require(!failModel.valid, "cxcy2uv_quadratic must reject fewer than 5 detected points");

  // 9 distinct points should recover exact coefficients via OLS (SVD) with near-zero error.
  std::vector<etcap::NinePointSample> samples;
  const std::array<std::pair<double, double>, 9> grid = {{
      {180.0, 150.0}, {320.0, 145.0}, {460.0, 155.0},
      {175.0, 240.0}, {320.0, 240.0}, {465.0, 245.0},
      {185.0, 330.0}, {325.0, 335.0}, {455.0, 325.0},
  }};
  for (int i = 0; i < 9; ++i) {
    const double cx = grid[static_cast<std::size_t>(i)].first;
    const double cy = grid[static_cast<std::size_t>(i)].second;
    const QPointF uv = evalTrue(cx, cy);
    etcap::NinePointSample s;
    s.pointIndex = i + 1;
    s.sampleIndex = 1;
    s.targetPx = uv;
    s.leftPupilValid = true;
    s.pupilCenterPx = QPointF(cx, cy);
    s.rightPupilValid = true;
    s.rightPupilCenterPx = QPointF(cx + 12.0, cy - 8.0);
    samples.push_back(s);
  }
  const etcap::BinocularCxCy2UvModel bino = etcap::fitBinocularCxCy2UvModel(samples, true);
  require(bino.leftEye.valid && bino.rightEye.valid,
          "cxcy2uv_quadratic must fit both eyes independently");
  for (int k = 0; k < 5; ++k) {
    require(std::abs(bino.leftEye.uCoefficients[static_cast<std::size_t>(k)] -
                     trueU[static_cast<std::size_t>(k)]) < 1e-6,
            "cxcy2uv_quadratic U coefficient mismatch");
    require(std::abs(bino.leftEye.vCoefficients[static_cast<std::size_t>(k)] -
                     trueV[static_cast<std::size_t>(k)]) < 1e-6,
            "cxcy2uv_quadratic V coefficient mismatch");
  }
  QPointF pred;
  require(bino.predictLive(true, 260.0, 210.0, true, 272.0, 202.0, &pred),
          "binocular cxcy2uv live prediction must succeed");
  const QPointF expected = evalTrue(260.0, 210.0);
  require(std::hypot(pred.x() - expected.x(), pred.y() - expected.y()) < 1e-4,
          "binocular cxcy2uv prediction must match ground truth");
  // Single-eye fallback when right eye blinks
  QPointF leftOnly;
  require(bino.predictLive(true, 260.0, 210.0, false, 0.0, 0.0, &leftOnly),
          "cxcy2uv must fall back cleanly to single valid eye");
  require(std::hypot(leftOnly.x() - expected.x(), leftOnly.y() - expected.y()) < 1e-4,
          "single-eye cxcy2uv fallback prediction mismatch");

  QTemporaryDir tempDir;
  QString err;
  require(etcap::writeCxCy2UvMappingJson(
              std::filesystem::path(tempDir.path().toStdWString()),
              bino, true, 1920, 1080, &err),
          "writeCxCy2UvMappingJson must succeed");
  QFile jsonFile(tempDir.filePath(QStringLiteral("cxcy2uv_mapping.json")));
  require(jsonFile.open(QIODevice::ReadOnly), "cxcy2uv_mapping.json must exist");
  const QJsonObject obj = QJsonDocument::fromJson(jsonFile.readAll()).object();
  require(obj.value(QStringLiteral("model")).toString() == QStringLiteral("cxcy2uv_quadratic") &&
              obj.value(QStringLiteral("features")).toArray().size() == 5,
          "cxcy2uv_mapping.json metadata mismatch");
}

} // namespace

int main(int argc, char **argv) {
  QGuiApplication app(argc, argv);
  testMapT6SelectionAndSerialization();
  testCalibrationMappingReports();
  testQuadraticSelectionAndFallback();
  testQuadraticRejectsZeroVarianceGaze();
  testCyclopeanObservationUsesSceneCenterAndNormalAverage();
  testCyclopeanQuadraticFitsAndPredictsFusedNormal();
  testFiveSamplesUseLeaveOneCalibrationPointOutValidation();
  testCalibrationSampleSetRequiresFiveUniqueSamplesAtEveryPoint();
  testScenePixelToUnitRayUsesUndistortedIntrinsics();
  testLiteCalibrationRequiresItsFixedRecordingMapping();
  testCxCy2UvQuadraticModelAndJson();
  std::cout << "calibration model tests passed\n";
  return 0;
}
