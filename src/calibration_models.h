#pragma once

#include <array>
#include <filesystem>
#include <limits>
#include <vector>

#include <QtCore/QPointF>
#include <QtCore/QString>

#include <opencv2/core.hpp>

#include "binocular_gaze.h"
#include "calibration_requirements.h"

namespace etcap {

struct SceneCameraIntrinsics {
  bool valid = false;
  int imageWidth = 0;
  int imageHeight = 0;
  cv::Matx33d K = cv::Matx33d::eye();
  std::vector<double> D;
  QString sourcePath;
};

struct NinePointSample {
  int pointIndex = 0;
  int sampleIndex = 0;
  QPointF targetPx;
  cv::Vec3d sphereCenterEye = cv::Vec3d(0.0, 0.0, 0.0);
  cv::Vec3d circleNormalEye = cv::Vec3d(0.0, 0.0, 0.0);
  double phiRadians = 0.0;
  double thetaRadians = 0.0;
  bool nearEye2dStable = false;
  double nearEyeStableSeconds = 0.0;
  double nearEyeDiffMeanNorm = 0.0;
  double nearEyeDiffMaxNorm = 0.0;
  bool nearEyeRoiGatePassed = false;
  bool leftNearEyeRoiStable = false;
  bool rightNearEyeRoiStable = false;
  double rightNearEyeStableSeconds = 0.0;
  double rightNearEyeDiffMeanNorm = 0.0;
  double rightNearEyeDiffMaxNorm = 0.0;
  bool leftPupilValid = false;
  QPointF pupilCenterPx;
  bool rightPupilValid = false;
  QPointF rightPupilCenterPx;
  double pupilMajorRadiusPx = 0.0;
  double pupilMinorRadiusPx = 0.0;
  double pupilThetaRadians = 0.0;
  double gazeConfidence = 0.0;
  double gazeModelConfidence = 0.0;
  double targetRadiusPx = 0.0;
  double targetConfidence = 0.0;
  quint32 eyeSequence = 0;
  quint32 sceneSequence = 0;
  double eyeSteadySeconds = 0.0;
  double sceneSteadySeconds = 0.0;
};

enum class CalibrationModel {
  None,
  MapT6,
  GazeAnglesQuadratic,
};

[[nodiscard]] constexpr bool hasRequiredCalibrationMapping(
    bool binocularMode,
    CalibrationModel monocularModel,
    bool cyclopeanQuadraticValid) noexcept {
  return binocularMode ? cyclopeanQuadraticValid
                       : monocularModel != CalibrationModel::None;
}

struct ModelReport {
  CalibrationModel model = CalibrationModel::None;
  bool valid = false;
  QString failureReason;
  int trainingCount = 0;
  int validationCount = 0;
  int validationFoldCount = 0;
  double validationMeanErrorPx = std::numeric_limits<double>::infinity();
  double validationP95ErrorPx = std::numeric_limits<double>::infinity();
  double validationMeanAngularErrorDeg = std::numeric_limits<double>::infinity();
  double validationP95AngularErrorDeg = std::numeric_limits<double>::infinity();
};

struct MapT6Model {
  ModelReport report{CalibrationModel::MapT6};
  cv::Vec3d rvec = cv::Vec3d(0.0, 0.0, 0.0);
  cv::Vec3d tvec = cv::Vec3d(0.0, 0.0, 0.0);
  SceneCameraIntrinsics intrinsics;

  [[nodiscard]] bool predict(const cv::Vec3d &sphereCenterEye, const cv::Vec3d &circleNormalEye,
                             QPointF *prediction) const;
};

struct GazeQuadraticModel {
  ModelReport report{CalibrationModel::GazeAnglesQuadratic};
  std::array<double, 6> uCoefficients = {};
  std::array<double, 6> vCoefficients = {};
  double phiMean = 0.0;
  double thetaMean = 0.0;
  double phiScale = 1.0;
  double thetaScale = 1.0;
  int imageWidth = 0;
  int imageHeight = 0;

  [[nodiscard]] bool predict(double phiRadians, double thetaRadians, QPointF *prediction) const;
};

struct CyclopeanObservation {
  bool valid = false;
  cv::Vec3d centerScene = cv::Vec3d(0.0, 0.0, 0.0);
  cv::Vec3d gazeNormalScene = cv::Vec3d(0.0, 0.0, 0.0);
  double phiRadians = 0.0;
  double thetaRadians = 0.0;
  double confidence = 0.0;
  double timestampSeconds = 0.0;
};

struct CyclopeanQuadraticModel {
  bool valid = false;
  QString failureReason;
  BinocularRigExtrinsics rig;
  // Pupil convention: index 0 is the right eye, index 1 is the left eye.
  std::array<GazeQuadraticModel, 2> eyes;
  GazeQuadraticModel mapping;
};

struct CyclopeanQuadraticLivePrediction {
  std::array<QPointF, 2> eyePoints;
  std::array<bool, 2> eyeValid = {false, false};
  bool valid = false;
  QPointF point;
  CyclopeanObservation observation;
};

struct CxCyCalibrationPoint {
  int pointIndex = 0;
  double cx = 0.0;
  double cy = 0.0;
  double u = 0.0;
  double v = 0.0;
};

// 2D pupil-center quadratic model (cxcy2uv_quadratic):
//   features = [1, cx, cy, cx^2, cy^2] (no cx*cy cross term)
//   u, v each have 5 coefficients solved independently per eye by OLS (SVD),
//   no regularization, no outlier rejection, minimum 5 detected points.
struct CxCy2UvQuadraticModel {
  bool valid = false;
  QString failureReason;
  std::array<double, 5> uCoefficients = {};
  std::array<double, 5> vCoefficients = {};
  int sampleCount = 0;
  int pointCount = 0;
  int imageWidth = 0;
  int imageHeight = 0;
  ModelReport validationReport;

