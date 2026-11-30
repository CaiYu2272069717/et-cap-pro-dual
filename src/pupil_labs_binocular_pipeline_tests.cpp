#include "pupil_labs_binocular_pipeline.h"

#include <cmath>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void require(bool condition, const std::string &message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

cv::Vec3d normalize(const cv::Vec3d &value) {
  const double length = cv::norm(value);
  require(std::isfinite(length) && length > 1e-12, "test vector must be normalizable");
  return value * (1.0 / length);
}

etcap::BinocularEyeObservation observation(int eyeId, std::int64_t sequence,
                                           double timestampSeconds, double confidence) {
  const cv::Vec3d target(0.0, 0.0, 500.0);
  const cv::Vec3d eyeCenter =
      eyeId == 0 ? cv::Vec3d(20.0, 15.0, -20.0) : cv::Vec3d(-40.0, 15.0, -20.0);

  etcap::BinocularEyeObservation value;
  value.valid = true;
  value.eyeId = eyeId;
  value.sequence = sequence;
  value.timestampSeconds = timestampSeconds;
  value.confidence = confidence;
  value.sphereCenter = cv::Vec3d(0.0, 0.0, 35.0);
  value.circleNormal = normalize(target - eyeCenter);
  return value;
}

etcap::BinocularGazeModel identityEyeModel() {
  etcap::BinocularGazeModel model;
  require(cv::norm(cv::Mat(model.gazeCorrectionScene0),
                   cv::Mat(cv::Matx33d::eye())) < 1e-12 &&
              cv::norm(cv::Mat(model.gazeCorrectionScene1),
                       cv::Mat(cv::Matx33d::eye())) < 1e-12,
          "default gaze corrections must be identity");
  model.valid = true;
  model.status = "ok";
  model.eyeCameraToScene0 = cv::Matx44d::eye();
  model.eyeCameraToScene1 = cv::Matx44d::eye();
  model.eyeCameraToScene0(0, 3) = 20.0;
  model.eyeCameraToScene0(1, 3) = 15.0;
  model.eyeCameraToScene0(2, 3) = -55.0;
  model.eyeCameraToScene1(0, 3) = -40.0;
  model.eyeCameraToScene1(1, 3) = 15.0;
  model.eyeCameraToScene1(2, 3) = -55.0;
  return model;
}

void primeValidBinocularPrediction(etcap::PupilLabsBinocularPipeline *pipeline) {
  require(pipeline != nullptr, "pipeline must exist");
  require(pipeline->push(observation(0, 1, 1.000, 0.9)).empty(), "eye 0 waits");
  const auto paired = pipeline->push(observation(1, 2, 1.001, 0.9));
  const std::string status = paired.empty() ? "no_update" : paired[0].gaze.status;
  require(paired.size() == 1 &&
              paired[0].kind == etcap::PupilLabsGazeUpdateKind::Binocular &&
              paired[0].gaze.valid && pipeline->latestBinocularGaze().valid,
          "a synchronized high-confidence pair yields binocular gaze: " + status);
}

void testSingleMatchRetainsThePreviousBinocularPrediction() {
  etcap::PupilLabsBinocularPipeline pipeline;
  pipeline.setModel(identityEyeModel());
  primeValidBinocularPrediction(&pipeline);

  auto low = observation(0, 3, 1.100, 0.2);
  low.valid = false;
  const auto fallback = pipeline.push(low);
  require(fallback.size() == 1 &&
              fallback[0].kind == etcap::PupilLabsGazeUpdateKind::MonocularFallback &&
              !fallback[0].gaze.valid && pipeline.latestBinocularGaze().valid,
          "a transient single-eye event must retain the latest valid binocular gaze");
}

void testRejectedPairRetainsThePreviousBinocularPrediction() {
  etcap::PupilLabsBinocularPipeline pipeline;
  pipeline.setModel(identityEyeModel());
  primeValidBinocularPrediction(&pipeline);

  auto invalidEye0 = observation(0, 3, 1.002, 0.9);
  invalidEye0.valid = false;
  const auto rejected = pipeline.push(invalidEye0);
  require(rejected.size() == 1 &&
              rejected[0].kind == etcap::PupilLabsGazeUpdateKind::Rejected &&
              rejected[0].match.observations.size() == 2 && !rejected[0].gaze.valid &&
              pipeline.latestBinocularGaze().valid,
          "a rejected pair must retain the latest valid binocular gaze until it expires");
}

void testResetClearsMatcherAndLatestPredictionButPreservesModel() {
  etcap::PupilLabsBinocularPipeline pipeline;
  pipeline.setModel(identityEyeModel());
  primeValidBinocularPrediction(&pipeline);

  const auto supersampled = pipeline.push(observation(0, 3, 1.002, 0.9));
  require(supersampled.size() == 1 && supersampled[0].gaze.valid,
          "the retained eye 1 datum is consumed before caching another eye 0");
  require(pipeline.push(observation(0, 4, 2.000, 0.9)).empty(),
          "unpaired eye 0 is cached before reset");
  pipeline.reset();
  require(!pipeline.latestBinocularGaze().valid, "reset clears the latest binocular gaze");
  require(pipeline.push(observation(1, 5, 2.001, 0.9)).empty(),
          "reset clears the previously cached eye 0 datum");
  const auto paired = pipeline.push(observation(0, 6, 2.002, 0.9));
  require(paired.size() == 1 &&
              paired[0].kind == etcap::PupilLabsGazeUpdateKind::Binocular &&
              paired[0].gaze.valid,
          "reset preserves the configured binocular model");
}

void testSettingModelStartsANewMatchingEpoch() {
  etcap::PupilLabsBinocularPipeline pipeline;
  pipeline.setModel(identityEyeModel());
  primeValidBinocularPrediction(&pipeline);

  const auto supersampled = pipeline.push(observation(0, 3, 1.002, 0.9));
  require(supersampled.size() == 1 && supersampled[0].gaze.valid,
          "the retained eye 1 datum is consumed before caching another eye 0");
  require(pipeline.push(observation(0, 4, 2.000, 0.9)).empty(),
          "an eye 0 datum is cached in the old model epoch");

  auto updatedModel = identityEyeModel();
  updatedModel.status = "updated";
  pipeline.setModel(updatedModel);
  require(!pipeline.latestBinocularGaze().valid,
          "setting a new model invalidates the previous prediction");
  require(pipeline.push(observation(1, 5, 2.001, 0.9)).empty(),
          "the first datum in a new model epoch cannot pair with an old cached datum");
  const auto paired = pipeline.push(observation(0, 6, 2.002, 0.9));
  require(paired.size() == 1 &&
              paired[0].kind == etcap::PupilLabsGazeUpdateKind::Binocular &&
              paired[0].gaze.valid,
          "fresh observations from both eyes pair after the model switch");
}

} // namespace

int main() {
  try {
    testSingleMatchRetainsThePreviousBinocularPrediction();
    testRejectedPairRetainsThePreviousBinocularPrediction();
    testResetClearsMatcherAndLatestPredictionButPreservesModel();
    testSettingModelStartsANewMatchingEpoch();
  } catch (const std::exception &ex) {
    std::cerr << "pupil_labs_binocular_pipeline_tests failed: " << ex.what() << '\n';
    return 1;
  }
  std::cout << "pupil_labs_binocular_pipeline_tests passed\n";
  return 0;
}
