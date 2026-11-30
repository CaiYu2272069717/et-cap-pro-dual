#pragma once

#include <filesystem>
#include <string>

#include <opencv2/core.hpp>

#include <QtGui/QImage>

namespace etcap {

enum class EyeCameraRole {
  Left,
  Right,
};

struct EyeFisheyeProfile {
  cv::Size inputSize{640, 480};
  cv::Size outputSize{480, 360};
  cv::Rect crop{80, 60, 480, 360};
  cv::Matx33d cameraMatrix = cv::Matx33d::eye();
  cv::Vec4d distortion{};
  bool applyFisheyeUndistort = true;
  bool rotate180 = false;
  double pye3dFocalLength = 0.0;
};

[[nodiscard]] bool loadEyeFisheyeProfile(const std::filesystem::path &path,
                                          EyeCameraRole role,
                                          EyeFisheyeProfile *profile,
                                          std::string *error = nullptr);

[[nodiscard]] EyeFisheyeProfile makeProEyeProfile(EyeCameraRole role,
                                                  cv::Size frameSize = cv::Size(640, 480));

[[nodiscard]] EyeFisheyeProfile scaledEyeFisheyeProfile(const EyeFisheyeProfile &base,
                                                        cv::Size targetInputSize);

// Exact 1:1 sensor ROI center-crop (e.g., Sonix 0C45:6366 320x240@120fps reads
// the central [160..480, 120..360] pixels of the 640x480 sensor without binning).
// Preserves fx, fy, distortion, and pye3dFocalLength while shifting (cx, cy).
[[nodiscard]] EyeFisheyeProfile centerCroppedEyeFisheyeProfile(const EyeFisheyeProfile &base,
                                                               cv::Size targetInputSize);

class EyeFrameTransform final {
public:
  [[nodiscard]] bool configure(EyeFisheyeProfile profile, std::string *error = nullptr);
  [[nodiscard]] QImage apply(const QImage &input, std::string *error = nullptr) const;
  [[nodiscard]] QImage applyFullAndCropped(const QImage &input, QImage *fullOrientedOut,
                                           std::string *error = nullptr) const;
  [[nodiscard]] const EyeFisheyeProfile &profile() const noexcept;

private:
  EyeFisheyeProfile profile_;
  cv::Mat mapX_;
  cv::Mat mapY_;
  bool configured_ = false;
};

} // namespace etcap
