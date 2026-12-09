#include "calibration_targets.h"
#include "screen_target_detection_gate.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <limits>
#include <vector>

#include <QtGui/QPainter>

namespace {

void require(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    std::exit(1);
  }
}

void requireNear(double actual, double expected, double tolerance, const char *message) {
  require(std::abs(actual - expected) <= tolerance, message);
}

double drawEtCapMarker(QImage *image, const QPointF &center) {
  const double baseRadius = etcap::kCalibrationMarkerBaseRadiusScreenScale *
                            std::min(image->width(), image->height());
  QPainter painter(image);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setPen(Qt::NoPen);
  painter.setBrush(QColor(etcap::kCalibrationMarkerRingColor));
  painter.drawEllipse(center, baseRadius * etcap::kCalibrationMarkerOuterRadiusScale,
                      baseRadius * etcap::kCalibrationMarkerOuterRadiusScale);
  painter.setBrush(QColor(etcap::kCalibrationMarkerBackgroundColor));
  painter.drawEllipse(center, baseRadius * etcap::kCalibrationMarkerCutoutRadiusScale,
                      baseRadius * etcap::kCalibrationMarkerCutoutRadiusScale);
  painter.setBrush(QColor(etcap::kCalibrationMarkerCenterColor));
  painter.drawEllipse(center, baseRadius * etcap::kCalibrationMarkerDotRadiusScale,
                      baseRadius * etcap::kCalibrationMarkerDotRadiusScale);
  painter.end();
  return baseRadius * etcap::kCalibrationMarkerOuterRadiusScale;
}

void testNinePointGrid() {
  const auto &points = etcap::CalibrationGrid::screenNinePoints();
  require(points.size() == 9, "screen calibration must contain nine points");
  require(points.front() == QPointF(0.5, 0.5), "screen calibration must start at center");
  require(points.at(1) == QPointF(0.1, 0.1), "screen calibration must use a ten percent inset");
}

void testScreenTargetRecognition() {
  QImage image(640, 480, QImage::Format_RGB32);
  image.fill(QColor(etcap::kCalibrationMarkerBackgroundColor));
  const double expectedRadius = drawEtCapMarker(&image, QPointF(320.0, 240.0));

  const QColor centerPixel = image.pixelColor(320, 240);
  const QColor ringPixel =
      image.pixelColor(qRound(320.0 + expectedRadius * 0.80), 240);
  require(centerPixel.red() > 220 && centerPixel.green() < 80 &&
              centerPixel.blue() < 90,
          "calibration marker center must be red");
  require(ringPixel.red() > 220 && ringPixel.green() > 220 &&
              ringPixel.blue() > 220,
          "calibration marker outer ring must remain white");

  const etcap::CalibrationTarget target = etcap::detectScreenTarget(image);
  require(target.valid,
          "white-ring/red-center calibration marker should be detected");
  requireNear(target.center.x(), 320.0, 2.0, "detected concentric marker x");
  requireNear(target.center.y(), 240.0, 2.0, "detected concentric marker y");
  requireNear(target.radiusPx, expectedRadius, 3.0, "detected concentric marker radius");
}

void testScreenTargetRejectsPlainBrightDisk() {
  QImage image(640, 480, QImage::Format_RGB32);
  image.fill(QColor(etcap::kCalibrationMarkerBackgroundColor));
  QPainter painter(&image);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setPen(Qt::NoPen);
  painter.setBrush(QColor("#f0f0f0"));
  painter.drawEllipse(QPointF(320.0, 240.0), 20.0, 20.0);
  painter.end();

  require(!etcap::detectScreenTarget(image).valid,
          "a plain bright disk must not pass the concentric marker detector");
}

