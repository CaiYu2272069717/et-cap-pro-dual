#include "near_eye_preview_processor.h"

#include "eye_frame_transform.h"
#include "near_eye_generation_gate.h"
#include "near_eye_stability_history.h"
#include "onnx_inference.hpp"
#include "pupil_quality.h"

#include <QtCore/QCoreApplication>
#include <QtGui/QImage>

#include <opencv2/core.hpp>
#if __has_include(<opencv2/geometry/2d.hpp>)
#include <opencv2/geometry/2d.hpp>
#endif
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <filesystem>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace {

pye3d::Pye3dConfig realtimePye3dConfig() {
  pye3d::Pye3dConfig config;
  config.eyeRadius = 14.5;
  config.applyRefractionCorrection = true;
  return config;
}

constexpr double kPi = 3.14159265358979323846;
constexpr const char *kEyeFisheyeCalibrationFileName = "config/eye_fisheye_calibration.yaml";
constexpr const char *kLegacyEyeFisheyeCalibrationFileName =
    "assets/xdc_lite_eye_fisheye_calibration.yaml";
constexpr int kLrasppInputWidth = 320;
constexpr int kLrasppInputHeight = 240;
constexpr float kLrasppMaskThreshold = 0.50f;
constexpr double kLrasppMinContourArea = 16.0;
constexpr double kTrustedPupilConfidence = 1.0;
constexpr int kNearEyeRoiStabilityFrameCount = 15;
constexpr int kNearEyeRoiPreviousFrameCount = kNearEyeRoiStabilityFrameCount - 1;
constexpr int kNearEyeRoiSize = 96;
constexpr double kNearEyeRoiExpansionFactor = 2.0;
constexpr double kDefaultPye3dEyeFocalLength = 250.0;
constexpr int kPye3dEyeWidth = 480;
constexpr int kPye3dEyeHeight = 360;
constexpr double kPye3dMissingPupilHoldSeconds = 0.75;

struct Snapshot {
  QByteArray jpeg;
  double steadySeconds = 0.0;
  double captureSeconds = 0.0;
  bool hasCaptureTime = false;
  std::uint32_t sequence = 0;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::size_t bytes = 0;
  bool hasFrame = false;
};

struct PupilEllipse {
  bool valid = false;
  double cx = 0.0;
  double cy = 0.0;
  double majorRadius = 0.0;
  double minorRadius = 0.0;
  double thetaRadians = 0.0;
};

QImage decodeSnapshotImage(const Snapshot &snapshot) {
  if (!snapshot.hasFrame || snapshot.jpeg.isEmpty()) {
    return {};
  }
  return QImage::fromData(snapshot.jpeg, "JPG");
}

std::filesystem::path findRuntimeAsset(const std::string &fileName) {
  std::vector<std::filesystem::path> candidates;
  const std::filesystem::path cwd = std::filesystem::current_path();
  candidates.push_back(cwd / fileName);
  candidates.push_back(cwd / "assets" / fileName);

  const std::filesystem::path appDirectory =
      QCoreApplication::applicationDirPath().toStdWString();
  candidates.push_back(appDirectory / fileName);
  candidates.push_back(appDirectory / "assets" / fileName);
  candidates.push_back(appDirectory.parent_path() / fileName);
  candidates.push_back(appDirectory.parent_path() / "assets" / fileName);
  candidates.push_back(appDirectory.parent_path().parent_path() / fileName);
  candidates.push_back(appDirectory.parent_path().parent_path() / "assets" / fileName);

  for (const std::filesystem::path &candidate : candidates) {
    std::error_code error;
    if (std::filesystem::is_regular_file(candidate, error)) {
      return candidate;
    }
  }
  return {};
}

std::filesystem::path findPupilDetectorModel(etcap::CameraModel cameraModel) {
  const char *name = cameraModel == etcap::CameraModel::ProEye240
                         ? etcap::kProPupilDetectorOnnxFileName
                         : etcap::kLitePupilDetectorOnnxFileName;
  return findRuntimeAsset(name);
}

std::filesystem::path findEyeFisheyeCalibration() {
  std::filesystem::path primary = findRuntimeAsset(kEyeFisheyeCalibrationFileName);
  if (!primary.empty()) {
    return primary;
  }
  return findRuntimeAsset(kLegacyEyeFisheyeCalibrationFileName);
}

double normalizedAngle(double theta) {
  theta = std::fmod(theta + kPi * 0.5, kPi);
  if (theta < 0.0) {
    theta += kPi;
  }
  return theta - kPi * 0.5;
}

cv::Rect clippedRect(double x0, double y0, double x1, double y1, int width, int height) {
  if (width <= 0 || height <= 0) {
    return {};
  }
  const int left = std::clamp(static_cast<int>(std::floor(x0)), 0, width - 1);
  const int top = std::clamp(static_cast<int>(std::floor(y0)), 0, height - 1);
  const int right = std::clamp(static_cast<int>(std::ceil(x1)), left + 1, width);
  const int bottom = std::clamp(static_cast<int>(std::ceil(y1)), top + 1, height);
  return cv::Rect(left, top, right - left, bottom - top);
}

cv::Rect ellipseBoundingRect(const PupilEllipse &ellipse, int width, int height) {
  if (!ellipse.valid || width <= 0 || height <= 0) {
    return {};
  }
  const double cosTheta = std::cos(ellipse.thetaRadians);
  const double sinTheta = std::sin(ellipse.thetaRadians);
  const double halfWidth = std::sqrt(std::pow(ellipse.majorRadius * cosTheta, 2.0) +
                                     std::pow(ellipse.minorRadius * sinTheta, 2.0));
  const double halfHeight = std::sqrt(std::pow(ellipse.majorRadius * sinTheta, 2.0) +
                                      std::pow(ellipse.minorRadius * cosTheta, 2.0));
  return clippedRect(ellipse.cx - halfWidth, ellipse.cy - halfHeight,
                     ellipse.cx + halfWidth, ellipse.cy + halfHeight, width, height);
}

cv::Rect expandedRoi(const cv::Rect &box, int width, int height) {
  const double cx = box.x + box.width * 0.5;
  const double cy = box.y + box.height * 0.5;
  const double roiW = std::max(2.0, box.width * kNearEyeRoiExpansionFactor);
  const double roiH = std::max(2.0, box.height * kNearEyeRoiExpansionFactor);
  return clippedRect(cx - roiW * 0.5, cy - roiH * 0.5,
                     cx + roiW * 0.5, cy + roiH * 0.5, width, height);
}

class PupilLrasppDetector {
public:
  struct PupilDetection {
    bool valid = false;
    double confidence = 0.0;
    double meanForegroundProbability = 0.0;
    cv::Rect box;
    cv::Rect roi;
    PupilEllipse ellipse;
    std::string error;
  };

  bool load(const std::filesystem::path &modelPath, std::string *error) {
    if (error != nullptr) {
      error->clear();
    }
    if (modelPath.empty()) {
      if (error != nullptr) {
        *error = "MobileNetV3-LRASPP ONNX model was not found in runtime assets.";
      }
      return false;
    }

    OnnxInferenceSession candidate;
    std::string loadError;
    if (!candidate.load(modelPath, &loadError, true)) {
      if (error != nullptr) {
        *error = loadError;
      }
      return false;
    }

    const int shape[] = {1, 3, kLrasppInputHeight, kLrasppInputWidth};
    cv::Mat warmup = cv::Mat::zeros(4, shape, CV_32F);
    std::vector<cv::Mat> outputs;
    std::string runError;
    if (!candidate.run(warmup, &outputs, &runError)) {
      if (error != nullptr) {
        *error = "LR-ASPP model warmup failed: " + runError;
      }
      return false;
    }
    if (outputs.empty() || !isValidLogitsTensor(outputs[0])) {
      if (error != nullptr) {
        *error = "The ONNX model does not match MobileNetV3-LRASPP output [1,2,240,320]: " +
                 modelPath.string();
      }
      return false;
    }

    session_ = std::move(candidate);
    setBackendName(session_.backendName());
    return true;
  }

  std::string backendName() const {
    std::lock_guard<std::mutex> lock(backendMutex_);
    return backendName_;
  }

  PupilDetection detect(const QImage &fullOrientedImage,
                        const QImage &croppedOrientedImage,
                        const cv::Rect &cropRect) {
    PupilDetection best;
    if (fullOrientedImage.isNull() || croppedOrientedImage.isNull() || !session_.loaded()) {
      return best;
    }

    const QImage fullRgb = fullOrientedImage.convertToFormat(QImage::Format_RGB888);
    if (fullRgb.isNull()) {
      best.error = "Could not convert eye image to RGB888.";
      return best;
    }
    const cv::Mat fullRgbMat(fullRgb.height(), fullRgb.width(), CV_8UC3,
                             const_cast<uchar *>(fullRgb.constBits()), fullRgb.bytesPerLine());

    cv::Mat resized;
    cv::resize(fullRgbMat, resized, cv::Size(kLrasppInputWidth, kLrasppInputHeight),
               0.0, 0.0, cv::INTER_LINEAR);

    const int inputShape[] = {1, 3, kLrasppInputHeight, kLrasppInputWidth};
    cv::Mat inputBlob(4, inputShape, CV_32F);
    float *planeR = inputBlob.ptr<float>();
    float *planeG = planeR + kLrasppInputHeight * kLrasppInputWidth;
    float *planeB = planeG + kLrasppInputHeight * kLrasppInputWidth;

    constexpr float kInv255 = 1.0f / 255.0f;
    constexpr float kMeanR = 0.485f, kMeanG = 0.456f, kMeanB = 0.406f;
    constexpr float kInvStdR = 1.0f / 0.229f;
    constexpr float kInvStdG = 1.0f / 0.224f;
    constexpr float kInvStdB = 1.0f / 0.225f;

    for (int y = 0; y < kLrasppInputHeight; ++y) {
      const uchar *row = resized.ptr<uchar>(y);
      const int rowOffset = y * kLrasppInputWidth;
      for (int x = 0; x < kLrasppInputWidth; ++x) {
        const uchar *px = row + x * 3;
        planeR[rowOffset + x] = (static_cast<float>(px[0]) * kInv255 - kMeanR) * kInvStdR;
        planeG[rowOffset + x] = (static_cast<float>(px[1]) * kInv255 - kMeanG) * kInvStdG;
        planeB[rowOffset + x] = (static_cast<float>(px[2]) * kInv255 - kMeanB) * kInvStdB;
      }
    }

    std::vector<cv::Mat> outputs;
    std::string runError;
    if (!session_.run(inputBlob, &outputs, &runError)) {
      best.error = std::move(runError);
      return best;
    }
    if (outputs.empty() || !isValidLogitsTensor(outputs[0])) {
      best.error = "Invalid LR-ASPP output logits tensor.";
      return best;
    }

    const cv::Mat &logits = outputs[0];
    const float *bgLogits = logits.ptr<float>();
    const float *fgLogits = bgLogits + kLrasppInputHeight * kLrasppInputWidth;
    constexpr int kPixels = kLrasppInputHeight * kLrasppInputWidth;

    cv::Mat mask(kLrasppInputHeight, kLrasppInputWidth, CV_8UC1);
    cv::Mat probMap(kLrasppInputHeight, kLrasppInputWidth, CV_32FC1);
    uchar *maskData = mask.ptr<uchar>();
    float *probData = probMap.ptr<float>();

    for (int i = 0; i < kPixels; ++i) {
      const float l0 = bgLogits[i];
      const float l1 = fgLogits[i];
      if (!std::isfinite(l0) || !std::isfinite(l1)) {
        best.error = "Non-finite LR-ASPP logits.";
        return best;
      }
      const float diff = l0 - l1;
      const float prob = diff >= 0.0f
                             ? (std::exp(-diff) / (1.0f + std::exp(-diff)))
                             : (1.0f / (1.0f + std::exp(diff)));
      probData[i] = prob;
      maskData[i] = (prob >= kLrasppMaskThreshold) ? static_cast<uchar>(255) : static_cast<uchar>(0);
    }

    cv::Mat labels;
    cv::Mat stats;
    cv::Mat centroids;
    const int componentCount = cv::connectedComponentsWithStats(mask, labels, stats, centroids, 8);
    if (componentCount <= 1) {
      return best;
    }

    int bestLabel = 1;
    int bestArea = stats.at<int>(1, cv::CC_STAT_AREA);
    for (int label = 2; label < componentCount; ++label) {
      const int area = stats.at<int>(label, cv::CC_STAT_AREA);
      if (area > bestArea) {
        bestArea = area;
        bestLabel = label;
      }
    }
    if (bestArea < static_cast<int>(kLrasppMinContourArea)) {
      return best;
    }

    cv::Mat largestMask;
    cv::compare(labels, bestLabel, largestMask, cv::CMP_EQ);

    double probSum = 0.0;
    int probCount = 0;
    for (int y = 0; y < kLrasppInputHeight; ++y) {
      const uchar *mRow = largestMask.ptr<uchar>(y);
      const float *pRow = probMap.ptr<float>(y);
      for (int x = 0; x < kLrasppInputWidth; ++x) {
        if (mRow[x] != 0) {
          probSum += pRow[x];
          ++probCount;
        }
      }
    }
    const double meanFgProb = probCount > 0 ? (probSum / static_cast<double>(probCount)) : 0.0;

    std::vector<std::vector<cv::Point>> contours;
    cv::findContours(largestMask, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_NONE);
    if (contours.empty()) {
      return best;
    }
    const auto bestContour = std::max_element(
        contours.begin(), contours.end(),
        [](const std::vector<cv::Point> &a, const std::vector<cv::Point> &b) {
          return cv::contourArea(a) < cv::contourArea(b);
        });
    if (bestContour == contours.end() || bestContour->size() < 5 ||
        cv::contourArea(*bestContour) < kLrasppMinContourArea) {
      return best;
    }

    cv::RotatedRect fit;
    try {
      fit = cv::fitEllipse(*bestContour);
    } catch (const cv::Exception &) {
      return best;
    }
    if (!std::isfinite(fit.center.x) || !std::isfinite(fit.center.y) ||
        !std::isfinite(fit.size.width) || !std::isfinite(fit.size.height) ||
        !std::isfinite(fit.angle) || fit.size.width <= 0.0f || fit.size.height <= 0.0f) {
      return best;
    }

    // Exact quadratic-form transform from 320x240 to fullOrientedImage pixels (matching infer.py).
    const double sx = static_cast<double>(fullRgbMat.cols) / static_cast<double>(kLrasppInputWidth);
    const double sy = static_cast<double>(fullRgbMat.rows) / static_cast<double>(kLrasppInputHeight);
    const double r1 = static_cast<double>(fit.size.width) * 0.5;
    const double r2 = static_cast<double>(fit.size.height) * 0.5;
    const double ang = static_cast<double>(fit.angle) * kPi / 180.0;
    const double c = std::cos(ang);
    const double s = std::sin(ang);
    const double r1Sq = r1 * r1;
    const double r2Sq = r2 * r2;

    const double q00 = sx * sx * (r1Sq * c * c + r2Sq * s * s);
    const double q01 = sx * sy * (r1Sq - r2Sq) * c * s;
    const double q11 = sy * sy * (r1Sq * s * s + r2Sq * c * c);

    const double trace = q00 + q11;
    const double diff = q00 - q11;
    const double disc = std::hypot(diff, 2.0 * q01);
    const double lambdaMajor = 0.5 * (trace + disc);
    const double lambdaMinor = 0.5 * (trace - disc);
    if (!std::isfinite(lambdaMajor) || !std::isfinite(lambdaMinor) || lambdaMinor <= 0.0) {
      return best;
    }

    PupilEllipse ellipse;
    ellipse.valid = true;
    ellipse.cx = static_cast<double>(fit.center.x) * sx - static_cast<double>(cropRect.x);
    ellipse.cy = static_cast<double>(fit.center.y) * sy - static_cast<double>(cropRect.y);
    ellipse.majorRadius = std::sqrt(lambdaMajor);
    ellipse.minorRadius = std::sqrt(lambdaMinor);
    ellipse.thetaRadians = normalizedAngle(0.5 * std::atan2(2.0 * q01, diff));

    const int outW = croppedOrientedImage.width();
    const int outH = croppedOrientedImage.height();
    if (ellipse.cx < 0.0 || ellipse.cx >= static_cast<double>(outW) ||
        ellipse.cy < 0.0 || ellipse.cy >= static_cast<double>(outH)) {
      return best;
    }

    const cv::Rect ellipseBox = ellipseBoundingRect(ellipse, outW, outH);
    if (ellipseBox.empty()) {
      return best;
    }

    // Photometric & geometry quality gate at native 1:1 sensor pixel scale.
    const QImage croppedRgb = croppedOrientedImage.convertToFormat(QImage::Format_RGB888);
    if (!croppedRgb.isNull()) {
      const cv::Mat croppedRgbMat(croppedRgb.height(), croppedRgb.width(), CV_8UC3,
                                  const_cast<uchar *>(croppedRgb.constBits()),
                                  croppedRgb.bytesPerLine());
      cv::Mat grayMat;
      cv::cvtColor(croppedRgbMat, grayMat, cv::COLOR_RGB2GRAY);
      etcap::PupilEllipseGeometry qualityEllipse;
      qualityEllipse.valid = ellipse.valid;
      qualityEllipse.cx = ellipse.cx;
      qualityEllipse.cy = ellipse.cy;
      qualityEllipse.majorRadius = ellipse.majorRadius;
      qualityEllipse.minorRadius = ellipse.minorRadius;
      qualityEllipse.thetaRadians = ellipse.thetaRadians;
      if (!etcap::pupilEllipseQualityAcceptable(
              etcap::assessPupilEllipseQuality(grayMat, qualityEllipse))) {
        return best;
      }
    }

    best.valid = true;
    best.confidence = kTrustedPupilConfidence;
    best.meanForegroundProbability = meanFgProb;
    best.box = ellipseBox;
    best.roi = expandedRoi(ellipseBox, outW, outH);
    best.ellipse = ellipse;
    return best;
  }

private:
  static bool isValidLogitsTensor(const cv::Mat &tensor) {
    return !tensor.empty() && tensor.type() == CV_32F && tensor.dims == 4 &&
           tensor.size[0] == 1 && tensor.size[1] == 2 &&
           tensor.size[2] == kLrasppInputHeight && tensor.size[3] == kLrasppInputWidth;
  }

  void setBackendName(std::string name) {
    std::lock_guard<std::mutex> lock(backendMutex_);
    backendName_ = std::move(name);
  }

  OnnxInferenceSession session_;
  mutable std::mutex backendMutex_;
  std::string backendName_ = "not_loaded";
};

class EyeStabilityDetector {
public:
  struct Result {
    bool valid = false;
    bool stable = false;
    bool dataQualityOk = false;
    bool pupilDetected = false;
    double diffMeanNorm = 0.0;
    double diffMaxNorm = 0.0;
    double confidence = 0.0;
    double stableSeconds = 0.0;
    int windowFrames = 0;
    int roiX = 0;
    int roiY = 0;
    int roiWidth = 0;
    int roiHeight = 0;
    Snapshot frame;
    QImage orientedFrame;
    PupilEllipse ellipse;
    bool gaze3dComputed = false;
    pye3d::Pye3dResult gaze3d;
    double focalLength = 0.0;
    std::string error;
  };

  struct WorkItem {
    Snapshot currentFrame;
    std::vector<Snapshot> previousFrames;
    std::uint64_t generation = 0;
  };

  EyeStabilityDetector() = default;
  ~EyeStabilityDetector() { stop(); }

  EyeStabilityDetector(const EyeStabilityDetector &) = delete;
  EyeStabilityDetector &operator=(const EyeStabilityDetector &) = delete;

  bool start(const std::filesystem::path &modelPath,
             const std::filesystem::path &calibrationPath,
             etcap::EyeCameraRole role,
             etcap::CameraModel cameraModel,
             int inputWidth,
             int inputHeight,
             std::string *error) {
    stop();
    etcap::EyeFisheyeProfile profile;
    if (cameraModel == etcap::CameraModel::ProEye240) {
      profile = etcap::makeProEyeProfile(
          role, cv::Size(inputWidth > 0 ? inputWidth : 640, inputHeight > 0 ? inputHeight : 480));
    } else {
      if (!etcap::loadEyeFisheyeProfile(calibrationPath, role, &profile, error)) {
        std::lock_guard<std::mutex> lock(mutex_);
        result_ = Result{};
        result_.error = error == nullptr ? "Could not load eye fisheye calibration." : *error;
        return false;
      }
      if (inputWidth > 0 && inputHeight > 0 &&
          (inputWidth != profile.inputSize.width || inputHeight != profile.inputSize.height)) {
        // Sonix 0C45:6366 320x240@120fps uses 1:1 sensor center-crop (top-left 160,120).
        profile = etcap::centerCroppedEyeFisheyeProfile(profile, cv::Size(inputWidth, inputHeight));
      }
    }

    if (!frameTransform_.configure(profile, error)) {
      std::lock_guard<std::mutex> lock(mutex_);
      result_ = Result{};
      result_.error = error == nullptr ? "Could not configure eye frame transform." : *error;
      return false;
    }
    if (!detector_.load(modelPath, error)) {
      std::lock_guard<std::mutex> lock(mutex_);
      result_ = Result{};
      result_.error = error == nullptr ? "Could not load MobileNetV3-LRASPP pupil model." : *error;
      return false;
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      running_ = true;
      stopRequested_ = false;
      generationGate_.advance();
      resetStateLocked();
      queue_.clear();
      result_ = Result{};
    }
    generationGate_.withModelLock([this, &profile] {
      clearCachedGaze3dModelLocked();
      gaze3dDetector_.resetCamera(
          pye3d::Pye3dCamera{profile.pye3dFocalLength,
                             profile.outputSize.width,
                             profile.outputSize.height});
    });
    worker_ = std::thread([this] { run(); });
    return true;
  }

  void stop() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stopRequested_ = true;
      running_ = false;
      generationGate_.advance();
      queue_.clear();
    }
    cv_.notify_all();
    if (worker_.joinable()) {
      worker_.join();
    }
  }

  void reset() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      generationGate_.advance();
      resetStateLocked();
      queue_.clear();
      result_ = Result{};
    }
    generationGate_.withModelLock([this] {
      clearCachedGaze3dModelLocked();
      gaze3dDetector_.reset();
    });
  }

  void resetStabilityWindow() {
    std::lock_guard<std::mutex> lock(mutex_);
    generationGate_.advance();
    resetStateLocked();
    queue_.clear();
    result_ = Result{};
  }

  void setRawFrameObserver(etcap::NearEyeRawFrameObserver observer) {
    std::lock_guard<std::mutex> lock(rawFrameObserverMutex_);
    rawFrameObserver_ = std::move(observer);
  }

  bool freezeEyeModel() {
    bool frozen = false;
    generationGate_.withModelLock([this, &frozen] {
      frozen = lastGaze3dValid_ && lastGaze3d_.valid && gaze3dDetector_.freezeEyeModel();
    });
    return frozen;
  }

  bool stabilizeEyeModel() {
    bool stabilized = false;
    generationGate_.withModelLock([this, &stabilized] {
      stabilized = lastGaze3dValid_ && lastGaze3d_.valid && gaze3dDetector_.stabilizeEyeModel();
    });
    return stabilized;
  }

  void resumeEyeModel() {
    generationGate_.withModelLock([this] { gaze3dDetector_.resumeEyeModel(); });
  }

  bool refreshEyeModel() {
    bool refreshed = false;
    generationGate_.withModelLock([this, &refreshed] {
      refreshed = gaze3dDetector_.refreshEyeModel();
    });
    return refreshed;
  }

  bool eyeModelFrozen() const {
    bool frozen = false;
    generationGate_.withModelLock([this, &frozen] {
      frozen = gaze3dDetector_.eyeModelFrozen();
    });
    return frozen;
  }

  void submit(Snapshot currentFrame, std::vector<Snapshot> previousFrames) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!running_ || !currentFrame.hasFrame) {
      return;
    }
    queue_.clear();
    queue_.push_back(WorkItem{std::move(currentFrame), std::move(previousFrames),
                              generationGate_.current()});
    cv_.notify_one();
  }

  Result result() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return result_;
  }

  std::string backendName() const {
    return detector_.backendName();
  }

