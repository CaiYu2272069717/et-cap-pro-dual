#include "binocular_gaze.h"

#include <cmath>
#include <filesystem>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void require(bool condition, const std::string &message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

void requireNear(double actual, double expected, double tolerance, const std::string &message) {
  if (!std::isfinite(actual) || std::abs(actual - expected) > tolerance) {
    throw std::runtime_error(message + " actual=" + std::to_string(actual) +
                             " expected=" + std::to_string(expected));
  }
}

void requireVecNear(const cv::Vec3d &actual, const cv::Vec3d &expected, double tolerance,
                    const std::string &message) {
  if (cv::norm(actual - expected) > tolerance) {
    throw std::runtime_error(message + " norm difference=" +
                             std::to_string(cv::norm(actual - expected)));
  }
}

cv::Vec3d normalize(const cv::Vec3d &value) {
  const double length = cv::norm(value);
  require(std::isfinite(length) && length > 1e-12, "test vector must be normalizable");
  return value * (1.0 / length);
}

etcap::BinocularEyeObservation observation(int eyeId, std::int64_t sequence, double timestamp,
                                           double confidence) {
  etcap::BinocularEyeObservation value;
  value.valid = true;
  value.eyeId = eyeId;
  value.sequence = sequence;
  value.timestampSeconds = timestamp;
  value.confidence = confidence;
  value.sphereCenter = cv::Vec3d(0.0, 0.0, 35.0);
  value.circleNormal = cv::Vec3d(0.0, 0.0, 1.0);
  return value;
}

template <int Rows, int Columns>
void requireMatNear(const cv::Matx<double, Rows, Columns> &actual,
                    const cv::Matx<double, Rows, Columns> &expected, double tolerance,
                    const std::string &message) {
  if (cv::norm(cv::Mat(actual), cv::Mat(expected)) > tolerance) {
    throw std::runtime_error(message + " norm difference=" +
                             std::to_string(cv::norm(cv::Mat(actual), cv::Mat(expected))));
  }
}

cv::Vec3d poseTranslation(const cv::Matx44d &pose) {
  return cv::Vec3d(pose(0, 3), pose(1, 3), pose(2, 3));
}

cv::Matx33d poseRotation(const cv::Matx44d &pose) {
  cv::Matx33d rotation;
  for (int row = 0; row < 3; ++row) {
    for (int column = 0; column < 3; ++column) {
      rotation(row, column) = pose(row, column);
    }
  }
  return rotation;
}

void testPupilLabsSourceContractIsPinned() {
  require(std::string(etcap::kPupilLabsBinocularSourceRevision) ==
              "7a3cd9e8d2e54ac123ab0ed292d741732db899a2",
          "the C++ port must identify the audited Pupil Labs revision");
  requireNear(etcap::kPupilLabsMinimumPupilConfidence, 0.6, 0.0,
              "Pupil Labs confidence threshold");
  requireNear(etcap::kPupilLabsReferenceInitialFramePeriodSeconds, 1.0 / 120.0, 0.0,
              "Pupil Labs reference initial frame period");
  requireNear(etcap::kPupilLabsInitialFramePeriodSeconds, 1.0 / 30.0, 0.0,
              "Lite 30 FPS initial frame period");
  requireNear(etcap::kPupilLabsFramePeriodSmoothingFactor, 1.0 / 50.0, 0.0,
              "Pupil Labs frame-period smoothing");
  require(etcap::kPupilLabsSampleCutoff == 10,
          "Pupil Labs unmatched queue cutoff");
}

void testLoadsMeasuredLiteRigExtrinsics() {
  const std::filesystem::path path =
      std::filesystem::path(ETCAP_SOURCE_DIR) / "config" / "eye_fisheye_calibration.yaml";
  etcap::BinocularRigExtrinsics rig;
  std::string error;
  require(etcap::loadLiteBinocularRigExtrinsics(path, &rig, &error), error);
  require(rig.valid, "measured Lite rig must be valid");
  require(rig.sourcePath == path.string(), "measured Lite rig keeps its source path");

  requireVecNear(poseTranslation(rig.eyeCameraToScene[0]),
                 cv::Vec3d(31.7, 21.21, -14.089), 1e-12,
                 "Pupil eye 0 is the measured right camera");
  requireVecNear(poseTranslation(rig.eyeCameraToScene[1]),
                 cv::Vec3d(-31.7, 21.21, -14.089), 1e-12,
                 "Pupil eye 1 is the measured left camera");

  const double diagonal = std::sqrt(0.5);
  const cv::Matx33d expectedRotation(-1.0, 0.0, 0.0,
                                    0.0, diagonal, -diagonal,
                                    0.0, -diagonal, -diagonal);
  for (std::size_t eyeId = 0; eyeId < rig.eyeCameraToScene.size(); ++eyeId) {
    const cv::Matx33d rotation = poseRotation(rig.eyeCameraToScene[eyeId]);
    require(cv::norm(cv::Mat(rotation - expectedRotation)) <= 1e-12,
            "processed Lite eye-camera rotation matches the measured orientation");
    requireNear(cv::determinant(cv::Mat(rotation)), 1.0, 1e-12,
                "eye-camera rotation is proper");
  }
}

