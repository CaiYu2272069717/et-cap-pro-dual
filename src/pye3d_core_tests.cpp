#include "pye3d_core.h"

#include <cmath>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace pye3d::test_detail {
std::optional<cv::Vec3d> nearestPointOnSphereToLineForTest(const cv::Vec3d &sphereCenter,
                                                           double sphereRadius,
                                                           const cv::Vec3d &lineOrigin,
                                                           const cv::Vec3d &lineDirection);
std::vector<double> binnedObservationTimestampsAfterAddsForTest(const std::vector<double> &timestamps,
                                                                int forgetObservationCount,
                                                                double forgetSeconds);
std::int64_t binnedObservationIndexForTest(double ellipseCenterX,
                                           double ellipseCenterY,
                                           int width,
                                           int height,
                                           int horizontalBins);
cv::Vec3d finiteNegativeZSphereEstimateForTest();
cv::Vec3d stabilizedSphereCenterForTest(const cv::Vec3d &current,
                                        const cv::Vec3d &candidate,
                                        double deadbandMm,
                                        double gain,
                                        double maxStepMm);
cv::Vec3d boundedStabilizedSphereCenterForTest(const cv::Vec3d &current,
                                               const cv::Vec3d &candidate,
                                               const cv::Vec3d &calibrationReference,
                                               double deadbandMm,
                                               double gain,
                                               double maxStepMm,
                                               double maxCompensationMm);
}