  [[nodiscard]] bool predict(double cx, double cy, QPointF *prediction) const;
};

struct BinocularCxCy2UvModel {
  CxCy2UvQuadraticModel leftEye;  // Primary eye (Pro right eye or Lite left eye)
  CxCy2UvQuadraticModel rightEye; // Secondary eye (Lite right eye in binocular mode)

  [[nodiscard]] bool valid() const noexcept {
    return leftEye.valid || rightEye.valid;
  }
  [[nodiscard]] bool predictLive(bool leftDetected, double leftCx, double leftCy,
                                 bool rightDetected, double rightCx, double rightCy,
                                 QPointF *prediction) const;
};

struct ModelComparison {
  MapT6Model mapT6;
  GazeQuadraticModel quadratic;
  CalibrationModel selected = CalibrationModel::None;

  [[nodiscard]] QString statusText() const;
  [[nodiscard]] bool predict(const cv::Vec3d &sphereCenterEye, const cv::Vec3d &circleNormalEye,
                             double phiRadians, double thetaRadians, QPointF *prediction) const;
  [[nodiscard]] bool predict(CalibrationModel model, const cv::Vec3d &sphereCenterEye,
                             const cv::Vec3d &circleNormalEye, double phiRadians, double thetaRadians,
                             QPointF *prediction) const;
};

enum class ActiveMappingSnapshotKind {
  Monocular,
  PupilLabsGeometry,
  CyclopeanQuadratic,
};

struct ActiveMappingSnapshotContext {
  ActiveMappingSnapshotKind kind = ActiveMappingSnapshotKind::Monocular;
  const BinocularGazeModel *binocularModel = nullptr;
  const CyclopeanQuadraticModel *cyclopeanModel = nullptr;
  const SceneCameraIntrinsics *sceneIntrinsics = nullptr;
  int rightNearEyeInputRotationDegrees = 0;
};

[[nodiscard]] bool loadSceneCameraIntrinsics(const QString &path, SceneCameraIntrinsics *intrinsics,
                                             QString *error = nullptr);
[[nodiscard]] bool scenePixelToUnitRay(const QPointF &point,
                                       const SceneCameraIntrinsics &intrinsics,
                                       cv::Vec3d *ray);
inline constexpr int kMinimumRealWorldCalibrationPoints = 6;

[[nodiscard]] bool hasCompleteCalibrationSampleSet(
    const std::vector<NinePointSample> &samples, QString *error = nullptr);
[[nodiscard]] bool hasVariablePointCalibrationSampleSet(
    const std::vector<NinePointSample> &samples,
    int minimumPointCount = kMinimumRealWorldCalibrationPoints,
    int *resolvedPointCount = nullptr, QString *error = nullptr);
[[nodiscard]] ModelComparison fitAndSelectCalibrationModels(const std::vector<NinePointSample> &samples,
                                                             const SceneCameraIntrinsics &intrinsics,
                                                             bool variablePointCount = false);
[[nodiscard]] bool makeCyclopeanObservation(
    const BinocularRigExtrinsics &rig,
    const BinocularEyeObservation &eye0Right,
    const BinocularEyeObservation &eye1Left,
    CyclopeanObservation *observation);
[[nodiscard]] CyclopeanQuadraticModel fitCyclopeanQuadraticModel(
    const std::vector<NinePointSample> &targetSamples,
    const std::vector<BinocularCalibrationSample> &binocularSamples,
    const SceneCameraIntrinsics &intrinsics,
    const BinocularRigExtrinsics &rig,
    bool variablePointCount = false);
[[nodiscard]] CyclopeanQuadraticLivePrediction predictCyclopeanQuadraticLive(
    const CyclopeanQuadraticModel &model,
    const BinocularEyeObservation &eye0Right,
    const BinocularEyeObservation &eye1Left,
    double maximumPairDeltaSeconds);
[[nodiscard]] bool writeNinePointCalibrationResult(const std::filesystem::path &directory,
                                                    const QString &mode,
                                                    const std::vector<NinePointSample> &samples,
                                                    const ModelComparison &comparison,
                                                    const BinocularGazeModel *binocularModel = nullptr,
                                                    QString *error = nullptr);
[[nodiscard]] bool writeActiveMappingSnapshot(const std::filesystem::path &directory,
                                               CalibrationModel activeModel,
                                               const ModelComparison &comparison,
                                               int nearEyeInputRotationDegrees,
                                               QString *error = nullptr);
[[nodiscard]] bool writeActiveMappingSnapshot(
    const std::filesystem::path &directory, CalibrationModel activeModel,
    const ModelComparison &comparison, int nearEyeInputRotationDegrees,
    const ActiveMappingSnapshotContext &context, QString *error = nullptr);
[[nodiscard]] CxCy2UvQuadraticModel fitCxCy2UvQuadraticModel(
    const std::vector<CxCyCalibrationPoint> &points,
    const SceneCameraIntrinsics &intrinsics = {});
[[nodiscard]] BinocularCxCy2UvModel fitBinocularCxCy2UvModel(
    const std::vector<NinePointSample> &samples,
    bool binocularMode,
    const SceneCameraIntrinsics &intrinsics = {});
[[nodiscard]] bool writeCxCy2UvMappingJson(
    const std::filesystem::path &directory,
    const BinocularCxCy2UvModel &model,
    bool binocularMode,
    int sceneWidth,
    int sceneHeight,
    QString *error = nullptr);
[[nodiscard]] QString calibrationModelName(CalibrationModel model);

} // namespace etcap
