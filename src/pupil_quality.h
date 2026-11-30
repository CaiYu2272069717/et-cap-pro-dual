#pragma once

#include <algorithm>
#include <cmath>

#include <opencv2/core.hpp>

namespace etcap {

struct PupilEllipseGeometry {
  bool valid = false;
  double cx = 0.0;
  double cy = 0.0;
  double majorRadius = 0.0;
  double minorRadius = 0.0;
  double thetaRadians = 0.0;
};

struct PupilEllipseQuality {
  bool geometryValid = false;
  bool photometricValid = false;
  double axisRatio = 0.0;
  double imageMarginPixels = 0.0;
  double innerMean = 1.0;
  double surroundMean = 1.0;
  double surroundContrast = 0.0;
  int innerPixelCount = 0;
  int surroundPixelCount = 0;
};

inline PupilEllipseQuality assessPupilEllipseQuality(const cv::Mat &grayImage,
                                                     const PupilEllipseGeometry &ellipse) {
  PupilEllipseQuality quality;
  if (!ellipse.valid || grayImage.empty() || grayImage.cols <= 0 || grayImage.rows <= 0 ||
      ellipse.majorRadius <= 0.0 || ellipse.minorRadius <= 0.0 ||
      !std::isfinite(ellipse.cx) || !std::isfinite(ellipse.cy) ||
      !std::isfinite(ellipse.majorRadius) || !std::isfinite(ellipse.minorRadius) ||
      !std::isfinite(ellipse.thetaRadians)) {
    return quality;
  }

  double major = std::max(ellipse.majorRadius, ellipse.minorRadius);
  double minor = std::min(ellipse.majorRadius, ellipse.minorRadius);
  quality.axisRatio = major / minor;

  double cosTheta = std::cos(ellipse.thetaRadians);
  double sinTheta = std::sin(ellipse.thetaRadians);
  double halfWidth = std::sqrt(std::pow(major * cosTheta, 2.0) + std::pow(minor * sinTheta, 2.0));
  double halfHeight = std::sqrt(std::pow(major * sinTheta, 2.0) + std::pow(minor * cosTheta, 2.0));
  quality.imageMarginPixels =
      std::min({ellipse.cx - halfWidth,
                (static_cast<double>(grayImage.cols) - 1.0) - (ellipse.cx + halfWidth),
                ellipse.cy - halfHeight,
                (static_cast<double>(grayImage.rows) - 1.0) - (ellipse.cy + halfHeight)});

  quality.geometryValid =
      minor >= 8.0 &&
      major >= 8.0 &&
      major <= 180.0 &&
      quality.axisRatio <= 4.0 &&
      quality.imageMarginPixels >= 7.0;
  if (!quality.geometryValid) {
    return quality;
  }

  cv::Mat gray;
  if (grayImage.channels() == 1) {
    gray = grayImage;
  } else {
    return quality;
  }

  double innerSum = 0.0;
  double surroundSum = 0.0;
  int innerCount = 0;
  int surroundCount = 0;

  int x0 = std::max(0, static_cast<int>(std::floor(ellipse.cx - halfWidth * 2.0)));
  int y0 = std::max(0, static_cast<int>(std::floor(ellipse.cy - halfHeight * 2.0)));
  int x1 = std::min(gray.cols - 1, static_cast<int>(std::ceil(ellipse.cx + halfWidth * 2.0)));
  int y1 = std::min(gray.rows - 1, static_cast<int>(std::ceil(ellipse.cy + halfHeight * 2.0)));

  for (int y = y0; y <= y1; ++y) {
    const uchar *line = gray.ptr<uchar>(y);
    for (int x = x0; x <= x1; ++x) {
      double dx = static_cast<double>(x) - ellipse.cx;
      double dy = static_cast<double>(y) - ellipse.cy;
      double xRot = dx * cosTheta + dy * sinTheta;
      double yRot = -dx * sinTheta + dy * cosTheta;
      double norm = std::pow(xRot / major, 2.0) + std::pow(yRot / minor, 2.0);
      double value = static_cast<double>(line[x]) / 255.0;
      if (norm <= 1.0) {
        innerSum += value;
        ++innerCount;
      } else if (norm >= 1.25 * 1.25 && norm <= 2.0 * 2.0) {
        surroundSum += value;
        ++surroundCount;
      }
    }
  }

  quality.innerPixelCount = innerCount;
  quality.surroundPixelCount = surroundCount;
  if (innerCount <= 0 || surroundCount <= 0) {
    return quality;
  }
  quality.innerMean = innerSum / static_cast<double>(innerCount);
  quality.surroundMean = surroundSum / static_cast<double>(surroundCount);
  quality.surroundContrast = quality.surroundMean - quality.innerMean;
  quality.photometricValid = quality.innerMean <= 0.50 && quality.surroundContrast >= 0.04;
  return quality;
}

inline bool pupilEllipseQualityAcceptable(const PupilEllipseQuality &quality) {
  return quality.geometryValid && quality.photometricValid;
}

} // namespace etcap