namespace {

constexpr double kPi = 3.141592653589793238462643383279502884;

void require(bool condition, const std::string &message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

void requireFiniteVec3(const cv::Vec3d &value, const std::string &message) {
  require(std::isfinite(value[0]), message + " x must be finite");
  require(std::isfinite(value[1]), message + " y must be finite");
  require(std::isfinite(value[2]), message + " z must be finite");
}

double norm3(const cv::Vec3d &value) {
  return std::sqrt(value.dot(value));
}

cv::Vec3d normalize3(const cv::Vec3d &value) {
  double n = norm3(value);
  require(std::isfinite(n) && n > 1e-12, "cannot normalize degenerate vector");
  return value * (1.0 / n);
}

void requireNear(double actual, double expected, double tolerance, const std::string &message) {
  std::ostringstream detail;
  detail.precision(17);
  detail << message << " actual=" << actual << " expected=" << expected
         << " tolerance=" << tolerance;
  require(std::isfinite(actual), detail.str() + " actual must be finite");
  require(std::isfinite(expected), detail.str() + " expected must be finite");
  require(std::abs(actual - expected) <= tolerance, detail.str());
}

double equivalentEllipseAngleDelta(double actual, double expected) {
  double delta = std::fmod(actual - expected + 0.5 * kPi, kPi);
  if (delta < 0.0) {
    delta += kPi;
  }
  return delta - 0.5 * kPi;
}

void requireEllipseAngleNear(double actual,
                             double expected,
                             double tolerance,
                             const std::string &message) {
  double delta = equivalentEllipseAngleDelta(actual, expected);
  std::ostringstream detail;
  detail.precision(17);
  detail << message << " actual=" << actual << " expected=" << expected
         << " delta=" << delta << " tolerance=" << tolerance;
  require(std::isfinite(actual), detail.str() + " actual must be finite");
  require(std::isfinite(expected), detail.str() + " expected must be finite");
  require(std::abs(delta) <= tolerance, detail.str());
}

void requireVecNear(const cv::Vec3d &actual,
                    const cv::Vec3d &expected,
                    double tolerance,
                    const std::string &message) {
  requireFiniteVec3(actual, message + " actual");
  requireFiniteVec3(expected, message + " expected");
  std::ostringstream detail;
  detail.precision(17);
  detail << message << " actual=(" << actual[0] << ", " << actual[1] << ", " << actual[2]
         << ") expected=(" << expected[0] << ", " << expected[1] << ", " << expected[2]
         << ") norm_diff=" << norm3(actual - expected) << " tolerance=" << tolerance;
  require(norm3(actual - expected) <= tolerance, detail.str());
}

pye3d::Pye3dInput centeredInput(double confidence) {
  pye3d::Pye3dInput input;
  input.sequence = 42;
  input.timestampSeconds = 10.0;
  input.confidence = confidence;
  input.width = 640;
  input.height = 480;
  input.ellipse.valid = true;
  input.ellipse.cx = 320.0;
  input.ellipse.cy = 240.0;
  input.ellipse.majorRadius = 34.0;
  input.ellipse.minorRadius = 22.0;
  input.ellipse.thetaRadians = 0.0;
  return input;
}

class RecordingLowConfidenceSearch final : public pye3d::Pye3dLowConfidenceSearch {
public:
  pye3d::Pye3dSearchResult search(const cv::Mat &grayFrame,
                                  const pye3d::Pye3dCircle &prediction,
                                  const pye3d::Pye3dCamera &camera,
                                  const pye3d::Pye3dConfig &config) override {
    ++calls;
    sawFrame = !grayFrame.empty();
    lastPrediction = prediction;
    lastCamera = camera;
    lastEyeRadius = config.eyeRadius;

    pye3d::Pye3dSearchResult result;
    result.valid = true;
    result.confidence = 0.6;
    result.circle.center = config.defaultSphereCenter + cv::Vec3d(0.0, 0.0, -config.eyeRadius);
    result.circle.normal = cv::Vec3d(0.0, 0.0, -1.0);
    result.circle.radius = 2.0;
    return result;
  }

  int calls = 0;
  bool sawFrame = false;
  pye3d::Pye3dCircle lastPrediction;
  pye3d::Pye3dCamera lastCamera;
  double lastEyeRadius = 0.0;
};

void testNearestPointUsesReferenceLineIntersection() {
  cv::Vec3d sphereCenter(5.0, 0.0, 20.0);
  double sphereRadius = 10.0;
  cv::Vec3d origin(0.0, 0.0, 0.0);
  cv::Vec3d direction(0.0, 0.0, 5.0);

  std::optional<cv::Vec3d> nearest = pye3d::test_detail::nearestPointOnSphereToLineForTest(
      sphereCenter, sphereRadius, origin, direction);

  require(nearest.has_value(), "intersecting forward ray must produce a point");
  double expectedZ = 20.0 - std::sqrt(sphereRadius * sphereRadius - 25.0);
  requireVecNear(*nearest, cv::Vec3d(0.0, 0.0, expectedZ), 1e-9,
                 "nearest point must use reference line/sphere intersection");
}

void testNearestPointFallsBackWhenRayDoesNotIntersect() {
  cv::Vec3d sphereCenter(0.0, 0.0, 20.0);
  double sphereRadius = 10.0;
  cv::Vec3d origin(0.0, 0.0, 0.0);
  cv::Vec3d direction(5.0, 0.0, 0.0);

  std::optional<cv::Vec3d> nearest = pye3d::test_detail::nearestPointOnSphereToLineForTest(
      sphereCenter, sphereRadius, origin, direction);

  require(nearest.has_value(), "non-intersecting ray must fall back to a radial point");
  requireVecNear(*nearest, cv::Vec3d(0.0, 0.0, 10.0), 1e-9,
                 "non-intersecting ray must preserve radial fallback behavior");
}

void testNearestPointUsesReferenceBackwardIntersection() {
  cv::Vec3d sphereCenter(0.0, 0.0, -20.0);
  double sphereRadius = 10.0;
  cv::Vec3d origin(0.0, 0.0, 0.0);
  cv::Vec3d direction(0.0, 0.0, 1.0);

  std::optional<cv::Vec3d> nearest = pye3d::test_detail::nearestPointOnSphereToLineForTest(
      sphereCenter, sphereRadius, origin, direction);

  require(nearest.has_value(), "reference line intersection must allow negative distances");
  requireVecNear(*nearest, cv::Vec3d(0.0, 0.0, -30.0), 1e-9,
                 "reference nearest point must use min intersection distance even behind origin");
}

void testLowConfidenceWithoutSearchReturnsReferenceNullCircle() {
  pye3d::Pye3dConfig config;
  config.thresholdSwirski = 0.7;
  pye3d::Pye3dDetector detector(pye3d::Pye3dCamera{808.72, 640, 480}, config);

  pye3d::Pye3dInput input = centeredInput(0.25);
  input.grayFrame = cv::Mat::zeros(input.height, input.width, CV_8UC1);
  pye3d::Pye3dResult result = detector.updateAndDetect(input);

  require(result.valid, "low-confidence input without edge-search result must still return a reference null-circle result");
  require(result.status == "ok", "failed low-confidence search must follow pye3d result preparation semantics");
  requireNear(result.confidence, 0.0, 1e-12, "failed low-confidence search must set 3D confidence to zero");
  requireNear(result.circleRadius, -0.03175640034197391, 1e-6,
              "failed low-confidence search must preserve pye3d refraction-corrected null-circle radius");
  requireNear(result.projectedEllipse.cx, 0.0, 1e-12, "null-circle projection center x must be zero");
  requireNear(result.projectedEllipse.cy, 0.0, 1e-12, "null-circle projection center y must be zero");
  requireNear(result.projectedEllipse.majorRadius, 0.0, 1e-12, "null-circle projection major radius must be zero");
  requireNear(result.projectedEllipse.minorRadius, 0.0, 1e-12, "null-circle projection minor radius must be zero");
}

void testLowConfidenceUsesSearchInsteadOfEarlyReject() {
  pye3d::Pye3dConfig config;
  config.thresholdSwirski = 0.7;
  pye3d::Pye3dDetector detector(pye3d::Pye3dCamera{808.72, 640, 480}, config);
  auto search = std::make_shared<RecordingLowConfidenceSearch>();
  detector.setLowConfidenceSearch(search);

  pye3d::Pye3dInput input = centeredInput(0.25);
  input.grayFrame = cv::Mat::zeros(input.height, input.width, CV_8UC1);
  pye3d::Pye3dResult result = detector.updateAndDetect(input);

  require(search->calls == 1, "low-confidence input must query the 3D search path");
  require(search->sawFrame, "low-confidence search must receive the near-eye frame");
  require(result.valid, "valid low-confidence 3D search result must produce a valid gaze");
  require(result.sequence == 42, "result must keep input sequence for stale-result checks");
  require(std::abs(result.timestampSeconds - 10.0) < 1e-12, "result must keep input timestamp");
  require(result.status == "ok", "successful low-confidence search status must be ok");
  requireNear(result.confidence, 0.6, 1e-12, "result confidence must come from 3D search");
}

void testRejectsNanConfidence() {
  pye3d::Pye3dConfig config;
  config.thresholdSwirski = 0.7;
  pye3d::Pye3dDetector detector(pye3d::Pye3dCamera{808.72, 640, 480}, config);

  pye3d::Pye3dResult result =
      detector.updateAndDetect(centeredInput(std::numeric_limits<double>::quiet_NaN()));

  require(!result.valid, "NaN confidence must not produce a valid 3D gaze");
  require(result.status == "invalid_input", "NaN confidence status must be invalid_input");
}

void testDefaultRefractionMatchesReferenceModels() {
  pye3d::Pye3dConfig config;
  pye3d::Pye3dDetector detector(pye3d::Pye3dCamera{808.72, 640, 480}, config);
  auto search = std::make_shared<RecordingLowConfidenceSearch>();
  detector.setLowConfidenceSearch(search);

  pye3d::Pye3dInput input = centeredInput(0.25);
  input.grayFrame = cv::Mat::zeros(input.height, input.width, CV_8UC1);
  pye3d::Pye3dResult result = detector.updateAndDetect(input);

  require(result.valid, "refraction test input must produce a valid result");
  requireVecNear(result.sphereCenter, cv::Vec3d(0.0215643006, 0.0103253089, 41.8818011), 1e-6,
                 "default corrected sphere center must match pye3d reference model");
  requireVecNear(result.circleNormal, cv::Vec3d(-0.000374719568, -0.000159804970, -0.999999917), 1e-6,
                 "default corrected gaze normal must match pye3d reference model");
  requireNear(result.circleRadius, 2.31015891, 1e-6,
              "default corrected pupil radius must match pye3d reference model");
}

void testHighConfidenceProducesFiniteGaze() {
  pye3d::Pye3dConfig config;
  config.thresholdSwirski = 0.7;
  config.thresholdShortTerm = 0.7;
  config.thresholdLongTerm = 0.7;
  config.applyRefractionCorrection = false;
  pye3d::Pye3dDetector detector(pye3d::Pye3dCamera{808.72, 640, 480}, config);

  pye3d::Pye3dInput input = centeredInput(0.99);
  input.ellipse.cx = 310.0;
  input.ellipse.cy = 236.0;
  pye3d::Pye3dResult result = detector.updateAndDetect(input);

  require(result.valid, "high-confidence ellipse must produce a 3D result");
  require(result.status == "ok", "high-confidence result status must be ok");
  requireFiniteVec3(result.circleNormal, "gaze normal");
  requireFiniteVec3(result.circleCenter, "circle center");
  requireFiniteVec3(result.sphereCenter, "sphere center");
  double norm = std::sqrt(result.circleNormal.dot(result.circleNormal));
  require(std::abs(norm - 1.0) < 1e-6, "gaze normal must be normalized");
  require(std::isfinite(result.circleRadius), "circle radius must be finite");
  require(result.circleRadius > 0.0, "circle radius must be positive");
  require(result.diameter3d > 0.0, "3D pupil diameter must be positive");
  require(std::isfinite(result.phi), "phi must be finite");
  require(std::isfinite(result.theta), "theta must be finite");
  require(result.projectedSphere.valid, "projected eye sphere must be populated");
  require(result.projectedEllipse.valid, "projected pupil ellipse must be valid");
}

void testProjectedEllipseKeepsUiMajorAxisAngleConvention() {
  pye3d::Pye3dConfig config;
  config.thresholdSwirski = 0.7;
  config.thresholdShortTerm = 0.7;
  config.thresholdLongTerm = 0.7;
  config.applyRefractionCorrection = false;
  pye3d::Pye3dDetector detector(pye3d::Pye3dCamera{808.72, 640, 480}, config);

  pye3d::Pye3dInput input = centeredInput(0.99);
  input.ellipse.cx = 308.0;
  input.ellipse.cy = 234.0;
  input.ellipse.majorRadius = 36.0;
  input.ellipse.minorRadius = 20.0;
  input.ellipse.thetaRadians = 0.35;

  pye3d::Pye3dResult result = detector.updateAndDetect(input);

  require(result.valid, "tilted high-confidence ellipse must produce a 3D result");
  require(result.projectedEllipse.valid, "tilted 3D projected pupil ellipse must be valid");
  require(result.projectedEllipse.majorRadius >= result.projectedEllipse.minorRadius,
          "projected 3D ellipse must report the larger radius as majorRadius");
  requireNear(result.projectedEllipse.majorRadius,
              input.ellipse.majorRadius,
              1e-4,
              "projected 3D ellipse major radius must stay in the UI major-radius slot");
  requireNear(result.projectedEllipse.minorRadius,
              input.ellipse.minorRadius,
              1e-4,
              "projected 3D ellipse minor radius must stay in the UI minor-radius slot");
  requireEllipseAngleNear(result.projectedEllipse.thetaRadians,
                          input.ellipse.thetaRadians,
                          1e-4,
                          "projected 3D ellipse must use UI/OpenCV major-axis angle convention");
}

void testUiMajorAxisAngleFeedsReferenceInternalEllipseAngle() {
  pye3d::Pye3dConfig config;
  pye3d::Pye3dDetector detector(pye3d::Pye3dCamera{808.72, 640, 480}, config);

  pye3d::Pye3dInput input = centeredInput(0.99);
  input.ellipse.thetaRadians = -0.5 * kPi;

  pye3d::Pye3dResult result = detector.updateAndDetect(input);

  require(result.valid, "UI/OpenCV vertical major-axis ellipse must produce a 3D result");
  requireVecNear(result.sphereCenter,
                 cv::Vec3d(0.021564300621730925, 0.010325308863172882, 41.881801124020214),
                 1e-5,
                 "UI/OpenCV -90 degree major-axis angle must map to pye3d internal 0 degree angle");
  requireVecNear(result.circleCenter,
                 cv::Vec3d(0.017330474759171193, 0.010097309725737321, 31.489497143538554),
                 1e-5,
                 "UI/OpenCV angle conversion must preserve reference pupil circle center");
  requireVecNear(result.circleNormal,
                 cv::Vec3d(-0.00040740008357514337, -0.00002193922722890387, -0.9999999167719177),
                 1e-5,
                 "UI/OpenCV angle conversion must preserve reference pupil circle normal");
  requireNear(result.circleRadius,
              -0.03175640034197391,
              1e-5,
              "UI/OpenCV angle conversion must preserve reference pupil circle radius");
}

void testModelProjectedEllipseKeepsUiMajorAxisAfterUpdates() {
  pye3d::Pye3dConfig config;
  config.thresholdSwirski = 0.7;
  config.thresholdShortTerm = 0.7;
  config.thresholdLongTerm = 0.7;
  config.modelWarmupDuration = 0.0;
  config.applyRefractionCorrection = false;
  pye3d::Pye3dDetector detector(pye3d::Pye3dCamera{808.72, 640, 480}, config);

  pye3d::Pye3dInput lastInput;
  pye3d::Pye3dResult lastResult;
  for (int i = 0; i < 12; ++i) {
    pye3d::Pye3dInput input = centeredInput(0.99);
    input.sequence = i + 1;
    input.timestampSeconds = 20.0 + i * 0.25;
    input.ellipse.cx = 300.0 + i * 4.0;
    input.ellipse.cy = 232.0 + i * 1.5;
    input.ellipse.majorRadius = 36.0 - i * 0.3;
    input.ellipse.minorRadius = 20.0 + i * 0.1;
    input.ellipse.thetaRadians = 0.35 - i * 0.02;
    lastInput = input;
    lastResult = detector.updateAndDetect(input);
  }

  require(lastResult.valid, "updated model must produce a valid projected 3D ellipse");
  require(lastResult.projectedEllipse.valid, "updated model projected pupil ellipse must be valid");
  require(lastResult.projectedEllipse.majorRadius >= lastResult.projectedEllipse.minorRadius,
          "updated model projected 3D ellipse must keep the larger radius as majorRadius");
  requireEllipseAngleNear(lastResult.projectedEllipse.thetaRadians,
                          lastInput.ellipse.thetaRadians,
                          0.35,
                          "updated model projected 3D ellipse must not be perpendicular to the UI 2D ellipse");
}

void testProjectGazeRayUsesImageCoordinates() {
  pye3d::Pye3dResult result;
  result.valid = true;
  result.circleCenter = cv::Vec3d(0.0, 0.0, 40.0);
  result.circleNormal = normalize3(cv::Vec3d(0.25, 0.0, 1.0));

  pye3d::Pye3dGazeRay2d ray =
      pye3d::projectGazeRay(result, pye3d::Pye3dCamera{800.0, 640, 480}, 20.0);

  require(ray.valid, "valid 3D gaze must project to a 2D ray");
  requireNear(ray.startX, 320.0, 1e-9, "gaze ray start x must be centered");
  requireNear(ray.startY, 240.0, 1e-9, "gaze ray start y must be centered");
  require(ray.endX > ray.startX + 50.0, "positive x gaze normal must project rightward");
  requireNear(ray.endY, ray.startY, 1e-9, "zero y gaze normal must preserve vertical image coordinate");
}

void testProjectGazeRayFlipsInwardNormal() {
  pye3d::Pye3dResult result;
  result.valid = true;
  result.sphereCenter = cv::Vec3d(0.0, 0.0, 35.0);
  result.circleCenter = cv::Vec3d(0.0, 0.0, 25.0);
  result.circleNormal = normalize3(cv::Vec3d(0.25, 0.0, 1.0));

  pye3d::Pye3dGazeRay2d ray =
      pye3d::projectGazeRay(result, pye3d::Pye3dCamera{800.0, 640, 480}, 5.0);

  require(ray.valid, "inward 3D gaze normal must still project to a 2D ray");
  requireNear(ray.startX, 320.0, 1e-9, "inward-normal gaze ray start x must be centered");
  requireNear(ray.startY, 240.0, 1e-9, "inward-normal gaze ray start y must be centered");
  require(ray.endX < ray.startX,
          "inward gaze normal must be flipped to the outward sphere direction");
  requireNear(ray.endY, ray.startY, 1e-9, "flipped zero y gaze normal must preserve vertical image coordinate");
}

void testDefaultThresholdsAcceptYoloConfidence() {
  pye3d::Pye3dConfig config;
  config.applyRefractionCorrection = false;
  requireNear(config.thresholdSwirski, 0.65, 1e-12, "default Swirski threshold must accept YOLO confidence");
  requireNear(config.thresholdShortTerm, 0.65, 1e-12, "default short-term threshold must accept YOLO confidence");
  requireNear(config.thresholdLongTerm, 0.65, 1e-12, "default long-term threshold must accept YOLO confidence");
  pye3d::Pye3dDetector detector(pye3d::Pye3dCamera{808.72, 640, 480}, config);

  pye3d::Pye3dInput input = centeredInput(0.66);
  input.ellipse.cx = 310.0;
  input.ellipse.cy = 236.0;
  pye3d::Pye3dResult result = detector.updateAndDetect(input);

  require(result.valid, "default thresholds must return a pye3d result for confidence 0.66 status=" + result.status);
  require(result.status == "ok", "default-threshold result status must be ok");
  requireFiniteVec3(result.sphereCenter, "default-threshold sphere center");
  requireFiniteVec3(result.circleCenter, "default-threshold circle center");
  requireFiniteVec3(result.circleNormal, "default-threshold circle normal");
  requireNear(result.confidence, 0.66, 1e-12,
              "confidence above the 0.65 default threshold must use the high-confidence path");
  require(result.circleRadius > 0.0, "confidence above the 0.65 default threshold must produce a pupil circle");
}

void testRejectsInvalidModelGeometry() {
  pye3d::Pye3dConfig config;
  config.thresholdSwirski = 0.7;
  config.defaultSphereCenter = cv::Vec3d(std::numeric_limits<double>::quiet_NaN(), 0.0, 35.0);
  pye3d::Pye3dDetector detector(pye3d::Pye3dCamera{808.72, 640, 480}, config);

  pye3d::Pye3dResult result = detector.updateAndDetect(centeredInput(0.99));

  require(!result.valid, "invalid model geometry must not produce a valid 3D gaze");
  require(result.status == "invalid_model", "invalid model geometry status must be invalid_model");
}

void testNonUniformTimestampsRemainValid() {
  pye3d::Pye3dConfig config;
  config.thresholdSwirski = 0.7;
  config.thresholdShortTerm = 0.7;
  config.thresholdLongTerm = 0.7;
  config.longTermBinCountHorizontal = 2;
  config.longTermBufferSizePerBin = 2;
  config.longTermForgetObservationCount = 2;
  config.longTermForgetSeconds = 0.0;
  config.modelWarmupDuration = 0.0;
  pye3d::Pye3dDetector detector(pye3d::Pye3dCamera{808.72, 640, 480}, config);

  double times[] = {2.0, 1.0, 1.0, 3.5, 2.7};
  for (int i = 0; i < 5; ++i) {
    pye3d::Pye3dInput input = centeredInput(0.99);
    input.sequence = i + 1;
    input.timestampSeconds = times[i];
    input.ellipse.cx += i * 2.0;
    pye3d::Pye3dResult result = detector.updateAndDetect(input);
    require(result.valid, "non-uniform timestamp input must stay valid");
    require(result.sequence == i + 1, "result sequence must follow processed input");
    require(std::abs(result.timestampSeconds - times[i]) < 1e-12, "result timestamp must follow processed input");
  }
}

void testBinnedStorageUsesReferenceCountAndAgeForgetting() {
  std::vector<double> retained = pye3d::test_detail::binnedObservationTimestampsAfterAddsForTest(
      {0.0, 0.4, 1.2}, 10, 1.0);

  require(retained.size() == 3, "reference storage must not evict by age while below count cap");
  requireNear(retained[0], 0.0, 1e-12, "reference storage must retain oldest below count cap");
  requireNear(retained[1], 0.4, 1e-12, "reference storage must retain middle below count cap");
  requireNear(retained[2], 1.2, 1e-12, "reference storage must retain newest below count cap");

  retained = pye3d::test_detail::binnedObservationTimestampsAfterAddsForTest({0.0, 2.0, 1.1}, 10, 1.0);

  require(retained.size() == 3, "out-of-order insertion must not evict below count cap");
  requireNear(retained[0], 0.0, 1e-12, "out-of-order insertion must retain oldest below count cap");
  requireNear(retained[1], 1.1, 1e-12, "out-of-order insertion must retain sorted middle timestamp");
  requireNear(retained[2], 2.0, 1e-12, "out-of-order insertion must retain sorted newest timestamp");

  retained = pye3d::test_detail::binnedObservationTimestampsAfterAddsForTest({1.0, 2.0}, 2, 0.0);

  require(retained.size() == 2, "reference storage must not evict when count equals cap");
  requireNear(retained[0], 1.0, 1e-12, "count-at-cap storage must retain oldest");
  requireNear(retained[1], 2.0, 1e-12, "count-at-cap storage must retain newest");

  retained = pye3d::test_detail::binnedObservationTimestampsAfterAddsForTest({1.0, 2.0, 3.0}, 2, 0.0);

  require(retained.size() == 2, "reference storage must evict when count exceeds cap and age threshold is met");
  requireNear(retained[0], 2.0, 1e-12, "count-over-cap storage must evict only the oldest");
  requireNear(retained[1], 3.0, 1e-12, "count-over-cap storage must retain newest");
}

void testBinnedStorageUsesReferenceFlattenedIndex() {
  std::int64_t idx = pye3d::test_detail::binnedObservationIndexForTest(10.0, 10.0, 100, 50, 4);

  require(idx == 4, "bin index must match pye3d reference formula x + y * vertical_bin_count");
}

void testModelUpdatesFromMultipleObservations() {
  pye3d::Pye3dConfig config;
  config.thresholdSwirski = 0.7;
  config.thresholdShortTerm = 0.7;
  config.thresholdLongTerm = 0.7;
  config.modelWarmupDuration = 0.0;
  config.applyRefractionCorrection = false;
  pye3d::Pye3dDetector detector(pye3d::Pye3dCamera{808.72, 640, 480}, config);

  pye3d::Pye3dResult last;
  for (int i = 0; i < 12; ++i) {
    pye3d::Pye3dInput input = centeredInput(0.99);
    input.sequence = i + 1;
    input.timestampSeconds = 20.0 + i * 0.25;
    input.ellipse.cx = 300.0 + i * 4.0;
    input.ellipse.cy = 232.0 + i * 1.5;
    input.ellipse.thetaRadians = -0.2 + i * 0.03;
    last = detector.updateAndDetect(input);
  }

  require(last.valid, "model must produce a valid result after multiple observations");
  require(std::isfinite(last.sphereCenter[0]), "sphere center x must be finite");
  require(std::isfinite(last.sphereCenter[1]), "sphere center y must be finite");
  require(std::isfinite(last.sphereCenter[2]), "sphere center z must be finite");
  require(last.sphereCenter[2] > 0.0, "sphere center must remain in front of the camera");
  require(last.modelConfidence > 0.0, "model confidence must be positive for valid fitted output");
  require(norm3(last.sphereCenter - config.defaultSphereCenter) > 1e-6,
          "multiple varied observations must move the sphere center away from the default model");
  requireNear(norm3(last.circleCenter - last.sphereCenter), config.eyeRadius, 1e-5,
              "circle center must remain on the fitted eye sphere");
  cv::Vec3d radial = normalize3(last.circleCenter - last.sphereCenter);
  require(radial.dot(last.circleNormal) > 0.99,
          "circle normal must align with the fitted sphere radial direction");
}

void testFrozenEyeModelChangesOnlyOnRefresh() {
  pye3d::Pye3dConfig config;
  config.thresholdSwirski = 0.7;
  config.thresholdShortTerm = 0.7;
  config.thresholdLongTerm = 0.7;
  config.modelWarmupDuration = 0.0;
  config.applyRefractionCorrection = false;
  pye3d::Pye3dDetector detector(pye3d::Pye3dCamera{808.72, 640, 480}, config);

  pye3d::Pye3dResult beforeFreeze;
  for (int i = 0; i < 12; ++i) {
    pye3d::Pye3dInput input = centeredInput(0.99);
    input.sequence = i + 1;
    input.timestampSeconds = 30.0 + i * 0.25;
    input.ellipse.cx = 280.0 + i * 3.0;
    input.ellipse.cy = 220.0 + i * 1.0;
    input.ellipse.thetaRadians = -0.25 + i * 0.02;
    beforeFreeze = detector.updateAndDetect(input);
  }

  require(beforeFreeze.valid, "eye model must be valid before it is frozen");
  require(detector.freezeEyeModel(), "a fitted eye model must be freezable");
  require(detector.eyeModelFrozen(), "detector must report the frozen state");
  const cv::Vec3d frozenCenter = beforeFreeze.sphereCenter;

  pye3d::Pye3dResult frozenResult;
  for (int i = 0; i < 24; ++i) {
    pye3d::Pye3dInput input = centeredInput(0.99);
    input.sequence = 100 + i;
    input.timestampSeconds = 40.0 + i * 0.25;
    input.ellipse.cx = 350.0 + i * 2.0;
    input.ellipse.cy = 255.0 - i * 0.8;
    input.ellipse.thetaRadians = 0.30 - i * 0.01;
    frozenResult = detector.updateAndDetect(input);
    require(frozenResult.valid, "frozen eye model must continue producing gaze results");
    requireVecNear(frozenResult.sphereCenter, frozenCenter, 1e-12,
                   "sphere center must not change while the eye model is frozen");
  }

  require(detector.refreshEyeModel(), "manual refresh must refit accumulated observations");
  pye3d::Pye3dInput refreshedInput = centeredInput(0.99);
  refreshedInput.sequence = 200;
  refreshedInput.timestampSeconds = 50.0;
  refreshedInput.ellipse.cx = 398.0;
  refreshedInput.ellipse.cy = 236.0;
  refreshedInput.ellipse.thetaRadians = 0.05;
  const pye3d::Pye3dResult refreshed = detector.updateAndDetect(refreshedInput);
  require(refreshed.valid, "refreshed eye model must continue producing gaze results");
  require(norm3(refreshed.sphereCenter - frozenCenter) > 1e-6,
          "sphere center must change only after an explicit refresh");
  require(detector.eyeModelFrozen(), "manual refresh must leave the new eye model frozen");
}

void testStabilizedEyeModelUsesDeadbandAndRateLimit() {
  const cv::Vec3d current(1.0, 2.0, 35.0);
  const cv::Vec3d insideDeadband = current + cv::Vec3d(0.05, 0.0, 0.0);
  requireVecNear(
      pye3d::test_detail::stabilizedSphereCenterForTest(
          current, insideDeadband, 0.15, 0.2, 0.25),
      current,
      1e-12,
      "stable adaptation must ignore model motion inside the deadband");

  const cv::Vec3d moderateShift = current + cv::Vec3d(1.0, 0.0, 0.0);
  requireVecNear(
      pye3d::test_detail::stabilizedSphereCenterForTest(
          current, moderateShift, 0.15, 0.2, 0.25),
      current + cv::Vec3d(0.2, 0.0, 0.0),
      1e-12,
      "stable adaptation must apply only a fraction of a persistent model shift");

  const cv::Vec3d largeShift = current + cv::Vec3d(10.0, 0.0, 0.0);
  requireVecNear(
      pye3d::test_detail::stabilizedSphereCenterForTest(
          current, largeShift, 0.15, 0.2, 0.25),
      current + cv::Vec3d(0.25, 0.0, 0.0),
      1e-12,
      "stable adaptation must cap abrupt model motion");

  const cv::Vec3d calibrationReference(0.0, 0.0, 35.0);
  const cv::Vec3d nearCompensationLimit(1.9, 0.0, 35.0);
  requireVecNear(
      pye3d::test_detail::boundedStabilizedSphereCenterForTest(
          nearCompensationLimit, cv::Vec3d(10.0, 0.0, 35.0),
          calibrationReference, 0.0, 1.0, 0.5, 2.0),
      cv::Vec3d(2.0, 0.0, 35.0),
      1e-12,
      "stable adaptation must remain inside the calibration-model compensation radius");
}

void testStabilizedWarmupDiscardsTransientObservations() {
  pye3d::Pye3dConfig config;
  config.thresholdSwirski = 0.7;
  config.thresholdShortTerm = 0.7;
  config.thresholdLongTerm = 0.7;
  config.modelWarmupDuration = 0.0;
  config.stabilizedModelWarmupDuration = 3.0;
  config.applyRefractionCorrection = false;
  pye3d::Pye3dDetector transientDetector(
      pye3d::Pye3dCamera{808.72, 640, 480}, config);
  pye3d::Pye3dDetector referenceDetector(
      pye3d::Pye3dCamera{808.72, 640, 480}, config);

  pye3d::Pye3dResult transientResult;
  pye3d::Pye3dResult referenceResult;
  for (int i = 0; i < 20; ++i) {
    pye3d::Pye3dInput input = centeredInput(0.99);
    input.sequence = i + 1;
    input.timestampSeconds = 20.0 + i * 0.25;
    input.ellipse.cx = 285.0 + i * 2.5;
    input.ellipse.cy = 222.0 + i * 0.8;
    input.ellipse.thetaRadians = -0.2 + i * 0.02;
    transientResult = transientDetector.updateAndDetect(input);
    referenceResult = referenceDetector.updateAndDetect(input);
  }

  require(transientResult.valid && referenceResult.valid,
          "warmup isolation test needs two fitted eye models");
  require(transientDetector.freezeEyeModel() && referenceDetector.freezeEyeModel(),
          "both fitted eye models must enter calibration freeze");
  require(transientDetector.stabilizeEyeModel() && referenceDetector.stabilizeEyeModel(),
          "both frozen eye models must enter stabilized mode");
  const cv::Vec3d frozenCenter = transientResult.sphereCenter;

  for (int i = 0; i < 12; ++i) {
    pye3d::Pye3dInput transientInput = centeredInput(0.99);
    transientInput.sequence = 100 + i;
    transientInput.timestampSeconds = 30.0 + i * 0.25;
    transientInput.ellipse.cx = 395.0 - i * 1.5;
    transientInput.ellipse.cy = 275.0 + i * 0.5;
    transientInput.ellipse.thetaRadians = 0.35;
    transientResult = transientDetector.updateAndDetect(transientInput);

    pye3d::Pye3dInput referenceInput = centeredInput(0.99);
    referenceInput.sequence = 100 + i;
    referenceInput.timestampSeconds = transientInput.timestampSeconds;
    referenceInput.ellipse.cx = 320.0;
    referenceInput.ellipse.cy = 240.0;
    referenceInput.ellipse.thetaRadians = 0.0;
    referenceResult = referenceDetector.updateAndDetect(referenceInput);

    requireVecNear(transientResult.sphereCenter, frozenCenter, 1e-12,
                   "warmup-only transient must not immediately move the eye model");
    requireVecNear(referenceResult.sphereCenter, frozenCenter, 1e-12,
                   "reference eye model must remain fixed throughout warmup");
    require(!transientResult.calibrationModelSlipWarning &&
                !referenceResult.calibrationModelSlipWarning,
            "warmup observations must not trigger a glasses-slip warning");
  }

  for (int i = 0; i < 24; ++i) {
    pye3d::Pye3dInput input = centeredInput(0.99);
    input.sequence = 200 + i;
    input.timestampSeconds = 33.0 + i * 0.25;
    input.ellipse.cx = 318.0 + i * 0.4;
    input.ellipse.cy = 239.0 - i * 0.15;
    input.ellipse.thetaRadians = -0.03 + i * 0.001;
    transientResult = transientDetector.updateAndDetect(input);
    referenceResult = referenceDetector.updateAndDetect(input);
    requireVecNear(
        transientResult.sphereCenter, referenceResult.sphereCenter, 1e-9,
        "observations seen only during stabilized warmup must not affect later fitting");
  }
}

void testStabilizedEyeModelTracksPersistentSlipAfterWarmup() {
  pye3d::Pye3dConfig config;
  config.thresholdSwirski = 0.7;
  config.thresholdShortTerm = 0.7;
  config.thresholdLongTerm = 0.7;
  config.modelWarmupDuration = 0.0;
  config.stabilizedModelWarmupDuration = 3.0;
  config.stabilizedModelMaxCompensationMm = 0.50;
  config.stabilizedModelSlipWarningThresholdMm = 0.30;
  config.stabilizedModelSlipWarningUpdateCount = 3;
  config.applyRefractionCorrection = false;
  pye3d::Pye3dDetector detector(pye3d::Pye3dCamera{808.72, 640, 480}, config);

  pye3d::Pye3dResult beforeFreeze;
  for (int i = 0; i < 20; ++i) {
    pye3d::Pye3dInput input = centeredInput(0.99);
    input.sequence = i + 1;
    input.timestampSeconds = 20.0 + i * 0.25;
    input.ellipse.cx = 285.0 + i * 2.5;
    input.ellipse.cy = 222.0 + i * 0.8;
    input.ellipse.thetaRadians = -0.2 + i * 0.02;
    beforeFreeze = detector.updateAndDetect(input);
  }

  require(beforeFreeze.valid, "stable adaptation test needs a fitted eye model");
  require(detector.freezeEyeModel(), "fitted model must enter calibration freeze");
  const cv::Vec3d frozenCenter = beforeFreeze.sphereCenter;
  require(detector.stabilizeEyeModel(),
          "frozen calibration model must enter stable post-calibration adaptation");
  require(!detector.eyeModelFrozen(),
          "stable post-calibration adaptation must not report a hard freeze");

  pye3d::Pye3dResult warmupResult;
  for (int i = 0; i < 12; ++i) {
    pye3d::Pye3dInput input = centeredInput(0.99);
    input.sequence = 100 + i;
    input.timestampSeconds = 30.0 + i * 0.25;
    input.ellipse.cx = i == 0 ? 390.0 : 320.0;
    input.ellipse.cy = i == 0 ? 270.0 : 240.0;
    input.ellipse.thetaRadians = i == 0 ? 0.35 : 0.0;
    warmupResult = detector.updateAndDetect(input);
    requireVecNear(warmupResult.sphereCenter, frozenCenter, 1e-12,
                   "transient motion during stable-model warmup must not move the sphere center");
  }

  pye3d::Pye3dResult adaptedResult = warmupResult;
  double largestStepMm = 0.0;
  cv::Vec3d previousCenter = warmupResult.sphereCenter;
  for (int i = 0; i < 64; ++i) {
    pye3d::Pye3dInput input = centeredInput(0.99);
    input.sequence = 200 + i;
    input.timestampSeconds = 34.0 + i * 0.25;
    input.ellipse.cx = 350.0 + i * 0.7;
    input.ellipse.cy = 255.0 - i * 0.25;
    input.ellipse.thetaRadians = 0.30 - i * 0.003;
    adaptedResult = detector.updateAndDetect(input);
    largestStepMm = std::max(largestStepMm,
                             norm3(adaptedResult.sphereCenter - previousCenter));
    previousCenter = adaptedResult.sphereCenter;
  }

  require(adaptedResult.valid, "stable model must keep producing gaze while adapting");
  require(adaptedResult.calibrationReferenceActive,
          "stable model output must identify the calibration eye-model anchor");
  require(norm3(adaptedResult.sphereCenter - frozenCenter) >
              config.stabilizedModelCenterDeadbandMm,
          "persistent post-calibration slip must move the stabilized sphere center");
  require(adaptedResult.calibrationModelOffsetMm <=
              config.stabilizedModelMaxCompensationMm + 1e-9,
          "post-calibration compensation must stay inside the calibration anchor radius");
  require(adaptedResult.calibrationModelCandidateOffsetMm >
              config.stabilizedModelSlipWarningThresholdMm,
          "persistent glasses slip must report its unconstrained model offset");
  require(adaptedResult.calibrationModelSlipWarning,
          "persistent out-of-range glasses slip must latch a warning");
  require(largestStepMm <= config.stabilizedModelMaxStepMm + 1e-9,
          "stable model updates must respect the configured per-update rate limit");

  auto lowConfidenceSearch = std::make_shared<RecordingLowConfidenceSearch>();
  detector.setLowConfidenceSearch(lowConfidenceSearch);
  pye3d::Pye3dInput lowConfidenceInput = centeredInput(0.25);
  lowConfidenceInput.sequence = 300;
  lowConfidenceInput.timestampSeconds = 51.0;
  lowConfidenceInput.grayFrame =
      cv::Mat::zeros(lowConfidenceInput.height, lowConfidenceInput.width, CV_8UC1);
  const pye3d::Pye3dResult lowConfidenceResult =
      detector.updateAndDetect(lowConfidenceInput);
  require(lowConfidenceSearch->calls == 1,
          "stable model must keep the low-confidence search path available");
  const cv::Vec3d predictedSphereCenter =
      lowConfidenceSearch->lastPrediction.center -
      normalize3(lowConfidenceSearch->lastPrediction.normal) * config.eyeRadius;
  requireVecNear(predictedSphereCenter, lowConfidenceResult.sphereCenter, 1e-9,
                 "low-confidence prediction must follow the stabilized long-term sphere center");

  detector.resumeEyeModel();
  pye3d::Pye3dInput resumedInput = centeredInput(0.99);
  resumedInput.sequence = 301;
  resumedInput.timestampSeconds = 52.0;
  const pye3d::Pye3dResult resumedResult = detector.updateAndDetect(resumedInput);
  require(!resumedResult.calibrationReferenceActive &&
              !resumedResult.calibrationModelSlipWarning,
          "leaving stabilized mode must clear the calibration anchor and slip warning");

  require(detector.freezeEyeModel() && detector.stabilizeEyeModel(),
          "a new calibration cycle must establish a fresh eye-model anchor");
  pye3d::Pye3dInput recalibratedInput = centeredInput(0.99);
  recalibratedInput.sequence = 302;
  recalibratedInput.timestampSeconds = 53.0;
  const pye3d::Pye3dResult recalibratedResult =
      detector.updateAndDetect(recalibratedInput);
  require(recalibratedResult.calibrationReferenceActive &&
              !recalibratedResult.calibrationModelSlipWarning,
          "a new calibration anchor must start without the previous slip warning");
}

void testNativeReferenceFixtureSequence() {
  pye3d::Pye3dConfig config;
  config.thresholdSwirski = 0.7;
  config.thresholdShortTerm = 0.8;
  config.thresholdLongTerm = 0.98;
  pye3d::Pye3dDetector detector(pye3d::Pye3dCamera{808.72, 640, 480}, config);

  struct Frame {
    double timestamp;
    double cx;
    double cy;
    double majorRadius;
    double minorRadius;
    double thetaRadians;
    double confidence;
    cv::Vec3d sphereCenter;
    cv::Vec3d circleCenter;
    cv::Vec3d circleNormal;
    double circleRadius;
    double modelConfidence;
  };

  const Frame frames[] = {
      {0.00, 320.0, 240.0, 34.0, 22.0, 0.0, 0.99,
       cv::Vec3d(0.021564300621730925, 0.010325308863172882, 41.881801124020214),
       cv::Vec3d(0.017330474759171193, 0.010097309725737321, 31.489497143538554),
       cv::Vec3d(-0.00040740008357514337, -0.00002193922722890387, -0.9999999167719177),
       -0.03175640034197391, 0.1},
      {0.25, 312.0, 238.0, 33.0, 21.5, -2.0 * kPi / 180.0, 0.99,
       cv::Vec3d(0.340568706857009, 9.930016580880569, 2.463596995170711),
       cv::Vec3d(0.09871272903754688, 0.23415362986721355, -1.2689286003422766),
       cv::Vec3d(-0.023272602316531103, -0.9329848474655466, -0.3591624428877653),
       0.9837764694805888, 0.1},
      {0.50, 304.0, 236.0, 32.0, 21.0, -4.0 * kPi / 180.0, 0.90,
       cv::Vec3d(0.340568706857009, 9.930016580880569, 2.463596995170711),
       cv::Vec3d(0.0030517909382783426, 0.2826519072499938, -1.3853557436211754),
       cv::Vec3d(-0.03247758037695524, -0.9283180985485163, -0.3703656499732738),
       0.9740129306918641, 0.1},
      {0.75, 300.0, 232.0, 31.0, 20.5, -6.0 * kPi / 180.0, 0.99,
       cv::Vec3d(0.13111681068107656, 9.20646348007428, 31.092814083739828),
       cv::Vec3d(-0.5330338360039601, 0.36795123188917067, 25.666986482609317),
       cv::Vec3d(-0.063907925774345, -0.8504862376209128, -0.5221005043482003),
       0.859028651001025, 1.0},
      {1.00, 296.0, 230.0, 30.0, 20.0, -8.0 * kPi / 180.0, 0.99,
       cv::Vec3d(0.1651280858648722, 9.042574967038822, 33.48993538997807),
       cv::Vec3d(-0.6978491683585009, 0.25910733051792434, 28.003044964893654),
       cv::Vec3d(-0.08304002500506476, -0.845189567393951, -0.527976277322745),
       0.9027344043620007, 1.0},
  };

  for (int i = 0; i < static_cast<int>(std::size(frames)); ++i) {
    const Frame &frame = frames[i];
    pye3d::Pye3dInput input = centeredInput(frame.confidence);
    input.sequence = i;
    input.timestampSeconds = frame.timestamp;
    input.ellipse.cx = frame.cx;
    input.ellipse.cy = frame.cy;
    input.ellipse.majorRadius = frame.majorRadius;
    input.ellipse.minorRadius = frame.minorRadius;
    input.ellipse.thetaRadians = frame.thetaRadians;

    pye3d::Pye3dResult result = detector.updateAndDetect(input);

    require(result.valid, "native reference fixture row must produce a valid C++ result");
    requireVecNear(result.sphereCenter, frame.sphereCenter, 1e-5,
                   "sphere center must match native pye3d fixture");
    requireVecNear(result.circleCenter, frame.circleCenter, 1e-5,
                   "circle center must match native pye3d fixture");
    requireVecNear(result.circleNormal, frame.circleNormal, 1e-5,
                   "circle normal must match native pye3d fixture");
    requireNear(result.circleRadius, frame.circleRadius, 1e-5,
                "circle radius must match native pye3d fixture");
    requireNear(result.modelConfidence, frame.modelConfidence, 1e-12,
                "model confidence must match native pye3d fixture");
  }
}

void testReferenceAllowsFiniteNegativeZSphereEstimate() {
  cv::Vec3d estimate = pye3d::test_detail::finiteNegativeZSphereEstimateForTest();

  requireVecNear(estimate, cv::Vec3d(1.0, 2.0, -3.0), 1e-12,
                 "finite negative-z sphere estimates must be preserved like pye3d reference");
}

void testDefaultSlipWarningThresholdIsFourMillimeters() {
  const pye3d::Pye3dConfig config;
  requireNear(config.stabilizedModelSlipWarningThresholdMm, 4.0, 1e-12,
              "default stabilized eye-model slip warning threshold must be 4 mm");
}

} // namespace

int main() {
  try {
    testNearestPointUsesReferenceLineIntersection();
    testNearestPointFallsBackWhenRayDoesNotIntersect();
    testNearestPointUsesReferenceBackwardIntersection();
    testLowConfidenceWithoutSearchReturnsReferenceNullCircle();
    testLowConfidenceUsesSearchInsteadOfEarlyReject();
    testRejectsNanConfidence();
    testDefaultRefractionMatchesReferenceModels();
    testHighConfidenceProducesFiniteGaze();
    testProjectedEllipseKeepsUiMajorAxisAngleConvention();
    testUiMajorAxisAngleFeedsReferenceInternalEllipseAngle();
    testModelProjectedEllipseKeepsUiMajorAxisAfterUpdates();
    testProjectGazeRayUsesImageCoordinates();
    testProjectGazeRayFlipsInwardNormal();
    testDefaultThresholdsAcceptYoloConfidence();
    testRejectsInvalidModelGeometry();
    testNonUniformTimestampsRemainValid();
    testBinnedStorageUsesReferenceCountAndAgeForgetting();
    testBinnedStorageUsesReferenceFlattenedIndex();
    testModelUpdatesFromMultipleObservations();
    testFrozenEyeModelChangesOnlyOnRefresh();
    testStabilizedEyeModelUsesDeadbandAndRateLimit();
    testStabilizedWarmupDiscardsTransientObservations();
    testStabilizedEyeModelTracksPersistentSlipAfterWarmup();
    testNativeReferenceFixtureSequence();
    testReferenceAllowsFiniteNegativeZSphereEstimate();
    testDefaultSlipWarningThresholdIsFourMillimeters();
  } catch (const std::exception &ex) {
    std::cerr << "pye3d_core_tests failed: " << ex.what() << '\n';
    return 1;
  }
  std::cout << "pye3d_core_tests passed\n";
  return 0;
}