void testMatcherReusesNewerDatumForRealtimeSupersampling() {
  etcap::RealtimeBinocularMatcher matcher;
  require(matcher.push(observation(0, 10, 1.000, 0.9)).empty(), "eye 0 waits");
  const auto first = matcher.push(observation(1, 20, 1.001, 0.9));
  require(first.size() == 1 && first[0].observations.size() == 2,
          "first close pair must map binocularly");
  const auto second = matcher.push(observation(0, 11, 1.002, 0.9));
  require(second.size() == 1 && second[0].observations.size() == 2,
          "the newer retained eye-1 datum must be reused");
  require(second[0].observations[1].sequence == 20,
          "Pupil Labs realtime matching intentionally supersamples retained data");
}

void testMatcherReusesNewerEye0DatumForRealtimeSupersampling() {
  etcap::RealtimeBinocularMatcher matcher;
  require(matcher.push(observation(1, 20, 1.000, 0.9)).empty(), "eye 1 waits");
  const auto first = matcher.push(observation(0, 10, 1.001, 0.9));
  require(first.size() == 1 && first[0].observations.size() == 2,
          "first reverse-order close pair must map binocularly");
  const auto second = matcher.push(observation(1, 21, 1.002, 0.9));
  require(second.size() == 1 && second[0].observations.size() == 2,
          "the newer retained eye-0 datum must be reused");
  require(second[0].observations[0].sequence == 10,
          "Pupil Labs realtime supersampling must be symmetric across the eyes");
}

void testMatcherPairsHighConfidenceSamplesWithinTwoFramePeriods() {
  etcap::RealtimeBinocularMatcher matcher;
  require(matcher.push(observation(0, 1, 1.000, 0.9)).empty(), "first eye waits");
  const auto matches = matcher.push(observation(1, 2, 1.006, 0.8));
  require(matches.size() == 1 && matches[0].observations.size() == 2,
          "close high-confidence observations pair");
  requireNear(matches[0].timestampSeconds, 1.003, 1e-12, "pair timestamp is mean");
  requireNear(matches[0].confidence, 0.85, 1e-12, "pair confidence is mean");
}

void testMatcherMapsLowConfidenceFrontMonocularly() {
  etcap::RealtimeBinocularMatcher matcher;
  const auto matches = matcher.push(observation(0, 1, 2.0, 0.59));
  require(matches.size() == 1 && matches[0].observations.size() == 1,
          "confidence below 0.6 maps monocularly");
}

void testLiteMatcherPairsIndependent30FpsCamerasAtStartup() {
  etcap::RealtimeBinocularMatcher matcher;
  require(matcher.push(observation(0, 1, 1.000, 0.9)).empty(), "first 30 FPS eye waits");
  const auto matches = matcher.push(observation(1, 2, 1.050, 0.9));
  require(matches.size() == 1 && matches[0].observations.size() == 2,
          "Lite startup must pair a 50 ms camera phase offset inside two 30 FPS periods");
}

void testMatcherPreservesPerFrameCalibrationMetadata() {
  etcap::RealtimeBinocularMatcher matcher;
  auto right = observation(0, 10, 2.000, 0.91);
  right.modelConfidence = 0.81;
  right.phiRadians = 0.11;
  right.thetaRadians = -0.12;
  auto left = observation(1, 20, 2.040, 0.92);
  left.modelConfidence = 0.82;
  left.phiRadians = 0.21;
  left.thetaRadians = -0.22;
  require(matcher.push(right).empty(), "right calibration datum waits");
  const auto matches = matcher.push(left);
  require(matches.size() == 1 && matches[0].observations.size() == 2,
          "calibration metadata test requires a binocular pair");
  requireNear(matches[0].observations[1].modelConfidence, 0.82, 0.0,
              "matched left model confidence stays frame-aligned");
  requireNear(matches[0].observations[1].phiRadians, 0.21, 0.0,
              "matched left phi stays frame-aligned");
  requireNear(matches[0].observations[1].thetaRadians, -0.22, 0.0,
              "matched left theta stays frame-aligned");
}

