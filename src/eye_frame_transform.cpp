#include "eye_frame_transform.h"

#include <opencv2/calib3d.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <sstream>
#include <utility>

namespace {

void setError(std::string *error, std::string message) {
  if (error != nullptr) {
    *error = std::move(message);
  }
}

bool finiteMatrix(const cv::Matx33d &matrix) {
  for (double value : matrix.val) {
    if (!std::isfinite(value)) {
      return false;
    }
  }
  return true;
}

bool finiteDistortion(const cv::Vec4d &distortion) {
  for (double value : distortion.val) {
    if (!std::isfinite(value)) {
      return false;
    }
  }
  return true;
}

bool readMatrix(const cv::FileNode &node, const char *name, int rows, int cols,
                cv::Mat *matrix, std::string *error) {
  cv::Mat value;
  node[name] >> value;
  if (value.empty() || value.rows != rows || value.cols != cols) {
    setError(error, std::string("Invalid ") + name + " dimensions in eye calibration.");
    return false;
  }
  value.convertTo(*matrix, CV_64F);
  if (!cv::checkRange(*matrix)) {
    setError(error, std::string("Non-finite ") + name + " in eye calibration.");
    return false;
  }
  return true;
}

bool profileValid(const etcap::EyeFisheyeProfile &profile, std::string *error) {
  if (profile.inputSize.width <= 0 || profile.inputSize.height <= 0 ||
      profile.outputSize.width <= 0 || profile.outputSize.height <= 0) {
    setError(error, "Eye calibration contains invalid image dimensions.");
    return false;
  }
  const cv::Rect inputBounds(0, 0, profile.inputSize.width, profile.inputSize.height);
  if (profile.crop.width != profile.outputSize.width ||
      profile.crop.height != profile.outputSize.height ||
      (profile.crop & inputBounds) != profile.crop) {
    setError(error, "Eye preview crop is outside the calibrated input frame.");
    return false;
  }
  if (!std::isfinite(profile.pye3dFocalLength) || profile.pye3dFocalLength <= 0.0) {
    setError(error, "Eye calibration contains invalid focal length.");
    return false;
  }
  if (profile.applyFisheyeUndistort &&
      (!finiteMatrix(profile.cameraMatrix) || !finiteDistortion(profile.distortion) ||
       profile.cameraMatrix(0, 0) <= 0.0 || profile.cameraMatrix(1, 1) <= 0.0)) {
    setError(error, "Eye calibration contains invalid camera parameters.");
    return false;
  }
  return true;
}

} // namespace