private:
  static double trimmedMeanAbsDiff(const std::vector<float> &a, const std::vector<float> &b) {
    std::vector<float> diffs;
    diffs.reserve(a.size());
    for (size_t i = 0; i < a.size(); ++i) {
      diffs.push_back(std::abs(a[i] - b[i]));
    }
    if (diffs.empty()) {
      return 0.0;
    }

    std::sort(diffs.begin(), diffs.end());
    size_t trim = static_cast<size_t>(std::floor(diffs.size() * 0.05));
    size_t begin = std::min(trim, diffs.size());
    size_t end = diffs.size() - std::min(trim, diffs.size() - begin);
    if (begin >= end) {
      begin = 0;
      end = diffs.size();
    }

    double sum = 0.0;
    for (size_t i = begin; i < end; ++i) {
      sum += diffs[i];
    }
    return sum / static_cast<double>(end - begin);
  }

  struct GrayHistoryFrame {
    QImage gray;
    double timestamp = 0.0;
  };

  static std::vector<float> makeRoiPatch(const QImage &gray, const cv::Rect &roi) {
    QRect roiRect(roi.x, roi.y, roi.width, roi.height);
    roiRect = roiRect.intersected(gray.rect());
    if (roiRect.isEmpty()) {
      return {};
    }

    QImage patchImage =
        gray.copy(roiRect).scaled(kNearEyeRoiSize, kNearEyeRoiSize, Qt::IgnoreAspectRatio,
                                  Qt::SmoothTransformation);
    if (patchImage.isNull()) {
      return {};
    }

    std::vector<float> pixels(static_cast<size_t>(patchImage.width() * patchImage.height()));
    for (int y = 0; y < patchImage.height(); ++y) {
      const uchar *line = patchImage.constScanLine(y);
      for (int x = 0; x < patchImage.width(); ++x) {
        pixels[static_cast<size_t>(y * patchImage.width() + x)] =
            static_cast<float>(line[x]) / 255.0f;
      }
    }
    return pixels;
  }

  void clearCachedGaze3dModelLocked() {
    lastGaze3dValid_ = false;
    lastGaze3dTimestamp_ = 0.0;
    lastGaze3d_ = pye3d::Pye3dResult{};
  }

  void cacheGaze3dModelLocked(const pye3d::Pye3dResult &gaze3d, double timestampSeconds) {
    if (!gaze3d.valid || !std::isfinite(timestampSeconds)) {
      return;
    }
    lastGaze3d_ = gaze3d;
    lastGaze3dTimestamp_ = timestampSeconds;
    lastGaze3dValid_ = true;
  }

  void attachHeldGaze3d(Result &result, const Snapshot &snapshot) const {
    generationGate_.withModelLock([this, &result, &snapshot] {
      if (!lastGaze3dValid_ || !lastGaze3d_.valid || !std::isfinite(snapshot.steadySeconds)) {
        return;
      }
      const double ageSeconds = snapshot.steadySeconds - lastGaze3dTimestamp_;
      if (!std::isfinite(ageSeconds) || ageSeconds < 0.0 ||
          ageSeconds > kPye3dMissingPupilHoldSeconds) {
        return;
      }

      result.gaze3d = lastGaze3d_;
      result.gaze3d.sequence = snapshot.sequence;
      result.gaze3d.timestampSeconds = snapshot.steadySeconds;
      result.gaze3d.status = "held_missing_pupil";
      result.gaze3d.confidence = 0.0;
      result.gaze3d.projectedEllipse = pye3d::Pye3dEllipse{};
      result.gaze3dComputed = true;
    });
  }

  void publishTransientFailure(std::uint64_t workGeneration, const Snapshot &snapshot,
                               const QImage &orientedFrame, const std::string &error) {
    Result next;
    next.valid = false;
    next.pupilDetected = false;
    next.frame = snapshot;
    next.orientedFrame = orientedFrame;
    if (!orientedFrame.isNull()) {
      next.focalLength = frameTransform_.profile().pye3dFocalLength;
    }
    next.error = error;
    attachHeldGaze3d(next, snapshot);

    std::lock_guard<std::mutex> lock(mutex_);
    if (workGeneration != generationGate_.current()) {
      return;
    }
    resetStateLocked();
    result_ = std::move(next);
  }

  void publishDetectionResult(std::uint64_t workGeneration, Result next,
                              bool dataQualityOk, double diffMeanNorm, double diffMaxNorm) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (workGeneration != generationGate_.current()) {
      return;
    }

    if (dataQualityOk) {
      next.diffMeanNorm = diffMeanNorm;
      next.diffMaxNorm = diffMaxNorm;
      next.dataQualityOk = true;
      double deltaSeconds =
          lastResultTimestamp_ > 0.0 ? next.frame.steadySeconds - lastResultTimestamp_ : 0.0;
      const bool stableNow = etcap::nearEyeRoiDiffStable(next.diffMaxNorm);
      next.stableSeconds = stableNow ? result_.stableSeconds + std::max(0.0, deltaSeconds) : 0.0;
      next.stable = next.stableSeconds >= etcap::kNearEyeRoiStableSecondsRequired;
    }

    lastResultTimestamp_ = next.frame.steadySeconds;
    result_ = std::move(next);
  }

  void run() {
    for (;;) {
      WorkItem work;
      {
        std::unique_lock<std::mutex> lock(mutex_);
        cv_.wait(lock, [this] { return stopRequested_ || !queue_.empty(); });
        if (stopRequested_) {
          return;
        }
        work = std::move(queue_.back());
        queue_.clear();
      }

      try {
        process(work);
      } catch (const cv::Exception &ex) {
        publishTransientFailure(work.generation, work.currentFrame, QImage(),
                                std::string("Pupil processing OpenCV exception: ") + ex.what());
      } catch (const std::exception &ex) {
        publishTransientFailure(work.generation, work.currentFrame, QImage(),
                                std::string("Pupil processing exception: ") + ex.what());
      } catch (...) {
        publishTransientFailure(work.generation, work.currentFrame, QImage(),
                                "Pupil processing failed with an unknown exception.");
      }
    }
  }

  void process(const WorkItem &work) {
    const Snapshot &snapshot = work.currentFrame;
    const std::vector<Snapshot> &previousFrames = work.previousFrames;
    QImage rawImage = decodeSnapshotImage(snapshot);
    if (rawImage.isNull()) {
      publishTransientFailure(work.generation, snapshot, QImage(),
                              "Pupil frame could not be decoded.");
      return;
    }
    publishRawFrame(snapshot.sequence, rawImage);

    QImage fullOriented;
    std::string transformError;
    QImage image = frameTransform_.applyFullAndCropped(rawImage, &fullOriented, &transformError);
    if (image.isNull() || fullOriented.isNull()) {
      publishTransientFailure(work.generation, snapshot, QImage(),
                              transformError.empty() ? "Eye frame could not be transformed."
                                                     : transformError);
      return;
    }

    PupilLrasppDetector::PupilDetection detection =
        detector_.detect(fullOriented, image, frameTransform_.profile().crop);
    if (!detection.valid) {
      publishTransientFailure(work.generation, snapshot, image,
                              detection.error.empty() ? "Pupil not detected." : detection.error);
      return;
    }

    QImage currentGray = image.convertToFormat(QImage::Format_Grayscale8);
    if (currentGray.isNull()) {
      publishTransientFailure(work.generation, snapshot, image,
                              "Pupil frame could not be converted to grayscale.");
      return;
    }

    if (grayCacheGeneration_ != work.generation) {
      decodedGrayCache_.clear();
      grayCacheGeneration_ = work.generation;
    }
    std::vector<GrayHistoryFrame> history;
    history.reserve(previousFrames.size());
    for (const Snapshot &previousSnapshot : previousFrames) {
      QImage previousGray = lookupCachedGray(previousSnapshot.sequence);
      if (previousGray.isNull()) {
        QImage previousImage = decodeSnapshotImage(previousSnapshot);
        if (previousImage.isNull()) {
          continue;
        }
        previousImage = frameTransform_.apply(previousImage);
        if (previousImage.isNull()) {
          continue;
        }
        previousGray = previousImage.convertToFormat(QImage::Format_Grayscale8);
        if (previousGray.isNull()) {
          continue;
        }
        storeCachedGray(previousSnapshot.sequence, previousGray);
      }
      history.push_back(GrayHistoryFrame{std::move(previousGray), previousSnapshot.steadySeconds});
    }
    storeCachedGray(snapshot.sequence, currentGray);

    int usablePreviousFrames =
        std::min(static_cast<int>(history.size()), kNearEyeRoiPreviousFrameCount);
    bool dataQualityOk = false;
    double diffMeanNorm = 0.0;
    double diffMaxNorm = 0.0;
    std::string cropError;
    if (usablePreviousFrames >= kNearEyeRoiPreviousFrameCount) {
      std::vector<float> currentPatch = makeRoiPatch(currentGray, detection.roi);
      if (currentPatch.empty()) {
        cropError = "Pupil ROI could not be cropped from current frame.";
      }
      if (cropError.empty()) {
        double sum = 0.0;
        double maxDiff = 0.0;
        size_t firstHistoryIndex =
            history.size() - static_cast<size_t>(kNearEyeRoiPreviousFrameCount);
        for (size_t i = firstHistoryIndex; i < history.size(); ++i) {
          const GrayHistoryFrame &previous = history[i];
          std::vector<float> previousPatch = makeRoiPatch(previous.gray, detection.roi);
          if (previousPatch.size() != currentPatch.size()) {
            cropError = "Pupil ROI could not be cropped from prior frames.";
            break;
          }
          double diff = trimmedMeanAbsDiff(previousPatch, currentPatch);
          sum += diff;
          maxDiff = std::max(maxDiff, diff);
        }
        if (cropError.empty()) {
          diffMeanNorm = sum / static_cast<double>(kNearEyeRoiPreviousFrameCount);
          diffMaxNorm = maxDiff;
          dataQualityOk = true;
        }
      }
    }

    if (!cropError.empty()) {
      publishTransientFailure(work.generation, snapshot, image, cropError);
      return;
    }

    Result next;
    next.valid = true;
    next.pupilDetected = true;
    next.confidence = detection.confidence;
    next.windowFrames = usablePreviousFrames + 1;
    next.roiX = detection.roi.x;
    next.roiY = detection.roi.y;
    next.roiWidth = detection.roi.width;
    next.roiHeight = detection.roi.height;
    next.frame = snapshot;
    next.orientedFrame = image;
    next.focalLength = frameTransform_.profile().pye3dFocalLength;
    next.ellipse = detection.ellipse;

    pye3d::Pye3dInput gazeInput;
    gazeInput.sequence = snapshot.sequence;
    gazeInput.timestampSeconds = snapshot.steadySeconds;
    gazeInput.confidence = detection.confidence;
    gazeInput.width = image.width();
    gazeInput.height = image.height();
    gazeInput.ellipse.valid = detection.ellipse.valid;
    gazeInput.ellipse.cx = detection.ellipse.cx;
    gazeInput.ellipse.cy = detection.ellipse.cy;
    gazeInput.ellipse.majorRadius = detection.ellipse.majorRadius;
    gazeInput.ellipse.minorRadius = detection.ellipse.minorRadius;
    gazeInput.ellipse.thetaRadians = detection.ellipse.thetaRadians;
    gazeInput.grayFrame =
        cv::Mat(currentGray.height(), currentGray.width(), CV_8UC1,
                const_cast<uchar *>(currentGray.constBits()), currentGray.bytesPerLine())
            .clone();

    const bool generationAccepted = generationGate_.updateIfCurrent(
        work.generation, [this, &next, &gazeInput, &snapshot] {
          next.gaze3d = gaze3dDetector_.updateAndDetect(gazeInput);
          if (next.gaze3d.valid) {
            cacheGaze3dModelLocked(next.gaze3d, snapshot.steadySeconds);
          }
        });
    if (!generationAccepted) {
      return;
    }
    next.gaze3dComputed = next.gaze3d.valid;
    publishDetectionResult(work.generation, std::move(next), dataQualityOk, diffMeanNorm, diffMaxNorm);
  }

  void resetStateLocked() {
    lastResultTimestamp_ = 0.0;
  }

  QImage lookupCachedGray(std::uint32_t sequence) const {
    for (const auto &entry : decodedGrayCache_) {
      if (entry.sequence == sequence) {
        return entry.gray;
      }
    }
    return {};
  }

  void storeCachedGray(std::uint32_t sequence, const QImage &gray) {
    if (gray.isNull()) {
      return;
    }
    for (auto &entry : decodedGrayCache_) {
      if (entry.sequence == sequence) {
        entry.gray = gray;
        return;
      }
    }
    decodedGrayCache_.push_back(CachedGrayFrame{sequence, gray});
    constexpr std::size_t kMaxCachedGrayFrames = 32U;
    while (decodedGrayCache_.size() > kMaxCachedGrayFrames) {
      decodedGrayCache_.pop_front();
    }
  }

  struct CachedGrayFrame {
    std::uint32_t sequence = 0;
    QImage gray;
  };

  void publishRawFrame(std::uint32_t sequence, const QImage &image) {
    etcap::NearEyeRawFrameObserver observer;
    {
      std::lock_guard<std::mutex> lock(rawFrameObserverMutex_);
      observer = rawFrameObserver_;
    }
    if (observer) {
      observer(sequence, image);
    }
  }

  mutable std::mutex mutex_;
  mutable std::mutex rawFrameObserverMutex_;
  etcap::NearEyeGenerationGate generationGate_;
  std::condition_variable cv_;
  std::thread worker_;
  bool running_ = false;
  bool stopRequested_ = false;
  std::deque<WorkItem> queue_;
  std::deque<CachedGrayFrame> decodedGrayCache_;
  std::uint64_t grayCacheGeneration_ = 0;
  double lastResultTimestamp_ = 0.0;
  pye3d::Pye3dResult lastGaze3d_;
  double lastGaze3dTimestamp_ = 0.0;
  bool lastGaze3dValid_ = false;
  etcap::EyeFrameTransform frameTransform_;
  PupilLrasppDetector detector_;
  etcap::NearEyeRawFrameObserver rawFrameObserver_;
  pye3d::Pye3dDetector gaze3dDetector_{
      pye3d::Pye3dCamera{kDefaultPye3dEyeFocalLength, kPye3dEyeWidth, kPye3dEyeHeight},
      realtimePye3dConfig()};
  Result result_;
};

} // namespace

