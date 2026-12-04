#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <limits>

#include <QtCore/QPointF>
#include <QtCore/QString>
#include <QtGui/QImage>

#include "calibration_requirements.h"

namespace etcap {

struct CalibrationTarget {
  bool valid = false;
  QPointF center;
  double radiusPx = 0.0;
  double confidence = 0.0;
  QString detail;
};

constexpr double kCalibrationEyeSceneMaxDeltaSeconds = 0.100;
constexpr double kCalibrationBinocularPairMaxAgeSeconds = 0.500;
constexpr double kCalibrationBinocularPairLatestEyeMaxDeltaSeconds = 0.100;
inline constexpr double kCalibrationOuterEdgeGap = 0.02;
inline constexpr double kCalibrationMarkerBaseRadiusScreenScale = 0.024;
inline constexpr double kCalibrationMarkerOuterRadiusScale = 1.60;
inline constexpr double kCalibrationMarkerCutoutRadiusScale = 0.98;
inline constexpr double kCalibrationMarkerDotRadiusScale = 0.40;
inline constexpr const char *kCalibrationMarkerBackgroundColor = "#262626";
inline constexpr const char *kCalibrationMarkerRingColor = "#f0f0f0";
inline constexpr const char *kCalibrationMarkerCenterColor = "#ee2631";

[[nodiscard]] bool calibrationBinocularPairNearLatestEyeResults(
    double leftPairTimestampSeconds, double rightPairTimestampSeconds,
    double latestLeftEyeTimestampSeconds, double latestRightEyeTimestampSeconds);

struct CalibrationPointGateInput {
  bool binocularMode = false;
  bool targetValid = false;
  bool targetCurrent = false;
  bool leftEyeRoiStable = false;
  bool leftEye3dValid = false;
  bool rightEyeRoiStable = false;
  bool rightEye3dValid = false;
  bool pairCurrent = false;
  std::uint32_t sceneSequence = 0;
  std::uint32_t leftEyeSequence = 0;
  std::uint32_t rightEyeSequence = 0;
  std::uint32_t lastAcceptedSceneSequence = std::numeric_limits<std::uint32_t>::max();
  std::uint32_t lastAcceptedLeftEyeSequence = std::numeric_limits<std::uint32_t>::max();
  std::uint32_t lastAcceptedRightEyeSequence = std::numeric_limits<std::uint32_t>::max();
  double sceneTimestampSeconds = 0.0;
  double leftEyeTimestampSeconds = 0.0;
  double rightEyeTimestampSeconds = 0.0;
  int acceptedMonocularSampleCount = 0;
  int acceptedBinocularPairCount = 0;
};

enum class CalibrationPointGateRejection {
  None,
  TargetUnavailable,
  EyeRoiUnstable,
  LeftEyeInvalid,
  RightEyeInvalid,
  PairNotCurrent,
  SequenceReused,
  TimestampInvalid,
  EyeSceneTimeDeltaExceeded,
  PointComplete
};

struct CalibrationPointGateDecision {
  bool acceptSample = false;
  bool advancePoint = false;
  CalibrationPointGateRejection rejection = CalibrationPointGateRejection::None;
};

[[nodiscard]] CalibrationPointGateDecision
evaluateCalibrationPointGate(const CalibrationPointGateInput &input);

[[nodiscard]] int calibrationPointSampleCount(
    const std::array<int, kCalibrationPointCount> &savedSamples,
    int pointIndex);
void runCalibrationPointTransition(const std::function<void()> &resetTracking,
                                   const std::function<void()> &showNextPoint);

class CalibrationGrid {
public:
  [[nodiscard]] static const std::array<QPointF, 9> &screenNinePoints();
  [[nodiscard]] static std::array<QPointF, 16> screenSixteenPoints(
      const QSize &screenSize = QSize(1920, 1080));
};

[[nodiscard]] CalibrationTarget detectScreenTarget(const QImage &sceneImage);

} // namespace etcap
