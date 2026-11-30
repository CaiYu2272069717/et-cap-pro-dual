#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <limits>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

namespace etcap {

// C++ behavioral port of Pupil Labs pupil, LGPL-3.0, revision below.
inline constexpr char kPupilLabsBinocularSourceRevision[] =
    "7a3cd9e8d2e54ac123ab0ed292d741732db899a2";
inline constexpr double kPupilLabsMinimumPupilConfidence = 0.6;
inline constexpr double kPupilLabsReferenceInitialFramePeriodSeconds = 1.0 / 120.0;
// Lite eye cameras run at 30 FPS. Starting from the source default of 120 FPS
// makes the initial two-frame pairing window too narrow for two independent USB cameras.
inline constexpr double kPupilLabsInitialFramePeriodSeconds = 1.0 / 30.0;
inline constexpr double kPupilLabsFramePeriodSmoothingFactor = 1.0 / 50.0;
inline constexpr std::size_t kPupilLabsSampleCutoff = 10;
inline constexpr double kPupilLabsInitialGazeDepthMm = 500.0;
inline constexpr double kPupilLabsCalibrationResidualThreshold = 1000.0;

struct BinocularEyeObservation {
  bool valid = false; // Finite, usable per-eye 3D gaze geometry.
  int eyeId = -1; // Pupil convention: 0 right, 1 left.
  std::int64_t sequence = 0;
  double timestampSeconds = 0.0;
  double confidence = 0.0;
  double modelConfidence = 0.0;
  double phiRadians = 0.0;
  double thetaRadians = 0.0;
  cv::Vec3d sphereCenter = cv::Vec3d(0.0, 0.0, 0.0);
  cv::Vec3d circleNormal = cv::Vec3d(0.0, 0.0, 0.0);
};

struct BinocularPupilMatch {
  std::vector<BinocularEyeObservation> observations;
  double timestampSeconds = 0.0;
  double confidence = 0.0;
};

struct BinocularCalibrationSample {
  cv::Vec3d sceneRay = cv::Vec3d(0.0, 0.0, 1.0);
  BinocularEyeObservation eye0;
  BinocularEyeObservation eye1;
};

struct BinocularRigExtrinsics {
  bool valid = false;
  std::string sourcePath;
  // Pupil convention: index 0 is the right camera, index 1 is the left.
  std::array<cv::Matx44d, 2> eyeCameraToScene{
      cv::Matx44d::eye(), cv::Matx44d::eye()};
};

struct BinocularGazeModel {
  bool valid = false;
  std::string status = "not_fitted";
  std::string rigSourcePath;
  cv::Matx44d eyeCameraToScene0 = cv::Matx44d::eye();
  cv::Matx44d eyeCameraToScene1 = cv::Matx44d::eye();
  // Per-user visual-axis (kappa) and residual alignment correction in scene space.
  // These rotations affect gaze directions only; physical eye-camera poses remain fixed.
  cv::Matx33d gazeCorrectionScene0 = cv::Matx33d::eye();
  cv::Matx33d gazeCorrectionScene1 = cv::Matx33d::eye();
  double residualCost = std::numeric_limits<double>::infinity();
  double meanAngularErrorDeg = std::numeric_limits<double>::infinity();
  double meanPixelErrorPx = std::numeric_limits<double>::infinity();
  double p95PixelErrorPx = std::numeric_limits<double>::infinity();
  int pixelErrorSampleCount = 0;
  int sampleCount = 0;
};

struct BinocularGazeResult {
  bool valid = false;
  std::string status = "not_run";
  double timestampSeconds = 0.0;
  double confidence = 0.0;
  std::array<cv::Vec3d, 2> eyeCentersScene{};
  std::array<cv::Vec3d, 2> gazeNormalsScene{};
  cv::Vec3d gazePointScene = cv::Vec3d(0.0, 0.0, 0.0);
  double raySeparationMm = 0.0;
};

class RealtimeBinocularMatcher final {
public:
  [[nodiscard]] std::vector<BinocularPupilMatch> push(
      const BinocularEyeObservation &observation);
  void reset();

private:
  [[nodiscard]] double estimateFramePeriod();

  std::array<std::deque<BinocularEyeObservation>, 2> caches_;
  double recentFramePeriodSeconds_ = kPupilLabsInitialFramePeriodSeconds;
};

[[nodiscard]] bool loadLiteBinocularRigExtrinsics(
    const std::filesystem::path &path, BinocularRigExtrinsics *rig,
    std::string *error = nullptr);

[[nodiscard]] bool fitPupilLabsBinocularModel(
    const std::vector<BinocularCalibrationSample> &samples,
    const BinocularRigExtrinsics &rig, BinocularGazeModel *model,
    std::string *error = nullptr);

[[nodiscard]] BinocularGazeResult mapPupilLabsBinocularGaze(
    const BinocularGazeModel &model, const BinocularEyeObservation &eye0,
    const BinocularEyeObservation &eye1);

[[nodiscard]] bool projectBinocularGazeToScene(const BinocularGazeResult &gaze,
                                               const cv::Mat &cameraMatrix,
                                               const cv::Mat &distortion,
                                               cv::Point2d *pixel);

} // namespace etcap