namespace etcap {

class NearEyePreviewProcessor::Impl final {
public:
  bool start(EyeCameraRole role, CameraModel cameraModel, int inputWidth, int inputHeight,
             QString *error) {
    stabilityHistory_.clear();
    std::string detectorError;
    const std::filesystem::path modelPath = findPupilDetectorModel(cameraModel);
    const std::filesystem::path calibPath =
        cameraModel == CameraModel::ProEye240 ? std::filesystem::path{} : findEyeFisheyeCalibration();
    if (!detector_.start(modelPath, calibPath, role, cameraModel, inputWidth, inputHeight,
                         &detectorError)) {
      if (error != nullptr) {
        *error = QString::fromStdString(detectorError.empty()
                                            ? "Could not start near-eye pupil detection."
                                            : detectorError);
      }
      return false;
    }
    return true;
  }

  void stop() {
    detector_.stop();
    stabilityHistory_.clear();
  }

  void resetEyeModel() {
    detector_.reset();
    stabilityHistory_.clear();
  }

  void resetStabilityWindow() {
    detector_.resetStabilityWindow();
    stabilityHistory_.clear();
  }

  void setRawFrameObserver(NearEyeRawFrameObserver observer) {
    detector_.setRawFrameObserver(std::move(observer));
  }

  bool freezeEyeModel() { return detector_.freezeEyeModel(); }
  bool stabilizeEyeModel() { return detector_.stabilizeEyeModel(); }
  void resumeEyeModel() { detector_.resumeEyeModel(); }
  bool refreshEyeModel() { return detector_.refreshEyeModel(); }
  bool eyeModelFrozen() const { return detector_.eyeModelFrozen(); }