namespace etcap {

bool loadEyeFisheyeProfile(const std::filesystem::path &path, EyeCameraRole role,
                           EyeFisheyeProfile *profile, std::string *error) {
  if (profile == nullptr) {
    setError(error, "Eye calibration output profile is null.");
    return false;
  }
  try {
    cv::FileStorage storage(path.string(), cv::FileStorage::READ);
    if (!storage.isOpened()) {
      setError(error, "Could not open eye fisheye calibration: " + path.string());
      return false;
    }
    const std::string nodeName = role == EyeCameraRole::Left ? "left_eye" : "right_eye";
    const cv::FileNode node = storage[nodeName];
    if (node.empty()) {
      setError(error, "Eye calibration profile is missing: " + nodeName);
      return false;
    }

    EyeFisheyeProfile loaded;
    node["image_width"] >> loaded.inputSize.width;
    node["image_height"] >> loaded.inputSize.height;
    loaded.outputSize = cv::Size(480, 360);
    loaded.crop = cv::Rect((loaded.inputSize.width - loaded.outputSize.width) / 2,
                           (loaded.inputSize.height - loaded.outputSize.height) / 2,
                           loaded.outputSize.width, loaded.outputSize.height);
    loaded.applyFisheyeUndistort = true;

    cv::Mat cameraMatrix;
    cv::Mat distortion;
    if (!readMatrix(node, "camera_matrix", 3, 3, &cameraMatrix, error) ||
        !readMatrix(node, "distortion_coefficients", 4, 1, &distortion, error)) {
      return false;
    }
    for (int row = 0; row < 3; ++row) {
      for (int col = 0; col < 3; ++col) {
        loaded.cameraMatrix(row, col) = cameraMatrix.at<double>(row, col);
      }
    }
    for (int index = 0; index < 4; ++index) {
      loaded.distortion[index] = distortion.at<double>(index, 0);
    }
    int rotate = 0;
    node["rotate_180_after_undistort"] >> rotate;
    loaded.rotate180 = rotate != 0;
    loaded.pye3dFocalLength =
        (loaded.cameraMatrix(0, 0) + loaded.cameraMatrix(1, 1)) * 0.5;
    if (!profileValid(loaded, error)) {
      return false;
    }
    *profile = loaded;
    if (error != nullptr) {
      error->clear();
    }
    return true;
  } catch (const cv::Exception &exception) {
    setError(error, std::string("Could not parse eye fisheye calibration: ") + exception.what());
    return false;
  }
}

EyeFisheyeProfile makeProEyeProfile(EyeCameraRole role, cv::Size frameSize) {
  EyeFisheyeProfile profile;
  const int width = std::max(1, frameSize.width);
  const int height = std::max(1, frameSize.height);
  profile.inputSize = cv::Size(width, height);
  profile.outputSize = cv::Size(width, height);
  profile.crop = cv::Rect(0, 0, width, height);
  profile.applyFisheyeUndistort = false;
  profile.rotate180 = (role == EyeCameraRole::Left);
  const double focal = 500.0 * static_cast<double>(width) / 640.0;
  profile.cameraMatrix = cv::Matx33d(focal, 0.0, static_cast<double>(width) * 0.5,
                                     0.0, focal, static_cast<double>(height) * 0.5,
                                     0.0, 0.0, 1.0);
  profile.distortion = cv::Vec4d(0.0, 0.0, 0.0, 0.0);
  profile.pye3dFocalLength = focal;
  return profile;
}

EyeFisheyeProfile scaledEyeFisheyeProfile(const EyeFisheyeProfile &base, cv::Size targetInputSize) {
  if (targetInputSize.width <= 0 || targetInputSize.height <= 0 ||
      base.inputSize.width <= 0 || base.inputSize.height <= 0 ||
      targetInputSize == base.inputSize) {
    return base;
  }
  const double sx = static_cast<double>(targetInputSize.width) / static_cast<double>(base.inputSize.width);
  const double sy = static_cast<double>(targetInputSize.height) / static_cast<double>(base.inputSize.height);
  EyeFisheyeProfile scaled = base;
  scaled.inputSize = targetInputSize;
  scaled.outputSize = cv::Size(std::max(1, static_cast<int>(std::round(base.outputSize.width * sx))),
                               std::max(1, static_cast<int>(std::round(base.outputSize.height * sy))));
  scaled.crop = cv::Rect((scaled.inputSize.width - scaled.outputSize.width) / 2,
                         (scaled.inputSize.height - scaled.outputSize.height) / 2,
                         scaled.outputSize.width, scaled.outputSize.height);
  scaled.cameraMatrix(0, 0) *= sx;
  scaled.cameraMatrix(0, 2) *= sx;
  scaled.cameraMatrix(1, 1) *= sy;
  scaled.cameraMatrix(1, 2) *= sy;
  scaled.pye3dFocalLength = (scaled.cameraMatrix(0, 0) + scaled.cameraMatrix(1, 1)) * 0.5;
  return scaled;
}

EyeFisheyeProfile centerCroppedEyeFisheyeProfile(const EyeFisheyeProfile &base,
                                                 cv::Size targetInputSize) {
  if (targetInputSize.width <= 0 || targetInputSize.height <= 0 ||
      base.inputSize.width <= 0 || base.inputSize.height <= 0 ||
      targetInputSize == base.inputSize) {
    return base;
  }
  if (targetInputSize.width > base.inputSize.width ||
      targetInputSize.height > base.inputSize.height) {
    return scaledEyeFisheyeProfile(base, targetInputSize);
  }
  const double offsetX = static_cast<double>(base.inputSize.width - targetInputSize.width) * 0.5;
  const double offsetY = static_cast<double>(base.inputSize.height - targetInputSize.height) * 0.5;
  EyeFisheyeProfile cropped = base;
  cropped.inputSize = targetInputSize;
  cropped.outputSize = targetInputSize;
  cropped.crop = cv::Rect(0, 0, targetInputSize.width, targetInputSize.height);
  // Keep fx, fy, distortion, and pye3dFocalLength intact; shift principal point to cropped origin.
  cropped.cameraMatrix(0, 2) -= offsetX;
  cropped.cameraMatrix(1, 2) -= offsetY;
  return cropped;
}

bool EyeFrameTransform::configure(EyeFisheyeProfile profile, std::string *error) {
  if (!profileValid(profile, error)) {
    return false;
  }
  try {
    cv::Mat mapX;
    cv::Mat mapY;
    if (profile.applyFisheyeUndistort) {
      cv::fisheye::initUndistortRectifyMap(
          profile.cameraMatrix, profile.distortion, cv::Matx33d::eye(),
          profile.cameraMatrix, profile.inputSize, CV_32FC1, mapX, mapY);
      if (mapX.empty() || mapY.empty() || mapX.size() != profile.inputSize ||
          mapY.size() != profile.inputSize) {
        setError(error, "Could not build eye fisheye remap tables.");
        return false;
      }
    }
    profile_ = std::move(profile);
    mapX_ = std::move(mapX);
    mapY_ = std::move(mapY);
    configured_ = true;
    if (error != nullptr) {
      error->clear();
    }
    return true;
  } catch (const cv::Exception &exception) {
    setError(error, std::string("Could not configure eye fisheye transform: ") + exception.what());
    return false;
  }
}

QImage EyeFrameTransform::applyFullAndCropped(const QImage &input, QImage *fullOrientedOut,
                                              std::string *error) const {
  if (fullOrientedOut != nullptr) {
    *fullOrientedOut = QImage();
  }
  if (!configured_) {
    setError(error, "Eye fisheye transform is not configured.");
    return {};
  }
  if (input.width() != profile_.inputSize.width || input.height() != profile_.inputSize.height) {
    std::ostringstream message;
    message << "Eye frame must be " << profile_.inputSize.width << 'x'
            << profile_.inputSize.height << ", got " << input.width() << 'x' << input.height() << '.';
    setError(error, message.str());
    return {};
  }
  try {
    const QImage rgb = input.convertToFormat(QImage::Format_RGB888);
    if (rgb.isNull()) {
      setError(error, "Eye frame could not be converted to RGB888.");
      return {};
    }
    const cv::Mat source(rgb.height(), rgb.width(), CV_8UC3,
                         const_cast<uchar *>(rgb.constBits()), rgb.bytesPerLine());
    cv::Mat rectified;
    if (profile_.applyFisheyeUndistort) {
      cv::remap(source, rectified, mapX_, mapY_, cv::INTER_LINEAR, cv::BORDER_CONSTANT);
    } else {
      rectified = source;
    }
    cv::Mat oriented;
    if (profile_.rotate180) {
      cv::rotate(rectified, oriented, cv::ROTATE_180);
    } else {
      oriented = rectified;
    }
    if (fullOrientedOut != nullptr) {
      QImage fullImage(oriented.data, oriented.cols, oriented.rows,
                       static_cast<qsizetype>(oriented.step), QImage::Format_RGB888);
      *fullOrientedOut = fullImage.copy();
    }
    const cv::Mat cropped = oriented(profile_.crop);
    QImage output(cropped.data, cropped.cols, cropped.rows,
                  static_cast<qsizetype>(cropped.step), QImage::Format_RGB888);
    if (error != nullptr) {
      error->clear();
    }
    return output.copy();
  } catch (const cv::Exception &exception) {
    setError(error, std::string("Could not transform eye frame: ") + exception.what());
    return {};
  }
}

QImage EyeFrameTransform::apply(const QImage &input, std::string *error) const {
  return applyFullAndCropped(input, nullptr, error);
}

const EyeFisheyeProfile &EyeFrameTransform::profile() const noexcept {
  return profile_;
}

} // namespace etcap