void testScreenTargetDetectionGate() {
  etcap::ScreenTargetDetectionGate gate;
  require(gate.shouldDetect(1, 0.00), "first stable scene frame must be detected");
  require(!gate.shouldDetect(1, 0.20), "one scene frame must not be detected twice");
  require(!gate.shouldDetect(2, 0.05), "recognition must be throttled to 10 Hz");
  require(gate.shouldDetect(3, 0.10), "a new frame at the 10 Hz boundary must be detected");
  gate.reset();
  require(gate.shouldDetect(3, 0.11), "reset after unstable ROI must admit the current frame");
}

void testUnusableEyesDoNotConsumeTargetDetectionWindow() {
  etcap::ScreenTargetDetectionGate gate;
  require(!gate.shouldDetect(101, 3.000, false),
          "do not spend a target detection slot when eyes cannot provide a fresh usable sample");
  require(gate.shouldDetect(102, 3.033, true),
          "the first usable eyes must admit the next scene frame without waiting 100 ms");
  require(!gate.shouldDetect(103, 3.066, true),
          "actual target recognition must still be limited to 10 Hz");
}

etcap::CalibrationPointGateInput validBinocularGateInput() {
  etcap::CalibrationPointGateInput input;
  input.binocularMode = true;
  input.targetValid = true;
  input.targetCurrent = true;
  input.leftEyeRoiStable = true;
  input.leftEye3dValid = true;
  input.rightEyeRoiStable = true;
  input.rightEye3dValid = true;
  input.pairCurrent = true;
  input.sceneSequence = 100;
  input.leftEyeSequence = 200;
  input.rightEyeSequence = 300;
  input.sceneTimestampSeconds = 10.0;
  input.leftEyeTimestampSeconds = 10.060;
  input.rightEyeTimestampSeconds = 10.065;
  input.lastAcceptedSceneSequence = std::numeric_limits<std::uint32_t>::max();
  input.lastAcceptedLeftEyeSequence = std::numeric_limits<std::uint32_t>::max();
  input.lastAcceptedRightEyeSequence = std::numeric_limits<std::uint32_t>::max();
  input.acceptedBinocularPairCount = 0;
  return input;
}

void testBinocularPointGateAcceptsEitherStableRoiAndRequiresBothEyes3d() {
  auto leftStable = validBinocularGateInput();
  leftStable.rightEyeRoiStable = false;
  require(etcap::evaluateCalibrationPointGate(leftStable).acceptSample,
          "binocular calibration must accept a stable left ROI when the right ROI is unstable");

  auto rightStable = validBinocularGateInput();
  rightStable.leftEyeRoiStable = false;
  require(etcap::evaluateCalibrationPointGate(rightStable).acceptSample,
          "binocular calibration must accept a stable right ROI when the left ROI is unstable");

  auto neitherStable = validBinocularGateInput();
  neitherStable.leftEyeRoiStable = false;
  neitherStable.rightEyeRoiStable = false;
  require(!etcap::evaluateCalibrationPointGate(neitherStable).acceptSample,
          "binocular calibration must reject a sample when neither near-eye ROI is stable");

  auto left3dInvalid = validBinocularGateInput();
  left3dInvalid.leftEye3dValid = false;
  require(!etcap::evaluateCalibrationPointGate(left3dInvalid).acceptSample,
          "binocular calibration must still require valid left-eye 3D gaze");

  auto right3dInvalid = validBinocularGateInput();
  right3dInvalid.rightEye3dValid = false;
  require(!etcap::evaluateCalibrationPointGate(right3dInvalid).acceptSample,
          "binocular calibration must still require valid right-eye 3D gaze");
}

void testBinocularPointGateDoesNotRequireMatcherCurrentPair() {
  auto input = validBinocularGateInput();
  input.pairCurrent = false;
  require(etcap::evaluateCalibrationPointGate(input).acceptSample,
          "ET-CAP-style switching must not depend on the binocular matcher current-pair gate");
}

