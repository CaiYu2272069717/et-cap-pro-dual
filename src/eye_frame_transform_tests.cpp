#include "eye_frame_transform.h"

#include <opencv2/calib3d.hpp>
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

#include <QtCore/QCoreApplication>
#include <QtGui/QImage>

#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void require(bool condition, const char *message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

void requireNear(double actual, double expected, double tolerance, const char *message) {
  if (!std::isfinite(actual) || std::abs(actual - expected) > tolerance) {
    throw std::runtime_error(message);
  }
}

QImage patternedImage() {
  QImage image(640, 480, QImage::Format_RGB888);
  for (int y = 0; y < image.height(); ++y) {
    auto *row = image.scanLine(y);
    for (int x = 0; x < image.width(); ++x) {
      row[x * 3 + 0] = static_cast<uchar>(x % 251);
      row[x * 3 + 1] = static_cast<uchar>(y % 241);
      row[x * 3 + 2] = static_cast<uchar>((x + 3 * y) % 239);
    }
  }
  return image;
}

cv::Mat qImageRgbView(const QImage &image) {
  return cv::Mat(image.height(), image.width(), CV_8UC3,
                 const_cast<uchar *>(image.constBits()), image.bytesPerLine());
}

void requireSameRgb(const QImage &actual, const cv::Mat &expected, const char *message) {
  require(actual.format() == QImage::Format_RGB888, "transform output must use RGB888");
  require(actual.width() == expected.cols && actual.height() == expected.rows, message);
  for (int y = 0; y < expected.rows; ++y) {
    if (std::memcmp(actual.constScanLine(y), expected.ptr(y),
                    static_cast<std::size_t>(expected.cols) * 3U) != 0) {
      throw std::runtime_error(message);
    }
  }
}

void testLoadsSuppliedProfiles() {
  const std::filesystem::path yaml =
      std::filesystem::path(ETCAP_SOURCE_DIR) / "config" / "eye_fisheye_calibration.yaml";
  etcap::EyeFisheyeProfile left;
  etcap::EyeFisheyeProfile right;
  std::string error;
  require(etcap::loadEyeFisheyeProfile(yaml, etcap::EyeCameraRole::Left, &left, &error),
          error.c_str());
  require(etcap::loadEyeFisheyeProfile(yaml, etcap::EyeCameraRole::Right, &right, &error),
          error.c_str());
  require(left.inputSize == cv::Size(640, 480), "left input size must match calibration");
  require(left.outputSize == cv::Size(480, 360), "left output must match YOLO training images");
  require(left.crop == cv::Rect(80, 60, 480, 360), "left crop must be centered");
  require(left.rotate180, "left profile must rotate after undistortion");
  requireNear(left.cameraMatrix(0, 0), 249.65061149045442, 1e-9,
              "left fx must come from the supplied calibration");
  require(!right.rotate180, "right profile must preserve orientation");
  requireNear(right.cameraMatrix(0, 0), 252.3574502632693, 1e-9,
              "right fx must come from the supplied calibration");
  requireNear(left.pye3dFocalLength,
              (249.65061149045442 + 250.11831101720244) * 0.5, 1e-9,
              "pye3d focal length must use the calibrated mean focal length");
}

void testTransformOrderAndSize() {
  etcap::EyeFisheyeProfile profile;
  profile.cameraMatrix = cv::Matx33d(250.0, 0.0, 320.0,
                                     0.0, 250.0, 240.0,
                                     0.0, 0.0, 1.0);
  profile.distortion = cv::Vec4d(0.0, 0.0, 0.0, 0.0);
  profile.pye3dFocalLength = 250.0;

  QImage source = patternedImage();
  cv::Mat mapX;
  cv::Mat mapY;
  cv::fisheye::initUndistortRectifyMap(profile.cameraMatrix, profile.distortion,
                                       cv::Matx33d::eye(), profile.cameraMatrix,
                                       profile.inputSize, CV_32FC1, mapX, mapY);
  cv::Mat undistorted;
  cv::remap(qImageRgbView(source), undistorted, mapX, mapY,
            cv::INTER_LINEAR, cv::BORDER_CONSTANT);

  etcap::EyeFrameTransform right;
  std::string error;
  require(right.configure(profile, &error), error.c_str());
  const QImage rightOutput = right.apply(source, &error);
  require(!rightOutput.isNull(), error.c_str());
  requireSameRgb(rightOutput, undistorted(profile.crop),
                 "right transform must remap then center-crop");

  profile.rotate180 = true;
  etcap::EyeFrameTransform left;
  require(left.configure(profile, &error), error.c_str());
  const QImage leftOutput = left.apply(source, &error);
  require(!leftOutput.isNull(), error.c_str());
  cv::Mat rotated;
  cv::rotate(undistorted, rotated, cv::ROTATE_180);
  requireSameRgb(leftOutput, rotated(profile.crop),
                 "left transform must remap, rotate, then center-crop");

  const QImage wrongSize(320, 240, QImage::Format_RGB888);
  require(left.apply(wrongSize, &error).isNull() && error.find("640x480") != std::string::npos,
          "unexpected camera dimensions must be rejected explicitly");

  // Verify 1:1 sensor center-crop for 320x240@120fps preserves fx/fy and shifts (cx, cy).
  const etcap::EyeFisheyeProfile cropped120 =
      etcap::centerCroppedEyeFisheyeProfile(profile, cv::Size(320, 240));
  require(cropped120.inputSize == cv::Size(320, 240), "center-crop input size must be 320x240");
  require(cropped120.outputSize == cv::Size(320, 240), "center-crop output size must be 320x240");
  require(cropped120.crop == cv::Rect(0, 0, 320, 240), "center-crop should keep full 320x240");
  requireNear(cropped120.cameraMatrix(0, 0), profile.cameraMatrix(0, 0), 1e-9, "fx must be preserved");
  requireNear(cropped120.cameraMatrix(1, 1), profile.cameraMatrix(1, 1), 1e-9, "fy must be preserved");
  requireNear(cropped120.cameraMatrix(0, 2), profile.cameraMatrix(0, 2) - 160.0, 1e-9, "cx must shift by -160");
  requireNear(cropped120.cameraMatrix(1, 2), profile.cameraMatrix(1, 2) - 120.0, 1e-9, "cy must shift by -120");
  requireNear(cropped120.pye3dFocalLength, profile.pye3dFocalLength, 1e-9, "pye3d focal length must be preserved");
  etcap::EyeFrameTransform croppedTransform;
  require(croppedTransform.configure(cropped120, &error), error.c_str());
  const QImage centerPatch = source.copy(160, 120, 320, 240);
  const QImage croppedOut = croppedTransform.apply(centerPatch, &error);
  require(!croppedOut.isNull() && croppedOut.size() == QSize(320, 240),
          "center-cropped 320x240 transform must succeed");
}

} // namespace

int main(int argc, char **argv) {
  QCoreApplication application(argc, argv);
  try {
    testLoadsSuppliedProfiles();
    testTransformOrderAndSize();
    std::cout << "eye_frame_transform_tests passed\n";
    return 0;
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}

