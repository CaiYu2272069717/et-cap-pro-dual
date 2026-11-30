#pragma once

#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>

#include <QtCore/QByteArray>
#include <QtCore/QRect>
#include <QtCore/QString>
#include <QtGui/QImage>

#include "eye_frame_transform.h"
#include "pye3d_core.h"
#include "uvc_camera_profiles.hpp"

namespace etcap {

inline constexpr char kLitePupilDetectorOnnxFileName[] = "xdc_lite_lraspp.onnx";
inline constexpr char kProPupilDetectorOnnxFileName[] = "xdc_pro_lraspp.onnx";
inline constexpr bool kLiteYoloRequiresGpu = false;
inline constexpr double kNearEyeRoiMaxNormalizedChange = 0.020;
inline constexpr double kNearEyeRoiStableSecondsRequired = 0.50;

struct NearEyePreviewFrame {
  QByteArray jpeg;
  std::uint32_t sequence = 0;
  double steadySeconds = 0.0;
  double captureSeconds = 0.0;
  bool hasCaptureTime = false;
  int width = 0;
  int height = 0;
  bool hasFrame = false;
};

struct NearEyePupilEllipse {
  bool valid = false;
  double cx = 0.0;
  double cy = 0.0;
  double majorRadius = 0.0;
  double minorRadius = 0.0;
  double thetaRadians = 0.0;
};

struct NearEyePreviewResult {
  NearEyePreviewFrame frame;
  QImage orientedFrame;
  NearEyePupilEllipse pupil;
  QRect pupilRoi;
  pye3d::Pye3dResult eyeModel;
  bool pupilDetected = false;
  bool eyeModelValid = false;
  bool stable = false;
  double stableSeconds = 0.0;
  double diffMeanNorm = 0.0;
  double diffMaxNorm = 0.0;
  double focalLength = 0.0;
  QString error;
};

using NearEyeRawFrameObserver =
    std::function<void(std::uint32_t sequence, const QImage &rawFrame)>;

[[nodiscard]] inline bool nearEyeRoiDiffStable(double maximumNormalizedChange) {
  return std::isfinite(maximumNormalizedChange) && maximumNormalizedChange >= 0.0 &&
         maximumNormalizedChange <= kNearEyeRoiMaxNormalizedChange;
}

[[nodiscard]] inline bool nearEyeRoiStabilityUsable(const NearEyePreviewResult &result) {
  return result.frame.hasFrame && result.pupilDetected && result.pupilRoi.isValid() &&
         result.stable && std::isfinite(result.stableSeconds) &&
         result.stableSeconds >= kNearEyeRoiStableSecondsRequired &&
         std::isfinite(result.diffMeanNorm) && result.diffMeanNorm >= 0.0 &&
         nearEyeRoiDiffStable(result.diffMaxNorm);
}

[[nodiscard]] inline bool nearEyeCalibrationGazeQualityUsable(const NearEyePreviewResult &result) {
  return result.eyeModelValid && result.eyeModel.valid;
}

[[nodiscard]] inline bool nearEyeRealtimeGazeQualityUsable(const NearEyePreviewResult &result) {
  const NearEyePupilEllipse &pupil = result.pupil;
  const pye3d::Pye3dResult &model = result.eyeModel;
  const double normalLengthSquared = model.circleNormal[0] * model.circleNormal[0] +
                                     model.circleNormal[1] * model.circleNormal[1] +
                                     model.circleNormal[2] * model.circleNormal[2];
  return result.frame.hasFrame && result.pupilDetected && pupil.valid &&
         nearEyeCalibrationGazeQualityUsable(result) && std::isfinite(pupil.cx) &&
         std::isfinite(pupil.cy) && std::isfinite(pupil.majorRadius) &&
         std::isfinite(pupil.minorRadius) && std::isfinite(pupil.thetaRadians) &&
         pupil.majorRadius > 0.0 && pupil.minorRadius > 0.0 &&
         std::isfinite(model.sphereCenter[0]) && std::isfinite(model.sphereCenter[1]) &&
         std::isfinite(model.sphereCenter[2]) && std::isfinite(model.circleNormal[0]) &&
         std::isfinite(model.circleNormal[1]) && std::isfinite(model.circleNormal[2]) &&
         std::isfinite(model.phi) && std::isfinite(model.theta) &&
         std::isfinite(normalLengthSquared) && normalLengthSquared > 1e-18;
}

class NearEyePreviewProcessor final {
public:
  NearEyePreviewProcessor();
  ~NearEyePreviewProcessor();

  NearEyePreviewProcessor(const NearEyePreviewProcessor &) = delete;
  NearEyePreviewProcessor &operator=(const NearEyePreviewProcessor &) = delete;
  NearEyePreviewProcessor(NearEyePreviewProcessor &&) noexcept;
  NearEyePreviewProcessor &operator=(NearEyePreviewProcessor &&) noexcept;

  bool start(EyeCameraRole role, QString *error = nullptr);
  bool start(EyeCameraRole role, CameraModel cameraModel, int inputWidth, int inputHeight,
             QString *error = nullptr);
  void stop();
  void resetEyeModel();
  void resetStabilityWindow();
  void setRawFrameObserver(NearEyeRawFrameObserver observer);
  [[nodiscard]] bool freezeEyeModel();
  [[nodiscard]] bool stabilizeEyeModel();
  void resumeEyeModel();
  [[nodiscard]] bool refreshEyeModel();
  [[nodiscard]] bool eyeModelFrozen() const;
  void submit(const NearEyePreviewFrame &frame);
  [[nodiscard]] NearEyePreviewResult result() const;
  [[nodiscard]] QString backendName() const;

private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace etcap