void testMatcherTreatsMinimumConfidenceAsHighConfidence() {
  etcap::RealtimeBinocularMatcher matcher;
  require(matcher.push(observation(0, 1, 2.000, 0.6)).empty(),
          "confidence exactly 0.6 must wait for the other eye");
  const auto matches = matcher.push(observation(1, 2, 2.001, 0.6));
  require(matches.size() == 1 && matches[0].observations.size() == 2,
          "confidence exactly 0.6 must use the binocular path");
}

void testMatcherReleasesOnlyAfterQueueExceedsSampleCutoff() {
  etcap::RealtimeBinocularMatcher matcher;
  for (std::int64_t sequence = 1;
       sequence <= static_cast<std::int64_t>(etcap::kPupilLabsSampleCutoff); ++sequence) {
    require(matcher.push(observation(0, sequence, 3.0 + sequence * 0.01, 0.9)).empty(),
            "a queue at the sample cutoff must continue waiting");
  }
  const auto matches = matcher.push(
      observation(0, static_cast<std::int64_t>(etcap::kPupilLabsSampleCutoff + 1), 3.11, 0.9));
  require(matches.size() == 1 && matches[0].observations.size() == 1 &&
              matches[0].observations[0].sequence == 1,
          "the oldest datum must release only when the queue exceeds the cutoff");
}

void testMatcherSmoothsZeroFrameDeltaLikePupilLabs() {
  etcap::RealtimeBinocularMatcher matcher;
  require(matcher.push(observation(0, 1, 4.0000, 0.9)).empty(), "first eye-0 datum waits");
  require(matcher.push(observation(0, 2, 4.0000, 0.9)).empty(),
          "duplicate eye-0 timestamp remains queued");
  const auto matches = matcher.push(observation(1, 3, 4.0650, 0.9));
  require(matches.size() == 1 && matches[0].observations.size() == 1 &&
              matches[0].observations[0].sequence == 1,
          "zero frame delta must reduce the smoothed cutoff and release the older datum");
}

void testMatcherSmoothsNegativeFrameDeltaLikePupilLabs() {
  etcap::RealtimeBinocularMatcher matcher;
  require(matcher.push(observation(0, 1, 5.000, 0.9)).empty(), "first eye-0 datum waits");
  require(matcher.push(observation(0, 2, 4.900, 0.9)).empty(),
          "nonmonotonic eye-0 timestamp remains queued");
  const auto matches = matcher.push(observation(1, 3, 5.060, 0.9));
  require(matches.size() == 1 && matches[0].observations.size() == 1 &&
              matches[0].observations[0].sequence == 1,
          "negative frame delta must still update the smoothed cutoff");
}

void testMatcherMapsOlderUnmatchedSampleMonocularly() {
  etcap::RealtimeBinocularMatcher matcher;
  require(matcher.push(observation(0, 1, 3.000, 0.9)).empty(), "first eye waits");
  const auto matches = matcher.push(observation(1, 2, 3.100, 0.9));
  require(matches.size() == 1 && matches[0].observations.size() == 1 &&
              matches[0].observations[0].eyeId == 0,
          "older sample is released when timestamps miss cutoff");
}

void testMatcherRejectsInvalidObservation() {
  etcap::RealtimeBinocularMatcher matcher;
  auto invalid = observation(0, 1, 1.0, 0.9);
  invalid.timestampSeconds = std::numeric_limits<double>::quiet_NaN();
  require(matcher.push(invalid).empty(), "NaN timestamps must be rejected");
  invalid = observation(2, 1, 1.0, 0.9);
  require(matcher.push(invalid).empty(), "unknown eye ids must be rejected");
}

etcap::BinocularGazeModel identityEyeModel();

void testLowConfidenceDatumCanMatchButCannotProduceBinocularGeometry() {
  etcap::RealtimeBinocularMatcher matcher;
  auto low = observation(0, 30, 2.000, 0.2);
  low.valid = false;
  low.sphereCenter = cv::Vec3d();
  low.circleNormal = cv::Vec3d();
  const auto matches = matcher.push(low);
  require(matches.size() == 1 && matches[0].observations.size() == 1,
          "official matcher must release a low-confidence datum monocularly");

  const auto model = identityEyeModel();
  auto right = observation(0, 31, 2.010, 0.9);
  auto left = observation(1, 41, 2.011, 0.9);
  left.valid = false;
  const auto gaze = etcap::mapPupilLabsBinocularGaze(model, right, left);
  require(!gaze.valid && gaze.status == "invalid_input",
          "matching validity must not make invalid 3D geometry mappable");
}