  void submit(const NearEyePreviewFrame &frame) {
    if (!frame.hasFrame || frame.jpeg.isEmpty() || frame.width <= 0 || frame.height <= 0 ||
        !std::isfinite(frame.steadySeconds)) {
      return;
    }

    const auto toSnapshot = [](const NearEyePreviewFrame &source) {
      Snapshot snapshot;
      snapshot.jpeg = source.jpeg;
      snapshot.steadySeconds = source.steadySeconds;
      snapshot.captureSeconds = source.captureSeconds;
      snapshot.hasCaptureTime = source.hasCaptureTime;
      snapshot.sequence = source.sequence;
      snapshot.width = static_cast<uint32_t>(source.width);
      snapshot.height = static_cast<uint32_t>(source.height);
      snapshot.bytes = static_cast<size_t>(source.jpeg.size());
      snapshot.hasFrame = source.hasFrame;
      return snapshot;
    };

    const std::vector<NearEyePreviewFrame> priorFrames = stabilityHistory_.framesBefore(frame);
    std::vector<Snapshot> previousSnapshots;
    previousSnapshots.reserve(priorFrames.size());
    for (const NearEyePreviewFrame &priorFrame : priorFrames) {
      previousSnapshots.push_back(toSnapshot(priorFrame));
    }
    detector_.submit(toSnapshot(frame), std::move(previousSnapshots));
    stabilityHistory_.append(frame);
  }

