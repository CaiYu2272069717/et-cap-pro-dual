#include "calibration_targets.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
#include <vector>

#include <opencv2/core.hpp>
#if __has_include(<opencv2/geometry/2d.hpp>)
#include <opencv2/geometry/2d.hpp>
#endif
#include <opencv2/imgproc.hpp>

namespace etcap {
namespace {

constexpr double kPi = 3.14159265358979323846;

CalibrationPointGateDecision rejectPoint(CalibrationPointGateRejection rejection) {
  CalibrationPointGateDecision decision;
  decision.rejection = rejection;
  return decision;
}

struct CircleMarkerDetection {
  bool valid = false;
  QPointF center;
  double outerRadius = 0.0;
  double dotRadius = 0.0;
  double score = 0.0;
  int candidateCount = 0;
};

class CircleMarkerDetector final {
private:
  struct CircleContourCandidate {
    int index = -1;
    cv::Point2f center;
    float radius = 0.0F;
    double circularity = 0.0;
  };

  static double clamp01(double value) {
    return std::clamp(value, 0.0, 1.0);
  }

  static double ratioScore(double ratio, double target) {
    if (target <= 0.0) {
      return 0.0;
    }
    return clamp01(1.0 - std::abs(ratio - target) / target);
  }

  static double meanInCircle(const cv::Mat &gray, const cv::Point2f &center,
                             double radius) {
    radius = std::max(1.0, radius);
    cv::Mat mask = cv::Mat::zeros(gray.size(), CV_8UC1);
    cv::circle(mask, center, static_cast<int>(std::round(radius)), cv::Scalar(255),
               cv::FILLED, cv::LINE_AA);
    return cv::mean(gray, mask)[0];
  }

  static double meanInAnnulus(const cv::Mat &gray, const cv::Point2f &center,
                              double innerRadius, double outerRadius) {
    outerRadius = std::max(1.0, outerRadius);
    innerRadius = std::clamp(innerRadius, 0.0, outerRadius - 1.0);
    cv::Mat mask = cv::Mat::zeros(gray.size(), CV_8UC1);
    cv::circle(mask, center, static_cast<int>(std::round(outerRadius)),
               cv::Scalar(255), cv::FILLED, cv::LINE_AA);
    if (innerRadius > 0.0) {
      cv::circle(mask, center, static_cast<int>(std::round(innerRadius)),
                 cv::Scalar(0), cv::FILLED, cv::LINE_AA);
    }
    return cv::mean(gray, mask)[0];
  }

  static std::vector<int> nestedCandidates(int parent,
                                           const std::vector<cv::Vec4i> &hierarchy,
                                           int maxDepth) {
    std::vector<int> result;
    if (parent < 0 || parent >= static_cast<int>(hierarchy.size()) || maxDepth <= 0) {
      return result;
    }
    std::vector<std::pair<int, int>> stack;
    for (int child = hierarchy[parent][2]; child >= 0; child = hierarchy[child][0]) {
      stack.push_back({child, 1});
    }
    while (!stack.empty()) {
      const auto [index, depth] = stack.back();
      stack.pop_back();
      result.push_back(index);
      if (depth >= maxDepth || index < 0 || index >= static_cast<int>(hierarchy.size())) {
        continue;
      }
      for (int child = hierarchy[index][2]; child >= 0; child = hierarchy[child][0]) {
        stack.push_back({child, depth + 1});
      }
    }
    return result;
  }

