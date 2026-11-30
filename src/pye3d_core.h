#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include <opencv2/core.hpp>

namespace pye3d {

struct Pye3dEllipse {
  bool valid = false;
  double cx = 0.0;
  double cy = 0.0;
  double majorRadius = 0.0;
  double minorRadius = 0.0;
  double thetaRadians = 0.0;
};

struct Pye3dCamera {
  double focalLength = 808.72;
  int width = 640;
  int height = 480;
};

struct Pye3dConfig {
  double eyeRadius = 10.392304845413264;
  cv::Vec3d defaultSphereCenter = cv::Vec3d(0.0, 0.0, 35.0);
  double thresholdSwirski = 0.65;
  double thresholdKalman = 0.98;
  double thresholdShortTerm = 0.65;
  double thresholdLongTerm = 0.65;
  int shortTermBufferSize = 10;
  int longTermBinCountHorizontal = 10;
  int longTermBufferSizePerBin = 30;
  int longTermForgetObservationCount = 300;
  double longTermForgetSeconds = 5.0;
  double ultraLongTermForgetSeconds = 60.0;
  double modelUpdateIntervalLongTerm = 1.0;
  double modelUpdateIntervalUltraLongTerm = 10.0;
  double modelWarmupDuration = 5.0;
  double stabilizedModelWarmupDuration = 3.0;
  double stabilizedModelCenterDeadbandMm = 0.15;
  double stabilizedModelUpdateGain = 0.20;
  double stabilizedModelMaxStepMm = 0.25;
  double stabilizedModelMaxCompensationMm = 2.0;
  double stabilizedModelSlipWarningThresholdMm = 4.0;
  int stabilizedModelSlipWarningUpdateCount = 3;
  bool applyRefractionCorrection = true;
  std::string refractionModelDir =
      "third_party/portable_rawk4_gaze_package/src/pye3d/refraction_models";
};

struct Pye3dInput {
  std::int64_t sequence = 0;
  double timestampSeconds = 0.0;
  double confidence = 0.0;
  Pye3dEllipse ellipse;
  int width = 0;
  int height = 0;
  cv::Mat grayFrame;
};

struct Pye3dResult {
  bool valid = false;
  std::string status = "not_run";
  std::int64_t sequence = 0;
  double timestampSeconds = 0.0;
  double confidence = 0.0;
  double modelConfidence = 0.0;
  bool calibrationReferenceActive = false;
  double calibrationModelOffsetMm = 0.0;
  double calibrationModelCandidateOffsetMm = 0.0;
  double calibrationModelMaxCompensationMm = 0.0;
  double calibrationModelSlipWarningThresholdMm = 0.0;
  bool calibrationModelSlipWarning = false;
  cv::Vec3d sphereCenter = cv::Vec3d(0.0, 0.0, 35.0);
  double sphereRadius = 10.392304845413264;
  Pye3dEllipse projectedSphere;
  cv::Vec3d circleCenter = cv::Vec3d(0.0, 0.0, 0.0);
  cv::Vec3d circleNormal = cv::Vec3d(0.0, 0.0, -1.0);
  double circleRadius = 0.0;
  double diameter3d = 0.0;
  double phi = 0.0;
  double theta = 0.0;
  Pye3dEllipse projectedEllipse;
};

struct Pye3dGazeRay2d {
  bool valid = false;
  double startX = 0.0;
  double startY = 0.0;
  double endX = 0.0;
  double endY = 0.0;
};

struct Pye3dCircle {
  cv::Vec3d center = cv::Vec3d(0.0, 0.0, 0.0);
  cv::Vec3d normal = cv::Vec3d(0.0, 0.0, -1.0);
  double radius = 0.0;
};

struct Pye3dSearchResult {
  bool valid = false;
  Pye3dCircle circle;
  double confidence = 0.0;
};

class Pye3dLowConfidenceSearch {
public:
  virtual ~Pye3dLowConfidenceSearch() = default;
  virtual Pye3dSearchResult search(const cv::Mat &grayFrame,
                                   const Pye3dCircle &prediction,
                                   const Pye3dCamera &camera,
                                   const Pye3dConfig &config) = 0;
};

class Pye3dGazeCorrection {
public:
  virtual ~Pye3dGazeCorrection() = default;
  virtual Pye3dCircle correct(const Pye3dCircle &circle,
                              const cv::Vec3d &sphereCenter,
                              const Pye3dConfig &config) = 0;
};

class Pye3dDetector {
public:
  explicit Pye3dDetector(Pye3dCamera camera = Pye3dCamera{}, Pye3dConfig config = Pye3dConfig{});
  ~Pye3dDetector();

  void reset();
  void resetCamera(Pye3dCamera camera);
  void setLowConfidenceSearch(std::shared_ptr<Pye3dLowConfidenceSearch> search);
  void setGazeCorrection(std::shared_ptr<Pye3dGazeCorrection> correction);
  [[nodiscard]] bool freezeEyeModel();
  [[nodiscard]] bool stabilizeEyeModel();
  void resumeEyeModel();
  [[nodiscard]] bool refreshEyeModel();
  [[nodiscard]] bool eyeModelFrozen() const;
  Pye3dResult updateAndDetect(const Pye3dInput &input);

private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

Pye3dGazeRay2d projectGazeRay(const Pye3dResult &result,
                              const Pye3dCamera &camera,
                              double lengthMm = 20.0);

} // namespace pye3d