  NearEyePreviewResult result() const {
    NearEyePreviewResult out;
    const EyeStabilityDetector::Result detected = detector_.result();
    if (!detected.frame.hasFrame) {
      out.error = QString::fromStdString(detected.error);
      return out;
    }

    out.frame.jpeg = detected.frame.jpeg;
    out.frame.sequence = detected.frame.sequence;
    out.frame.steadySeconds = detected.frame.steadySeconds;
    out.frame.captureSeconds = detected.frame.captureSeconds;
    out.frame.hasCaptureTime = detected.frame.hasCaptureTime;
    out.frame.width = static_cast<int>(detected.frame.width);
    out.frame.height = static_cast<int>(detected.frame.height);
    out.frame.hasFrame = true;
    out.orientedFrame = detected.orientedFrame;
    out.pupilDetected = detected.pupilDetected;
    out.pupilRoi = QRect(detected.roiX, detected.roiY, detected.roiWidth, detected.roiHeight);
    out.pupil.valid = detected.ellipse.valid;
    out.pupil.cx = detected.ellipse.cx;
    out.pupil.cy = detected.ellipse.cy;
    out.pupil.majorRadius = detected.ellipse.majorRadius;
    out.pupil.minorRadius = detected.ellipse.minorRadius;
    out.pupil.thetaRadians = detected.ellipse.thetaRadians;
    out.eyeModel = detected.gaze3d;
    out.eyeModelValid = detected.gaze3dComputed && detected.gaze3d.valid;
    out.stable = detected.stable;
    out.stableSeconds = detected.stableSeconds;
    out.diffMeanNorm = detected.diffMeanNorm;
    out.diffMaxNorm = detected.diffMaxNorm;
    out.focalLength = detected.focalLength;
    out.error = QString::fromStdString(detected.error);
    return out;
  }