std::vector<cv::Vec3d> syntheticTargetsAt500mm() {
  return {{-120.0, -80.0, 500.0}, {0.0, -80.0, 500.0},   {120.0, -80.0, 500.0},
          {-120.0, 0.0, 500.0},  {0.0, 0.0, 500.0},      {120.0, 0.0, 500.0},
          {-120.0, 80.0, 500.0}, {0.0, 80.0, 500.0},    {120.0, 80.0, 500.0}};
}

etcap::BinocularCalibrationSample calibrationSample(const cv::Vec3d &target,
                                                     std::int64_t sequence,
                                                     const etcap::BinocularRigExtrinsics &rig) {
  etcap::BinocularCalibrationSample sample;
  sample.sceneRay = normalize(target);
  sample.eye0 = observation(0, sequence, 10.0 + sequence * 0.01, 0.95);
  sample.eye1 = observation(1, sequence, 10.0 + sequence * 0.01 + 0.002, 0.93);
  const cv::Vec3d eye0Center =
      poseRotation(rig.eyeCameraToScene[0]) * sample.eye0.sphereCenter +
      poseTranslation(rig.eyeCameraToScene[0]);
  const cv::Vec3d eye1Center =
      poseRotation(rig.eyeCameraToScene[1]) * sample.eye1.sphereCenter +
      poseTranslation(rig.eyeCameraToScene[1]);
  sample.eye0.circleNormal = poseRotation(rig.eyeCameraToScene[0]).t() *
                             normalize(target - eye0Center);
  sample.eye1.circleNormal = poseRotation(rig.eyeCameraToScene[1]).t() *
                             normalize(target - eye1Center);
  return sample;
}

etcap::BinocularRigExtrinsics measuredRig() {
  const std::filesystem::path path =
      std::filesystem::path(ETCAP_SOURCE_DIR) / "config" / "eye_fisheye_calibration.yaml";
  etcap::BinocularRigExtrinsics rig;
  std::string error;
  require(etcap::loadLiteBinocularRigExtrinsics(path, &rig, &error), error);
  return rig;
}

etcap::BinocularGazeModel identityEyeModel() {
  etcap::BinocularGazeModel model;
  model.valid = true;
  model.eyeCameraToScene0 = cv::Matx44d::eye();
  model.eyeCameraToScene1 = cv::Matx44d::eye();
  model.eyeCameraToScene0(0, 3) = 20.0;
  model.eyeCameraToScene0(1, 3) = 15.0;
  model.eyeCameraToScene0(2, 3) = -55.0;
  model.eyeCameraToScene1(0, 3) = -40.0;
  model.eyeCameraToScene1(1, 3) = 15.0;
  model.eyeCameraToScene1(2, 3) = -55.0;
  model.gazeCorrectionScene0 = cv::Matx33d::eye();
  model.gazeCorrectionScene1 = cv::Matx33d::eye();
  return model;
}

void testSyntheticCalibrationAndCyclopeanFusion() {
  const etcap::BinocularRigExtrinsics rig = measuredRig();
  const std::vector<cv::Vec3d> targets = syntheticTargetsAt500mm();
  std::vector<etcap::BinocularCalibrationSample> samples;
  for (std::size_t index = 0; index < targets.size(); ++index) {
    samples.push_back(
        calibrationSample(targets[index], static_cast<std::int64_t>(index + 1), rig));
  }

  etcap::BinocularGazeModel model;
  std::string error;
  require(etcap::fitPupilLabsBinocularModel(samples, rig, &model, &error), error);
  require(model.valid, "synthetic calibration model is valid");
  require(model.rigSourcePath == rig.sourcePath, "fitted model retains measured rig source");
  requireMatNear(model.eyeCameraToScene0, rig.eyeCameraToScene[0], 1e-12,
                 "calibration must not change measured right-camera pose");
  requireMatNear(model.eyeCameraToScene1, rig.eyeCameraToScene[1], 1e-12,
                 "calibration must not change measured left-camera pose");
  requireMatNear(model.gazeCorrectionScene0, cv::Matx33d::eye(), 1e-5,
                 "synthetic right visual-axis correction is identity");
  requireMatNear(model.gazeCorrectionScene1, cv::Matx33d::eye(), 1e-5,
                 "synthetic left visual-axis correction is identity");
  const auto gaze = etcap::mapPupilLabsBinocularGaze(model, samples[4].eye0, samples[4].eye1);
  require(gaze.valid, "fitted binocular gaze is valid");
  requireVecNear(gaze.gazePointScene, targets[4], 3.0, "vergence reconstructs scene target");
}

