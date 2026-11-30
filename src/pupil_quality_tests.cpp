#include "pupil_quality.h"

#include <opencv2/imgproc.hpp>

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {

constexpr double kPi = 3.14159265358979323846;

void require(bool condition, const char *message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

cv::Mat syntheticEyeFrame(double background = 190.0) {
  return cv::Mat(480, 640, CV_8UC1, cv::Scalar(background));
}

etcap::PupilEllipseGeometry ellipse(double cx,
                                    double cy,
                                    double majorRadius,
                                    double minorRadius,
                                    double thetaRadians) {
  etcap::PupilEllipseGeometry out;
  out.valid = true;
  out.cx = cx;
  out.cy = cy;
  out.majorRadius = majorRadius;
  out.minorRadius = minorRadius;
  out.thetaRadians = thetaRadians;
  return out;
}

void drawFilledEllipse(cv::Mat &image, const etcap::PupilEllipseGeometry &ellipse, int gray) {
  cv::ellipse(image,
              cv::Point(static_cast<int>(std::round(ellipse.cx)), static_cast<int>(std::round(ellipse.cy))),
              cv::Size(static_cast<int>(std::round(ellipse.majorRadius)),
                       static_cast<int>(std::round(ellipse.minorRadius))),
              ellipse.thetaRadians * 180.0 / kPi,
              0.0,
              360.0,
              cv::Scalar(gray),
              cv::FILLED,
              cv::LINE_AA);
}

void testAcceptsDarkPupilWithBrightSurround() {
  cv::Mat image = syntheticEyeFrame(185.0);
  etcap::PupilEllipseGeometry pupil = ellipse(150.0, 176.0, 62.0, 39.0, -15.0 * kPi / 180.0);
  drawFilledEllipse(image, pupil, 20);

  etcap::PupilEllipseQuality quality = etcap::assessPupilEllipseQuality(image, pupil);

  require(etcap::pupilEllipseQualityAcceptable(quality), "dark pupil with bright surround must pass quality gate");
}

void testRejectsBrightLowContrastEyelidPatch() {
  cv::Mat image = syntheticEyeFrame(130.0);
  etcap::PupilEllipseGeometry eyelid = ellipse(148.0, 179.0, 84.6, 41.3, -0.5 * kPi);

  etcap::PupilEllipseQuality quality = etcap::assessPupilEllipseQuality(image, eyelid);

  require(!etcap::pupilEllipseQualityAcceptable(quality), "bright low-contrast eyelid patch must be rejected");
}

void testRejectsBoundaryFalsePositiveFromRecordedWarmupFrame() {
  cv::Mat image = syntheticEyeFrame(190.0);
  etcap::PupilEllipseGeometry nearBorder =
      ellipse(575.48, 55.59, 48.87, 47.98, -65.07 * kPi / 180.0);
  drawFilledEllipse(image, nearBorder, 20);

  etcap::PupilEllipseQuality quality = etcap::assessPupilEllipseQuality(image, nearBorder);

  require(!etcap::pupilEllipseQualityAcceptable(quality),
          "recorded eyelash false positive near the image border must be rejected");
}

void testRejectsTinyAndOverlyElongatedEllipses() {
  cv::Mat image = syntheticEyeFrame(190.0);

  etcap::PupilEllipseQuality tiny =
      etcap::assessPupilEllipseQuality(image, ellipse(120.0, 150.0, 18.0, 3.6, -0.5 * kPi));
  require(!etcap::pupilEllipseQualityAcceptable(tiny), "tiny thin ellipse must be rejected");

  etcap::PupilEllipseQuality elongated =
      etcap::assessPupilEllipseQuality(image, ellipse(120.0, 150.0, 120.0, 20.0, 0.0));
  require(!etcap::pupilEllipseQualityAcceptable(elongated), "overly elongated ellipse must be rejected");
}

} // namespace

int main() {
  try {
    testAcceptsDarkPupilWithBrightSurround();
    testRejectsBrightLowContrastEyelidPatch();
    testRejectsBoundaryFalsePositiveFromRecordedWarmupFrame();
    testRejectsTinyAndOverlyElongatedEllipses();
  } catch (const std::exception &ex) {
    std::cerr << "pupil_quality_tests failed: " << ex.what() << '\n';
    return 1;
  }
  return 0;
}