  QString backendName() const { return QString::fromStdString(detector_.backendName()); }

private:
  EyeStabilityDetector detector_;
  NearEyeStabilityHistory stabilityHistory_;
};

NearEyePreviewProcessor::NearEyePreviewProcessor() : impl_(std::make_unique<Impl>()) {}
NearEyePreviewProcessor::~NearEyePreviewProcessor() = default;
NearEyePreviewProcessor::NearEyePreviewProcessor(NearEyePreviewProcessor &&) noexcept = default;
NearEyePreviewProcessor &
NearEyePreviewProcessor::operator=(NearEyePreviewProcessor &&) noexcept = default;

bool NearEyePreviewProcessor::start(EyeCameraRole role, QString *error) {
  return start(role, CameraModel::LiteEye30, 640, 480, error);
}

bool NearEyePreviewProcessor::start(EyeCameraRole role, CameraModel cameraModel,
                                    int inputWidth, int inputHeight, QString *error) {
  return impl_->start(role, cameraModel, inputWidth, inputHeight, error);
}

void NearEyePreviewProcessor::stop() { impl_->stop(); }
void NearEyePreviewProcessor::resetEyeModel() { impl_->resetEyeModel(); }
void NearEyePreviewProcessor::resetStabilityWindow() { impl_->resetStabilityWindow(); }
void NearEyePreviewProcessor::setRawFrameObserver(NearEyeRawFrameObserver observer) {
  impl_->setRawFrameObserver(std::move(observer));
}
bool NearEyePreviewProcessor::freezeEyeModel() { return impl_->freezeEyeModel(); }
bool NearEyePreviewProcessor::stabilizeEyeModel() { return impl_->stabilizeEyeModel(); }
void NearEyePreviewProcessor::resumeEyeModel() { impl_->resumeEyeModel(); }
bool NearEyePreviewProcessor::refreshEyeModel() { return impl_->refreshEyeModel(); }
bool NearEyePreviewProcessor::eyeModelFrozen() const { return impl_->eyeModelFrozen(); }
void NearEyePreviewProcessor::submit(const NearEyePreviewFrame &frame) { impl_->submit(frame); }
NearEyePreviewResult NearEyePreviewProcessor::result() const { return impl_->result(); }
QString NearEyePreviewProcessor::backendName() const { return impl_->backendName(); }

} // namespace etcap