void testMeasuredPoseTransformsUpdatedPye3dSphereCenters() {
  const etcap::BinocularRigExtrinsics rig = measuredRig();
  etcap::BinocularGazeModel model;
  model.valid = true;
  model.eyeCameraToScene0 = rig.eyeCameraToScene[0];
  model.eyeCameraToScene1 = rig.eyeCameraToScene[1];
  model.gazeCorrectionScene0 = cv::Matx33d::eye();
  model.gazeCorrectionScene1 = cv::Matx33d::eye();

  auto eye0 = observation(0, 1, 1.000, 0.95);
  auto eye1 = observation(1, 2, 1.002, 0.94);
  eye0.sphereCenter = cv::Vec3d(2.0, -3.0, 34.0);
  eye1.sphereCenter = cv::Vec3d(-1.5, 2.5, 36.0);
  const cv::Vec3d expected0 = poseRotation(rig.eyeCameraToScene[0]) * eye0.sphereCenter +
                              poseTranslation(rig.eyeCameraToScene[0]);
  const cv::Vec3d expected1 = poseRotation(rig.eyeCameraToScene[1]) * eye1.sphereCenter +
                              poseTranslation(rig.eyeCameraToScene[1]);
  const cv::Vec3d target(10.0, -5.0, 500.0);
  eye0.circleNormal =
      poseRotation(rig.eyeCameraToScene[0]).t() * normalize(target - expected0);
  eye1.circleNormal =
      poseRotation(rig.eyeCameraToScene[1]).t() * normalize(target - expected1);

  const auto gaze = etcap::mapPupilLabsBinocularGaze(model, eye0, eye1);
  require(gaze.valid, "updated pye3d sphere centers remain mappable");
  requireVecNear(gaze.eyeCentersScene[0], expected0, 1e-12,
                 "right eye center follows current pye3d sphere center");
  requireVecNear(gaze.eyeCentersScene[1], expected1, 1e-12,
                 "left eye center follows current pye3d sphere center");
  requireVecNear(gaze.gazePointScene, target, 1e-6,
                 "updated centers still reconstruct the target");
}

void testCalibrationAcceptanceUsesOfficialResidualThreshold() {
  const etcap::BinocularRigExtrinsics rig = measuredRig();
  const std::vector<cv::Vec3d> targets = {
      {-1000.0, -600.0, 500.0}, {0.0, -600.0, 500.0}, {1000.0, -600.0, 500.0},
      {-1000.0, 0.0, 500.0},    {0.0, 0.0, 500.0},    {1000.0, 0.0, 500.0},
      {-1000.0, 600.0, 500.0},  {0.0, 600.0, 500.0},  {1000.0, 600.0, 500.0}};
  std::vector<etcap::BinocularCalibrationSample> samples;
  const std::vector<cv::Vec3d> eye0Normals = {
      {1.0, 0.0, 0.0},  {0.0, 1.0, 0.0},  {-1.0, 0.0, 0.0},
      {0.0, -1.0, 0.0}, {0.0, 0.0, 1.0},  {1.0, 1.0, 0.0},
      {-1.0, 1.0, 0.0}, {1.0, -1.0, 0.0}, {-1.0, -1.0, 0.0}};
  const std::vector<cv::Vec3d> eye1Normals = {
      {0.0, 0.0, 1.0},  {-1.0, -1.0, 0.0}, {1.0, -1.0, 0.0},
      {-1.0, 1.0, 0.0}, {1.0, 1.0, 0.0},   {0.0, -1.0, 0.0},
      {-1.0, 0.0, 0.0}, {0.0, 1.0, 0.0},   {1.0, 0.0, 0.0}};
  for (std::size_t index = 0; index < targets.size(); ++index) {
    auto sample =
        calibrationSample(targets[index], static_cast<std::int64_t>(index + 1), rig);
    sample.eye0.circleNormal = normalize(eye0Normals[index]);
    sample.eye1.circleNormal = normalize(eye1Normals[index]);
    samples.push_back(sample);
  }

  etcap::BinocularGazeModel model;
  std::string error;
  require(etcap::fitPupilLabsBinocularModel(samples, rig, &model, &error),
          "a finite Pupil Labs residual below 1000 must be accepted: " + error);
  require(model.valid && std::isfinite(model.residualCost) &&
              model.residualCost < etcap::kPupilLabsCalibrationResidualThreshold,
          "official residual acceptance must produce a valid model");
  require(model.meanAngularErrorDeg > 10.0,
          "mean angular error remains a diagnostic rather than an acceptance gate");
}