void testBinocularPairCanTrailLatestProcessorResultsByOneFrame() {
  require(etcap::calibrationBinocularPairNearLatestEyeResults(
              9.967, 10.000, 10.000, 10.033),
          "a Pupil Labs pair may legitimately contain the preceding frame from either eye");
  require(!etcap::calibrationBinocularPairNearLatestEyeResults(
              9.850, 10.000, 10.000, 10.033),
          "a pair older than the bounded processor lag must not be treated as current");
  require(!etcap::calibrationBinocularPairNearLatestEyeResults(
              std::numeric_limits<double>::quiet_NaN(), 10.000, 10.000, 10.033),
          "non-finite pair timing must not be treated as current");
}

void testBinocularPointGateRejectsReusedSequences() {
  for (int reusedSequence = 0; reusedSequence < 3; ++reusedSequence) {
    auto input = validBinocularGateInput();
    if (reusedSequence == 0) {
      input.lastAcceptedSceneSequence = input.sceneSequence;
    } else if (reusedSequence == 1) {
      input.lastAcceptedLeftEyeSequence = input.leftEyeSequence;
    } else {
      input.lastAcceptedRightEyeSequence = input.rightEyeSequence;
    }
    require(!etcap::evaluateCalibrationPointGate(input).acceptSample,
            "binocular calibration must reject a reused scene or eye sequence");
  }
}

void testBinocularPointGateDoesNotUseEyeSceneTimingAsASwitchGate() {
  auto inferenceDelayed = validBinocularGateInput();
  inferenceDelayed.leftEyeTimestampSeconds = 9.700;
  inferenceDelayed.rightEyeTimestampSeconds = 9.735;
  require(etcap::evaluateCalibrationPointGate(inferenceDelayed).acceptSample,
          "a synchronized binocular pair may trail the latest scene frame by GPU inference latency");

  auto stale = validBinocularGateInput();
  stale.leftEyeTimestampSeconds = 9.475;
  stale.rightEyeTimestampSeconds = 9.500;
  require(etcap::evaluateCalibrationPointGate(stale).acceptSample,
          "ET-CAP-style switching must tolerate processor latency relative to the scene frame");

  auto leftLate = validBinocularGateInput();
  leftLate.leftEyeTimestampSeconds = 10.125;
  require(etcap::evaluateCalibrationPointGate(leftLate).acceptSample,
          "ET-CAP-style switching must not gate on the left-eye/scene time delta");

  auto rightLate = validBinocularGateInput();
  rightLate.leftEyeTimestampSeconds = 10.060;
  rightLate.rightEyeTimestampSeconds = 10.125;
  require(etcap::evaluateCalibrationPointGate(rightLate).acceptSample,
          "ET-CAP-style switching must not gate on the right-eye/scene time delta");
}

void testBinocularPointGateAdvancesOnlyOnFifthFreshPair() {
  for (int acceptedCount = 0; acceptedCount < 5; ++acceptedCount) {
    auto input = validBinocularGateInput();
    input.sceneSequence += static_cast<std::uint32_t>(acceptedCount);
    input.leftEyeSequence += static_cast<std::uint32_t>(acceptedCount);
    input.rightEyeSequence += static_cast<std::uint32_t>(acceptedCount);
    input.acceptedBinocularPairCount = acceptedCount;
    const auto decision = etcap::evaluateCalibrationPointGate(input);
    require(decision.acceptSample,
            "each of the five fresh synchronized pairs must be accepted");
    require(decision.advancePoint == (acceptedCount == 4),
            "a binocular calibration point may advance only after accepting sample five");
  }
}