  static void evaluateNestedContours(const cv::Mat &gray, const cv::Mat &binary,
                                     double minRadius, double maxRadius, double minArea,
                                     CircleMarkerDetection *best, double *bestScore,
                                     int *candidateCount) {
    std::vector<std::vector<cv::Point>> contours;
    std::vector<cv::Vec4i> hierarchy;
    cv::findContours(binary, contours, hierarchy, cv::RETR_TREE,
                     cv::CHAIN_APPROX_TC89_KCOS);
    if (hierarchy.empty()) {
      return;
    }

    std::vector<CircleContourCandidate> candidates(contours.size());
    std::vector<bool> valid(contours.size(), false);
    for (int index = 0; index < static_cast<int>(contours.size()); ++index) {
      const std::vector<cv::Point> &contour = contours[index];
      if (contour.size() < 5) {
        continue;
      }
      const double area = std::abs(cv::contourArea(contour));
      if (area < minArea) {
        continue;
      }
      const double perimeter = cv::arcLength(contour, true);
      if (perimeter <= 0.0) {
        continue;
      }
      const cv::RotatedRect ellipse = cv::fitEllipse(contour);
      const double major = std::max(ellipse.size.width, ellipse.size.height);
      const double minor = std::min(ellipse.size.width, ellipse.size.height);
      if (major <= 0.0 || minor <= 0.0) {
        continue;
      }
      const double radius = 0.25 * (major + minor);
      if (!std::isfinite(ellipse.center.x) || !std::isfinite(ellipse.center.y) ||
          !std::isfinite(radius) || radius < minRadius || radius > maxRadius ||
          ellipse.center.x < 0.0F || ellipse.center.y < 0.0F ||
          ellipse.center.x >= gray.cols || ellipse.center.y >= gray.rows) {
        continue;
      }
      const double circularity = minor / major;
      if (circularity < 0.35) {
        continue;
      }
      candidates[index] =
          CircleContourCandidate{index, ellipse.center, static_cast<float>(radius), circularity};
      valid[index] = true;
      ++(*candidateCount);
    }

    const double minDimension = static_cast<double>(std::min(gray.cols, gray.rows));
    const double targetRingRatio =
        kCalibrationMarkerOuterRadiusScale / kCalibrationMarkerCutoutRadiusScale;
    const double targetDotRatio =
        kCalibrationMarkerOuterRadiusScale / kCalibrationMarkerDotRadiusScale;
    const auto updateBest = [&](const CircleContourCandidate &outer,
                                const CircleContourCandidate &middle,
                                const CircleContourCandidate &dot) {
      const double outerDotDistance = cv::norm(outer.center - dot.center);
      const double outerMiddleDistance = cv::norm(outer.center - middle.center);
      const double maxCenterDistance =
          std::max(5.0, static_cast<double>(outer.radius) * 0.22);
      if (outerDotDistance > maxCenterDistance || outerMiddleDistance > maxCenterDistance) {
        return;
      }

      const cv::Point2f center =
          (outer.center + middle.center + dot.center) * (1.0F / 3.0F);
      const double ringMean =
          meanInAnnulus(gray, center, dot.radius * 1.25, middle.radius * 0.88);
      const double outerMean =
          meanInAnnulus(gray, center, middle.radius * 1.05, outer.radius * 0.92);
      const double dotMean = meanInCircle(gray, center, dot.radius * 0.75);
      if (outerMean <= ringMean + 3.0 || dotMean <= ringMean + 3.0) {
        return;
      }

      const double alignmentScore =
          clamp01(1.0 - (outerDotDistance + outerMiddleDistance) /
                            (2.0 * maxCenterDistance));
      const double sizeScore =
          clamp01(static_cast<double>(outer.radius) / (minDimension * 0.055));
      const double brightnessScore = clamp01((outerMean - ringMean) / 70.0) +
                                     clamp01((dotMean - ringMean) / 70.0);
      const double ringRatio = outer.radius / middle.radius;
      const double dotRatio = outer.radius / dot.radius;
      const double score =
          2.2 * alignmentScore + 0.4 * sizeScore + 0.7 * brightnessScore +
          outer.circularity + 0.6 * dot.circularity +
          1.2 * ratioScore(ringRatio, targetRingRatio) +
          1.0 * ratioScore(dotRatio, targetDotRatio) + 0.8 * middle.circularity;

      if (score > *bestScore) {
        best->valid = true;
        best->center = QPointF(center.x, center.y);
        best->outerRadius = outer.radius;
        best->dotRadius = dot.radius;
        best->score = score;
        *bestScore = score;
      }
    };

    for (int outerIndex = 0; outerIndex < static_cast<int>(candidates.size());
         ++outerIndex) {
      if (!valid[outerIndex]) {
        continue;
      }
      const CircleContourCandidate &outer = candidates[outerIndex];
      for (int middleIndex : nestedCandidates(outer.index, hierarchy, 2)) {
        if (middleIndex < 0 || middleIndex >= static_cast<int>(candidates.size()) ||
            !valid[middleIndex]) {
          continue;
        }
        const CircleContourCandidate &middle = candidates[middleIndex];
        if (outer.radius <= middle.radius) {
          continue;
        }
        const double ringRatio = outer.radius / middle.radius;
        if (ringRatio <= 1.2 || ringRatio >= 2.0) {
          continue;
        }
        for (int dotIndex : nestedCandidates(middle.index, hierarchy, 2)) {
          if (dotIndex < 0 || dotIndex >= static_cast<int>(candidates.size()) ||
              !valid[dotIndex]) {
            continue;
          }
          const CircleContourCandidate &dot = candidates[dotIndex];
          if (middle.radius <= dot.radius) {
            continue;
          }
          const double dotRatio = outer.radius / dot.radius;
          if (dotRatio <= 2.5 || dotRatio >= 6.0) {
            continue;
          }
          updateBest(outer, middle, dot);
        }
      }
    }
  }

public:
  static CircleMarkerDetection detect(const QImage &sceneImage) {
    CircleMarkerDetection best;
    const QImage grayImage = sceneImage.convertToFormat(QImage::Format_Grayscale8);
    if (grayImage.isNull()) {
      return best;
    }
    const cv::Mat gray(grayImage.height(), grayImage.width(), CV_8UC1,
                       const_cast<uchar *>(grayImage.constBits()), grayImage.bytesPerLine());
    const double minDimension = static_cast<double>(std::min(gray.cols, gray.rows));
    const double minRadius = std::max(4.0, minDimension * 0.004);
    const double maxRadius = std::max(minRadius + 1.0, minDimension * 0.25);
    const double minArea = kPi * minRadius * minRadius * 0.15;

    cv::Mat blurred;
    cv::GaussianBlur(gray, blurred, cv::Size(5, 5), 0.0);
    double bestScore = -std::numeric_limits<double>::infinity();
    int candidateCount = 0;
    for (double adaptiveConstant : {36.0, 18.0, 3.0}) {
      cv::Mat binary;
      cv::adaptiveThreshold(blurred, binary, 255.0, cv::ADAPTIVE_THRESH_GAUSSIAN_C,
                            cv::THRESH_BINARY, 29, adaptiveConstant);
      evaluateNestedContours(gray, binary, minRadius, maxRadius, minArea, &best,
                             &bestScore, &candidateCount);
    }
    best.candidateCount = candidateCount;
    return best;
  }
};

} // namespace

bool calibrationBinocularPairNearLatestEyeResults(
    double leftPairTimestampSeconds, double rightPairTimestampSeconds,
    double latestLeftEyeTimestampSeconds, double latestRightEyeTimestampSeconds) {
  if (!std::isfinite(leftPairTimestampSeconds) ||
      !std::isfinite(rightPairTimestampSeconds) ||
      !std::isfinite(latestLeftEyeTimestampSeconds) ||
      !std::isfinite(latestRightEyeTimestampSeconds)) {
    return false;
  }
  return std::abs(leftPairTimestampSeconds - latestLeftEyeTimestampSeconds) <=
             kCalibrationBinocularPairLatestEyeMaxDeltaSeconds &&
         std::abs(rightPairTimestampSeconds - latestRightEyeTimestampSeconds) <=
             kCalibrationBinocularPairLatestEyeMaxDeltaSeconds;
}

CalibrationPointGateDecision
evaluateCalibrationPointGate(const CalibrationPointGateInput &input) {
  if (!input.targetValid || !input.targetCurrent) {
    return rejectPoint(CalibrationPointGateRejection::TargetUnavailable);
  }
  const bool roiStable = input.binocularMode
                             ? input.leftEyeRoiStable || input.rightEyeRoiStable
                             : input.leftEyeRoiStable;
  if (!roiStable) {
    return rejectPoint(CalibrationPointGateRejection::EyeRoiUnstable);
  }
  if (!input.leftEye3dValid) {
    return rejectPoint(CalibrationPointGateRejection::LeftEyeInvalid);
  }
  if (input.binocularMode && !input.rightEye3dValid) {
    return rejectPoint(CalibrationPointGateRejection::RightEyeInvalid);
  }
  if (input.sceneSequence == input.lastAcceptedSceneSequence ||
      input.leftEyeSequence == input.lastAcceptedLeftEyeSequence ||
      (input.binocularMode &&
       input.rightEyeSequence == input.lastAcceptedRightEyeSequence)) {
    return rejectPoint(CalibrationPointGateRejection::SequenceReused);
  }
  const int acceptedCount = input.binocularMode ? input.acceptedBinocularPairCount
                                                : input.acceptedMonocularSampleCount;
  if (acceptedCount >= kCalibrationSamplesRequiredPerPoint) {
    return rejectPoint(CalibrationPointGateRejection::PointComplete);
  }
  CalibrationPointGateDecision decision;
  decision.acceptSample = true;
  decision.advancePoint = acceptedCount + 1 >= kCalibrationSamplesRequiredPerPoint;
  return decision;
}

int calibrationPointSampleCount(
    const std::array<int, kCalibrationPointCount> &savedSamples, int pointIndex) {
  if (pointIndex < 1 || pointIndex > static_cast<int>(savedSamples.size())) {
    return 0;
  }
  return savedSamples[static_cast<std::size_t>(pointIndex - 1)];
}

void runCalibrationPointTransition(const std::function<void()> &resetTracking,
                                   const std::function<void()> &showNextPoint) {
  if (resetTracking) {
    resetTracking();
  }
  if (showNextPoint) {
    showNextPoint();
  }
}

const std::array<QPointF, 9> &CalibrationGrid::screenNinePoints() {
  static const std::array<QPointF, 9> points = {
      QPointF(0.5, 0.5), QPointF(0.1, 0.1), QPointF(0.5, 0.1),
      QPointF(0.9, 0.1), QPointF(0.1, 0.5), QPointF(0.9, 0.5),
      QPointF(0.1, 0.9), QPointF(0.5, 0.9), QPointF(0.9, 0.9)};
  return points;
}

std::array<QPointF, 16> CalibrationGrid::screenSixteenPoints(const QSize &screenSize) {
  const double w = std::max(1.0, static_cast<double>(screenSize.width()));
  const double h = std::max(1.0, static_cast<double>(screenSize.height()));
  const double baseRadius = kCalibrationMarkerBaseRadiusScreenScale * std::min(w, h);
  const double outerRadius = baseRadius * kCalibrationMarkerOuterRadiusScale;
  const double edgeX = std::clamp(kCalibrationOuterEdgeGap + outerRadius / w, 0.0, 0.45);
  const double edgeY = std::clamp(kCalibrationOuterEdgeGap + outerRadius / h, 0.0, 0.45);
  std::array<QPointF, 16> points{};
  for (int row = 0; row < 4; ++row) {
    for (int col = 0; col < 4; ++col) {
      const double x = edgeX + (1.0 - 2.0 * edgeX) * static_cast<double>(col) / 3.0;
      const double y = edgeY + (1.0 - 2.0 * edgeY) * static_cast<double>(row) / 3.0;
      points[static_cast<std::size_t>(row * 4 + col)] = QPointF(x, y);
    }
  }
  return points;
}

CalibrationTarget detectScreenTarget(const QImage &sceneImage) {
  CalibrationTarget selected;
  if (sceneImage.isNull()) {
    selected.detail = QStringLiteral("等待场景画面");
    return selected;
  }
  const CircleMarkerDetection marker = CircleMarkerDetector::detect(sceneImage);
  if (!marker.valid) {
    selected.detail = QStringLiteral("未检测到同心圆校准点（候选轮廓 %1）")
                          .arg(marker.candidateCount);
    return selected;
  }
  selected.valid = true;
  selected.center = marker.center;
  selected.radiusPx = marker.outerRadius;
  selected.confidence = marker.score;
  selected.detail = QStringLiteral("已检测到同心圆校准点");
  return selected;
}

} // namespace etcap