void testCyclopeanFusionRejectsParallelRays() {
  const etcap::BinocularGazeModel model = identityEyeModel();
  auto eye0 = observation(0, 1, 1.0, 0.9);
  auto eye1 = observation(1, 2, 1.002, 0.9);
  eye0.circleNormal = cv::Vec3d(0.0, 0.0, 1.0);
  eye1.circleNormal = cv::Vec3d(0.0, 0.0, 1.0);
  const auto gaze = etcap::mapPupilLabsBinocularGaze(model, eye0, eye1);
  require(!gaze.valid && gaze.status == "parallel_gaze_rays",
          "parallel gaze rays must be rejected explicitly");
}

void testCyclopeanFusionFlipsNegativeSceneDepth() {
  const etcap::BinocularGazeModel model = identityEyeModel();
  auto eye0 = observation(0, 1, 1.0, 0.9);
  auto eye1 = observation(1, 2, 1.002, 0.9);
  const cv::Vec3d target(0.0, 0.0, -500.0);
  eye0.circleNormal = normalize(target - cv::Vec3d(20.0, 15.0, -20.0));
  eye1.circleNormal = normalize(target - cv::Vec3d(-40.0, 15.0, -20.0));
  const auto gaze = etcap::mapPupilLabsBinocularGaze(model, eye0, eye1);
  require(gaze.valid, "negative-depth intersection should be flipped");
  require(gaze.gazePointScene[2] > 0.0, "flipped gaze must be in front of scene camera");
}

void testProjectsSceneGazeWithCameraIntrinsics() {
  etcap::BinocularGazeResult gaze;
  gaze.valid = true;
  gaze.gazePointScene = cv::Vec3d(10.0, 20.0, 100.0);
  const cv::Mat cameraMatrix =
      (cv::Mat_<double>(3, 3) << 1000.0, 0.0, 320.0, 0.0, 1000.0, 240.0, 0.0, 0.0, 1.0);
  const cv::Mat distortion = cv::Mat::zeros(1, 5, CV_64F);
  cv::Point2d pixel;
  require(etcap::projectBinocularGazeToScene(gaze, cameraMatrix, distortion, &pixel),
          "valid scene gaze projects");
  requireNear(pixel.x, 420.0, 1e-9, "projected x");
  requireNear(pixel.y, 440.0, 1e-9, "projected y");
}

} // namespace

int main() {
  try {
    testPupilLabsSourceContractIsPinned();
    testLoadsMeasuredLiteRigExtrinsics();
    testMatcherReusesNewerDatumForRealtimeSupersampling();
    testMatcherReusesNewerEye0DatumForRealtimeSupersampling();
    testMatcherPairsHighConfidenceSamplesWithinTwoFramePeriods();
    testLiteMatcherPairsIndependent30FpsCamerasAtStartup();
    testMatcherPreservesPerFrameCalibrationMetadata();
    testMatcherMapsLowConfidenceFrontMonocularly();
    testMatcherTreatsMinimumConfidenceAsHighConfidence();
    testMatcherReleasesOnlyAfterQueueExceedsSampleCutoff();
    testMatcherSmoothsZeroFrameDeltaLikePupilLabs();
    testMatcherSmoothsNegativeFrameDeltaLikePupilLabs();
    testMatcherMapsOlderUnmatchedSampleMonocularly();
    testMatcherRejectsInvalidObservation();
    testLowConfidenceDatumCanMatchButCannotProduceBinocularGeometry();
    testSyntheticCalibrationAndCyclopeanFusion();
    testMeasuredPoseTransformsUpdatedPye3dSphereCenters();
    testCalibrationAcceptanceUsesOfficialResidualThreshold();
    testCyclopeanFusionRejectsParallelRays();
    testCyclopeanFusionFlipsNegativeSceneDepth();
    testProjectsSceneGazeWithCameraIntrinsics();
  } catch (const std::exception &ex) {
    std::cerr << "binocular_gaze_tests failed: " << ex.what() << '\n';
    return 1;
  }
  std::cout << "binocular_gaze_tests passed\n";
  return 0;
}