void testMonocularPointGateKeepsPreviousRequirements() {
  auto first = validBinocularGateInput();
  first.binocularMode = false;
  first.rightEyeRoiStable = false;
  first.rightEye3dValid = false;
  first.pairCurrent = false;
  first.acceptedMonocularSampleCount = 0;
  const auto firstDecision = etcap::evaluateCalibrationPointGate(first);
  require(firstDecision.acceptSample && !firstDecision.advancePoint,
          "monocular calibration must ignore right-eye and binocular-pair state");

  auto unstable = first;
  unstable.leftEyeRoiStable = false;
  require(!etcap::evaluateCalibrationPointGate(unstable).acceptSample,
          "monocular calibration must require its near-eye ROI to be stable");

  auto reused = first;
  reused.lastAcceptedLeftEyeSequence = reused.leftEyeSequence;
  require(!etcap::evaluateCalibrationPointGate(reused).acceptSample,
          "monocular calibration must keep rejecting a reused left-eye sequence");

  auto late = first;
  late.leftEyeTimestampSeconds = 10.125;
  require(etcap::evaluateCalibrationPointGate(late).acceptSample,
          "ET-CAP-style monocular switching must not use an eye-to-scene time gate");

  auto fifth = first;
  fifth.sceneSequence = 104;
  fifth.leftEyeSequence = 204;
  fifth.sceneTimestampSeconds = 10.100;
  fifth.leftEyeTimestampSeconds = 10.105;
  fifth.acceptedMonocularSampleCount = 4;
  const auto fifthDecision = etcap::evaluateCalibrationPointGate(fifth);
  require(fifthDecision.acceptSample && fifthDecision.advancePoint,
          "monocular calibration must advance only on its fifth legal sample");
}

void testCalibrationPointTransitionResetsBeforeShowingNextPoint() {
  std::vector<int> calls;
  etcap::runCalibrationPointTransition(
      [&calls] { calls.push_back(1); },
      [&calls] { calls.push_back(2); });
  require(calls == std::vector<int>({1, 2}),
          "calibration point transition must reset tracking before showing the next point");
}

void testSixteenPointGrid() {
  const auto points = etcap::CalibrationGrid::screenSixteenPoints(QSize(1920, 1080));
  require(points.size() == 16, "sixteen-point calibration grid must have 16 points");
  require(points.front().x() > 0.02 && points.front().x() < 0.10,
          "sixteen-point grid outer-left margin should match 2% edge gap + outer radius");
  require(points.back().x() > 0.90 && points.back().x() < 0.98,
          "sixteen-point grid outer-right margin should be symmetric");
  require(std::abs(points[0].y() - points[3].y()) < 1e-6 &&
              std::abs(points[0].x() - points[12].x()) < 1e-6,
          "sixteen-point grid must align in 4x4 rows and columns");
}

void testCalibrationPointProgressKeepsSavedSamplesOnEarlyStatus() {
  std::array<int, etcap::kCalibrationPointCount> savedSamples = {};
  savedSamples[3] = 1;
  savedSamples[15] = 3;
  require(etcap::calibrationPointSampleCount(savedSamples, 4) == 1 &&
              etcap::calibrationPointSampleCount(savedSamples, 16) == 3,
          "early calibration status must keep the current point's saved sample count");
  require(etcap::calibrationPointSampleCount(savedSamples, 0) == 0 &&
              etcap::calibrationPointSampleCount(savedSamples, 17) == 0,
          "calibration progress lookup must reject out-of-range point indices safely");
}

} // namespace

int main() {
  testNinePointGrid();
  testSixteenPointGrid();
  testScreenTargetRecognition();
  testScreenTargetRejectsPlainBrightDisk();
  testScreenTargetDetectionGate();
  testUnusableEyesDoNotConsumeTargetDetectionWindow();
  testBinocularPointGateAcceptsEitherStableRoiAndRequiresBothEyes3d();
  testBinocularPointGateDoesNotRequireMatcherCurrentPair();
  testBinocularPairCanTrailLatestProcessorResultsByOneFrame();
  testBinocularPointGateRejectsReusedSequences();
  testBinocularPointGateDoesNotUseEyeSceneTimingAsASwitchGate();
  testBinocularPointGateAdvancesOnlyOnFifthFreshPair();
  testMonocularPointGateKeepsPreviousRequirements();
  testCalibrationPointTransitionResetsBeforeShowingNextPoint();
  testCalibrationPointProgressKeepsSavedSamplesOnEarlyStatus();
  std::cout << "calibration target tests passed\n";
  return 0;
}
