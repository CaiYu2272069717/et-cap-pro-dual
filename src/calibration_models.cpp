#include "calibration_models.h"

#include "binocular_gaze.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <numeric>
#include <set>

#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>

#include <opencv2/calib3d.hpp>

namespace etcap {
namespace {

constexpr double kMapT6GazeDistance = 500.0;

bool finitePoint(const QPointF &point) {
  return std::isfinite(point.x()) && std::isfinite(point.y());
}

bool finiteVector(const cv::Vec3d &value) {
  return std::isfinite(value[0]) && std::isfinite(value[1]) && std::isfinite(value[2]);
}

bool finitePose(const cv::Matx44d &pose) {
  for (int row = 0; row < 4; ++row) {
    for (int column = 0; column < 4; ++column) {
      if (!std::isfinite(pose(row, column))) {
        return false;
      }
    }
  }
  return true;
}

cv::Matx33d poseRotation(const cv::Matx44d &pose) {
  cv::Matx33d rotation;
  for (int row = 0; row < 3; ++row) {
    for (int column = 0; column < 3; ++column) {
      rotation(row, column) = pose(row, column);
    }
  }
  return rotation;
}

cv::Vec3d transformPoint(const cv::Matx44d &pose, const cv::Vec3d &point) {
  const cv::Vec4d homogeneous(point[0], point[1], point[2], 1.0);
  const cv::Vec4d transformed = pose * homogeneous;
  return cv::Vec3d(transformed[0], transformed[1], transformed[2]);
}

bool normalizedVector(const cv::Vec3d &value, cv::Vec3d *normalized) {
  if (normalized == nullptr || !finiteVector(value)) {
    return false;
  }
  const double length = cv::norm(value);
  if (!std::isfinite(length) || length <= 1e-9) {
    return false;
  }
  *normalized = value / length;
  return finiteVector(*normalized);
}

bool gazePointFromEyeModel(const cv::Vec3d &sphereCenterEye, const cv::Vec3d &circleNormalEye,
                           cv::Point3d *gazePoint) {
  if (gazePoint == nullptr || !finiteVector(sphereCenterEye) || !finiteVector(circleNormalEye)) {
    return false;
  }
  const double normalLength = cv::norm(circleNormalEye);
  if (!std::isfinite(normalLength) || normalLength <= 1e-9) {
    return false;
  }
  const cv::Vec3d value = sphereCenterEye + circleNormalEye * (kMapT6GazeDistance / normalLength);
  if (!finiteVector(value)) {
    return false;
  }
  *gazePoint = cv::Point3d(value[0], value[1], value[2]);
  return true;
}

cv::Mat cameraMatrix(const SceneCameraIntrinsics &intrinsics) {
  cv::Mat output(3, 3, CV_64F);
  for (int row = 0; row < 3; ++row) {
    for (int column = 0; column < 3; ++column) {
      output.at<double>(row, column) = intrinsics.K(row, column);
    }
  }
  return output;
}

cv::Mat distortionCoefficients(const SceneCameraIntrinsics &intrinsics) {
  if (intrinsics.D.empty()) {
    return {};
  }
  cv::Mat output(1, static_cast<int>(intrinsics.D.size()), CV_64F);
  for (int index = 0; index < output.cols; ++index) {
    output.at<double>(0, index) = intrinsics.D[static_cast<std::size_t>(index)];
  }
  return output;
}

double percentile95(std::vector<double> values) {
  if (values.empty()) {
    return std::numeric_limits<double>::infinity();
  }
  std::sort(values.begin(), values.end());
  const std::size_t index = static_cast<std::size_t>(
      std::ceil(static_cast<double>(values.size()) * 0.95) - 1.0);
  return values[std::min(index, values.size() - 1)];
}

bool imagePointToUnitRay(const QPointF &point, const SceneCameraIntrinsics &intrinsics,
                         cv::Vec3d *ray) {
  if (ray == nullptr || !finitePoint(point) || !intrinsics.valid) {
    return false;
  }
  try {
    std::vector<cv::Point2d> undistorted;
    cv::undistortPoints(std::vector<cv::Point2d>{{point.x(), point.y()}}, undistorted,
                        cameraMatrix(intrinsics), distortionCoefficients(intrinsics));
    if (undistorted.size() != 1 || !std::isfinite(undistorted.front().x) ||
        !std::isfinite(undistorted.front().y)) {
      return false;
    }
    const cv::Vec3d unnormalized(undistorted.front().x, undistorted.front().y, 1.0);
    const double length = cv::norm(unnormalized);
    if (!std::isfinite(length) || length <= 1e-12) {
      return false;
    }
    *ray = unnormalized / length;
    return finiteVector(*ray);
  } catch (const cv::Exception &) {
    return false;
  }
}

bool angularErrorDegrees(const QPointF &prediction, const QPointF &target,
                         const SceneCameraIntrinsics &intrinsics, double *degrees) {
  if (degrees == nullptr) {
    return false;
  }
  cv::Vec3d predictedRay;
  cv::Vec3d targetRay;
  if (!imagePointToUnitRay(prediction, intrinsics, &predictedRay) ||
      !imagePointToUnitRay(target, intrinsics, &targetRay)) {
    return false;
  }
  const double cosine = std::clamp(predictedRay.dot(targetRay), -1.0, 1.0);
  const double value = std::acos(cosine) * 180.0 / CV_PI;
  if (!std::isfinite(value)) {
    return false;
  }
  *degrees = value;
  return true;
}

struct ValidationError {
  double pixelErrorPx = 0.0;
  double angularErrorDeg = 0.0;
};

struct Split {
  std::vector<const NinePointSample *> training;
  std::vector<const NinePointSample *> validation;
};

bool hasVariableRequiredSamplesPerPoint(const std::vector<NinePointSample> &samples,
                                        int minimumPointCount,
                                        int *resolvedPointCount,
                                        QString *error) {
  if (resolvedPointCount != nullptr) {
    *resolvedPointCount = 0;
  }
  const int minPoints = std::max(1, minimumPointCount);
  if (samples.empty() ||
      (samples.size() % static_cast<std::size_t>(kCalibrationSamplesRequiredPerPoint)) != 0) {
    if (error != nullptr) {
      *error = QStringLiteral("每个校准点必须恰好包含 %1 个有效样本，当前总样本数为 %2。")
                   .arg(kCalibrationSamplesRequiredPerPoint)
                   .arg(samples.size());
    }
    return false;
  }
  const int pointCount =
      static_cast<int>(samples.size() / static_cast<std::size_t>(kCalibrationSamplesRequiredPerPoint));
  if (pointCount < minPoints) {
    if (error != nullptr) {
      *error = QStringLiteral("真实世界校准至少需要完成 %1 个校准点，当前仅完成 %2 个。")
                   .arg(minPoints)
                   .arg(pointCount);
    }
    return false;
  }
  std::vector<std::array<int, kCalibrationSamplesRequiredPerPoint + 1>> counts(
      static_cast<std::size_t>(pointCount + 1));
  for (const NinePointSample &sample : samples) {
    if (sample.pointIndex < 1 || sample.pointIndex > pointCount ||
        sample.sampleIndex < 1 || sample.sampleIndex > kCalibrationSamplesRequiredPerPoint) {
      if (error != nullptr) {
        *error = QStringLiteral("校准样本必须连续覆盖 1 到 %1 号点且每点编号为 1 到 %2。")
                     .arg(pointCount)
                     .arg(kCalibrationSamplesRequiredPerPoint);
      }
      return false;
    }
    ++counts[static_cast<std::size_t>(sample.pointIndex)]
            [static_cast<std::size_t>(sample.sampleIndex)];
  }
  for (int pointIndex = 1; pointIndex <= pointCount; ++pointIndex) {
    const auto &pointCounts = counts[static_cast<std::size_t>(pointIndex)];
    for (int sampleIndex = 1; sampleIndex <= kCalibrationSamplesRequiredPerPoint; ++sampleIndex) {
      if (pointCounts[static_cast<std::size_t>(sampleIndex)] != 1) {
        if (error != nullptr) {
          *error = QStringLiteral("校准点 %1 必须恰好包含编号 1 到 %2 的五个样本。")
                       .arg(pointIndex)
                       .arg(kCalibrationSamplesRequiredPerPoint);
        }
        return false;
      }
    }
  }
  if (resolvedPointCount != nullptr) {
    *resolvedPointCount = pointCount;
  }
  return true;
}

bool hasExactlyRequiredSamplesPerPoint(const std::vector<NinePointSample> &samples,
                                       QString *error) {
  if (samples.size() != static_cast<std::size_t>(kCalibrationRequiredSampleCount)) {
    if (error != nullptr) {
      *error = QStringLiteral("校准模型必须使用 %1×%2=%3 个样本，当前为 %4 个。")
                   .arg(kCalibrationPointCount)
                   .arg(kCalibrationSamplesRequiredPerPoint)
                   .arg(kCalibrationRequiredSampleCount)
                   .arg(samples.size());
    }
    return false;
  }
  std::array<std::array<int, kCalibrationSamplesRequiredPerPoint + 1>,
             kCalibrationPointCount + 1>
      counts = {};
  for (const NinePointSample &sample : samples) {
    if (sample.pointIndex < 1 || sample.pointIndex > kCalibrationPointCount ||
        sample.sampleIndex < 1 ||
        sample.sampleIndex > kCalibrationSamplesRequiredPerPoint) {
      if (error != nullptr) {
        *error = QStringLiteral("校准样本必须覆盖 %1 个点且每点编号为 1 到 %2。")
                     .arg(kCalibrationPointCount)
                     .arg(kCalibrationSamplesRequiredPerPoint);
      }
      return false;
    }
    ++counts[static_cast<std::size_t>(sample.pointIndex)][static_cast<std::size_t>(sample.sampleIndex)];
  }
  for (int pointIndex = 1; pointIndex <= kCalibrationPointCount; ++pointIndex) {
    const auto &pointCounts = counts[static_cast<std::size_t>(pointIndex)];
    for (int sampleIndex = 1; sampleIndex <= kCalibrationSamplesRequiredPerPoint;
         ++sampleIndex) {
      if (pointCounts[static_cast<std::size_t>(sampleIndex)] != 1) {
        if (error != nullptr) {
          *error = QStringLiteral("校准点 %1 必须恰好包含编号 1 到 5 的五个样本。")
                       .arg(pointIndex);
        }
        return false;
      }
    }
  }
  return true;
}

Split splitForHeldOutPoint(const std::vector<NinePointSample> &samples, int heldOutPointIndex) {
  Split split;
  for (const NinePointSample &sample : samples) {
    if (sample.pointIndex == heldOutPointIndex) {
      split.validation.push_back(&sample);
    } else {
      split.training.push_back(&sample);
    }
  }
  return split;
}

std::vector<const NinePointSample *> allSamples(const std::vector<NinePointSample> &samples) {
  std::vector<const NinePointSample *> output;
  output.reserve(samples.size());
  for (const NinePointSample &sample : samples) {
    output.push_back(&sample);
  }
  return output;
}

bool fitMapT6Parameters(const std::vector<const NinePointSample *> &training,
                        const SceneCameraIntrinsics &intrinsics, MapT6Model *model) {
  if (model == nullptr) {
    return false;
  }
  *model = MapT6Model{};
  model->intrinsics = intrinsics;
  if (!intrinsics.valid) {
    model->report.failureReason = QStringLiteral("场景相机内参不可用。");
    return false;
  }
  std::vector<cv::Point3d> objects;
  std::vector<cv::Point2d> images;
  std::set<int> pointIndices;
  for (const NinePointSample *sample : training) {
    cv::Point3d gazePoint;
    if (!finitePoint(sample->targetPx) ||
        !gazePointFromEyeModel(sample->sphereCenterEye, sample->circleNormalEye, &gazePoint)) {
      continue;
    }
    objects.push_back(gazePoint);
    images.emplace_back(sample->targetPx.x(), sample->targetPx.y());
    pointIndices.insert(sample->pointIndex);
  }
  model->report.trainingCount = static_cast<int>(objects.size());
  if (objects.size() < 4 || pointIndices.size() < 4) {
    model->report.failureReason = QStringLiteral("MapT6 至少需要覆盖四个点的有效训练样本。");
    return false;
  }
  bool solved = false;
  try {
    solved = cv::solvePnP(objects, images, cameraMatrix(intrinsics), distortionCoefficients(intrinsics),
                          model->rvec, model->tvec, false, cv::SOLVEPNP_EPNP);
    if (solved && objects.size() >= 6) {
      cv::solvePnP(objects, images, cameraMatrix(intrinsics), distortionCoefficients(intrinsics),
                   model->rvec, model->tvec, true, cv::SOLVEPNP_ITERATIVE);
    }
  } catch (const cv::Exception &) {
    solved = false;
  }
  if (!solved || !finiteVector(model->rvec) || !finiteVector(model->tvec)) {
    model->report.failureReason = QStringLiteral("MapT6 solvePnP 拟合失败。");
    return false;
  }
  return true;
}

bool mapT6PredictRaw(const MapT6Model &model, const cv::Vec3d &sphereCenterEye,
                     const cv::Vec3d &circleNormalEye, QPointF *prediction) {
  if (prediction == nullptr || !model.intrinsics.valid) {
    return false;
  }
  cv::Point3d gazePoint;
  if (!gazePointFromEyeModel(sphereCenterEye, circleNormalEye, &gazePoint)) {
    return false;
  }
  try {
    std::vector<cv::Point2d> projected;
    cv::projectPoints(std::vector<cv::Point3d>{gazePoint}, model.rvec, model.tvec,
                      cameraMatrix(model.intrinsics), distortionCoefficients(model.intrinsics), projected);
    if (projected.size() != 1 || !std::isfinite(projected.front().x) ||
        !std::isfinite(projected.front().y)) {
      return false;
    }
    *prediction = QPointF(projected.front().x, projected.front().y);
    return true;
  } catch (const cv::Exception &) {
    return false;
  }
}

std::array<double, 6> features(double phi, double theta) {
  return {1.0, phi, theta, phi * phi, phi * theta, theta * theta};
}

bool fitQuadraticParameters(const std::vector<const NinePointSample *> &trainingInput,
                            const SceneCameraIntrinsics &intrinsics, GazeQuadraticModel *model) {
  if (model == nullptr) {
    return false;
  }
  *model = GazeQuadraticModel{};
  model->imageWidth = intrinsics.imageWidth;
  model->imageHeight = intrinsics.imageHeight;
  if (!intrinsics.valid || intrinsics.imageWidth <= 0 || intrinsics.imageHeight <= 0) {
    model->report.failureReason = QStringLiteral("场景相机内参不可用。");
    return false;
  }
  std::vector<const NinePointSample *> training;
  training.reserve(trainingInput.size());
  for (const NinePointSample *sample : trainingInput) {
    if (finitePoint(sample->targetPx) && std::isfinite(sample->phiRadians) &&
        std::isfinite(sample->thetaRadians)) {
      training.push_back(sample);
    }
  }
  model->report.trainingCount = static_cast<int>(training.size());
  if (training.size() < 6) {
    model->report.failureReason = QStringLiteral("注视角二次模型至少需要六个有效训练样本。");
    return false;
  }
  for (const NinePointSample *sample : training) {
    model->phiMean += sample->phiRadians;
    model->thetaMean += sample->thetaRadians;
  }
  model->phiMean /= training.size();
  model->thetaMean /= training.size();
  model->phiScale = 0.0;
  model->thetaScale = 0.0;
  for (const NinePointSample *sample : training) {
    model->phiScale += std::pow(sample->phiRadians - model->phiMean, 2);
    model->thetaScale += std::pow(sample->thetaRadians - model->thetaMean, 2);
  }
  model->phiScale = std::sqrt(model->phiScale / training.size());
  model->thetaScale = std::sqrt(model->thetaScale / training.size());
  if (!std::isfinite(model->phiScale) || !std::isfinite(model->thetaScale) ||
      model->phiScale < 1e-8 || model->thetaScale < 1e-8) {
    model->report.failureReason = QStringLiteral("注视角方差过小，无法拟合二次模型。");
    return false;
  }
  cv::Mat design(static_cast<int>(training.size()), 6, CV_64F);
  cv::Mat u(static_cast<int>(training.size()), 1, CV_64F);
  cv::Mat v(static_cast<int>(training.size()), 1, CV_64F);
  for (int row = 0; row < design.rows; ++row) {
    const NinePointSample &sample = *training[static_cast<std::size_t>(row)];
    const auto rowFeatures =
        features((sample.phiRadians - model->phiMean) / model->phiScale,
                 (sample.thetaRadians - model->thetaMean) / model->thetaScale);
    for (int column = 0; column < 6; ++column) {
      design.at<double>(row, column) = rowFeatures[static_cast<std::size_t>(column)];
    }
    u.at<double>(row, 0) = sample.targetPx.x() / model->imageWidth;
    v.at<double>(row, 0) = sample.targetPx.y() / model->imageHeight;
  }
  cv::Mat uCoefficients;
  cv::Mat vCoefficients;
  if (!cv::solve(design, u, uCoefficients, cv::DECOMP_SVD) ||
      !cv::solve(design, v, vCoefficients, cv::DECOMP_SVD)) {
    model->report.failureReason = QStringLiteral("注视角二次模型最小二乘求解失败。");
    return false;
  }
  for (int index = 0; index < 6; ++index) {
    model->uCoefficients[static_cast<std::size_t>(index)] = uCoefficients.at<double>(index, 0);
    model->vCoefficients[static_cast<std::size_t>(index)] = vCoefficients.at<double>(index, 0);
  }
  return true;
}

bool quadraticPredictRaw(const GazeQuadraticModel &model, double phiRadians, double thetaRadians,
                         QPointF *prediction) {
  if (prediction == nullptr || model.imageWidth <= 0 || model.imageHeight <= 0 ||
      !std::isfinite(phiRadians) || !std::isfinite(thetaRadians) || !std::isfinite(model.phiMean) ||
      !std::isfinite(model.thetaMean) || !std::isfinite(model.phiScale) ||
      !std::isfinite(model.thetaScale) || model.phiScale < 1e-8 || model.thetaScale < 1e-8) {
    return false;
  }
  const auto rowFeatures = features((phiRadians - model.phiMean) / model.phiScale,
                                    (thetaRadians - model.thetaMean) / model.thetaScale);
  double u = 0.0;
  double v = 0.0;
  for (std::size_t index = 0; index < rowFeatures.size(); ++index) {
    u += model.uCoefficients[index] * rowFeatures[index];
    v += model.vCoefficients[index] * rowFeatures[index];
  }
  const QPointF output(u * model.imageWidth, v * model.imageHeight);
  if (!finitePoint(output)) {
    return false;
  }
  *prediction = output;
  return true;
}

template <typename Predictor>
bool appendValidationErrors(const std::vector<const NinePointSample *> &validation,
                            const SceneCameraIntrinsics &intrinsics, Predictor predictor,
                            std::vector<ValidationError> *errors) {
  if (errors == nullptr || validation.empty()) {
    return false;
  }
  const std::size_t errorCountBefore = errors->size();
  for (const NinePointSample *sample : validation) {
    QPointF prediction;
    if (sample == nullptr || !finitePoint(sample->targetPx) || !predictor(*sample, &prediction) ||
        !finitePoint(prediction)) {
      return false;
    }
    double angularErrorDeg = 0.0;
    if (!angularErrorDegrees(prediction, sample->targetPx, intrinsics, &angularErrorDeg)) {
      return false;
    }
    errors->push_back(
        ValidationError{std::hypot(prediction.x() - sample->targetPx.x(),
                                   prediction.y() - sample->targetPx.y()),
                        angularErrorDeg});
  }
  return errors->size() == errorCountBefore + validation.size();
}

ModelReport makeCrossValidationReport(CalibrationModel model,
                                      const std::vector<ValidationError> &errors,
                                      int pointCount = kCalibrationPointCount) {
  ModelReport report{model};
  const int expectedSampleCount = pointCount * kCalibrationSamplesRequiredPerPoint;
  report.validationFoldCount = pointCount;
  report.validationCount = static_cast<int>(errors.size());
  if (report.validationCount != expectedSampleCount) {
    report.failureReason = QStringLiteral("留点验证缺少有效样本。");
    return report;
  }
  std::vector<double> pixelErrors;
  std::vector<double> angularErrors;
  pixelErrors.reserve(errors.size());
  angularErrors.reserve(errors.size());
  for (const ValidationError &error : errors) {
    if (!std::isfinite(error.pixelErrorPx) || !std::isfinite(error.angularErrorDeg)) {
      report.failureReason = QStringLiteral("留点验证误差无效。");
      return report;
    }
    pixelErrors.push_back(error.pixelErrorPx);
    angularErrors.push_back(error.angularErrorDeg);
  }
  report.validationMeanErrorPx =
      std::accumulate(pixelErrors.begin(), pixelErrors.end(), 0.0) / static_cast<double>(pixelErrors.size());
  report.validationP95ErrorPx = percentile95(pixelErrors);
  report.validationMeanAngularErrorDeg =
      std::accumulate(angularErrors.begin(), angularErrors.end(), 0.0) /
      static_cast<double>(angularErrors.size());
  report.validationP95AngularErrorDeg = percentile95(angularErrors);
  report.valid = std::isfinite(report.validationMeanErrorPx) &&
                 std::isfinite(report.validationP95ErrorPx) &&
                 std::isfinite(report.validationMeanAngularErrorDeg) &&
                 std::isfinite(report.validationP95AngularErrorDeg);
  if (!report.valid) {
    report.failureReason = QStringLiteral("留点验证误差无效。");
  }
  return report;
}

MapT6Model fitAndCrossValidateMapT6(const std::vector<NinePointSample> &samples,
                                    const SceneCameraIntrinsics &intrinsics,
                                    const QString &sampleError,
                                    int pointCount = kCalibrationPointCount) {
  MapT6Model finalModel;
  if (!sampleError.isEmpty()) {
    finalModel.report.failureReason = sampleError;
    return finalModel;
  }
  const int expectedSampleCount = pointCount * kCalibrationSamplesRequiredPerPoint;
  std::vector<ValidationError> errors;
  errors.reserve(static_cast<std::size_t>(expectedSampleCount));
  for (int heldOutPointIndex = 1; heldOutPointIndex <= pointCount;
       ++heldOutPointIndex) {
    const Split split = splitForHeldOutPoint(samples, heldOutPointIndex);
    MapT6Model foldModel;
    if (!fitMapT6Parameters(split.training, intrinsics, &foldModel) ||
        !appendValidationErrors(split.validation, intrinsics,
                                [&foldModel](const NinePointSample &sample, QPointF *prediction) {
                                  return mapT6PredictRaw(foldModel, sample.sphereCenterEye,
                                                        sample.circleNormalEye, prediction);
                                },
                                &errors)) {
      finalModel.report.failureReason = QStringLiteral("MapT6 留点 %1 验证失败：%2")
                                           .arg(heldOutPointIndex)
                                           .arg(foldModel.report.failureReason);
      return finalModel;
    }
  }
  ModelReport report = makeCrossValidationReport(CalibrationModel::MapT6, errors, pointCount);
  MapT6Model fullModel;
  if (!report.valid || !fitMapT6Parameters(allSamples(samples), intrinsics, &fullModel)) {
    if (report.valid) {
      report.valid = false;
      report.failureReason =
          QStringLiteral("MapT6 最终 %1 对拟合失败：%2")
              .arg(expectedSampleCount)
              .arg(fullModel.report.failureReason);
    }
    finalModel.report = report;
    return finalModel;
  }
  const int finalTrainingCount = fullModel.report.trainingCount;
  fullModel.report = report;
  fullModel.report.trainingCount = finalTrainingCount;
  return fullModel;
}

GazeQuadraticModel fitAndCrossValidateQuadratic(const std::vector<NinePointSample> &samples,
                                                const SceneCameraIntrinsics &intrinsics,
                                                const QString &sampleError,
                                                int pointCount = kCalibrationPointCount) {
  GazeQuadraticModel finalModel;
  if (!sampleError.isEmpty()) {
    finalModel.report.failureReason = sampleError;
    return finalModel;
  }
  const int expectedSampleCount = pointCount * kCalibrationSamplesRequiredPerPoint;
  std::vector<ValidationError> errors;
  errors.reserve(static_cast<std::size_t>(expectedSampleCount));
  for (int heldOutPointIndex = 1; heldOutPointIndex <= pointCount;
       ++heldOutPointIndex) {
    const Split split = splitForHeldOutPoint(samples, heldOutPointIndex);
    GazeQuadraticModel foldModel;
    if (!fitQuadraticParameters(split.training, intrinsics, &foldModel) ||
        !appendValidationErrors(split.validation, intrinsics,
                                [&foldModel](const NinePointSample &sample, QPointF *prediction) {
                                  return quadraticPredictRaw(foldModel, sample.phiRadians,
                                                             sample.thetaRadians, prediction);
                                },
                                &errors)) {
      finalModel.report.failureReason = QStringLiteral("注视角二次模型留点 %1 验证失败：%2")
                                           .arg(heldOutPointIndex)
                                           .arg(foldModel.report.failureReason);
      return finalModel;
    }
  }
  ModelReport report = makeCrossValidationReport(CalibrationModel::GazeAnglesQuadratic, errors, pointCount);
  GazeQuadraticModel fullModel;
  if (!report.valid || !fitQuadraticParameters(allSamples(samples), intrinsics, &fullModel)) {
    if (report.valid) {
      report.valid = false;
      report.failureReason =
          QStringLiteral("注视角二次模型最终 %1 对拟合失败：%2")
              .arg(expectedSampleCount)
              .arg(fullModel.report.failureReason);
    }
    finalModel.report = report;
    return finalModel;
  }
  const int finalTrainingCount = fullModel.report.trainingCount;
  fullModel.report = report;
  fullModel.report.trainingCount = finalTrainingCount;
  return fullModel;
}

QJsonValue finiteJsonNumber(double value) {
  return std::isfinite(value) ? QJsonValue(value) : QJsonValue(QJsonValue::Null);
}

QJsonObject reportJson(const ModelReport &report) {
  QJsonObject json;
  json.insert(QStringLiteral("valid"), report.valid);
  json.insert(QStringLiteral("training_sample_count"), report.trainingCount);
  json.insert(QStringLiteral("validation_sample_count"), report.validationCount);
  json.insert(QStringLiteral("validation_fold_count"), report.validationFoldCount);
  if (std::isfinite(report.validationMeanErrorPx)) {
    json.insert(QStringLiteral("validation_mean_error_px"), report.validationMeanErrorPx);
  }
  if (std::isfinite(report.validationP95ErrorPx)) {
    json.insert(QStringLiteral("validation_p95_error_px"), report.validationP95ErrorPx);
  }
  if (std::isfinite(report.validationMeanAngularErrorDeg)) {
    json.insert(QStringLiteral("validation_mean_angular_error_deg"), report.validationMeanAngularErrorDeg);
  }
  if (std::isfinite(report.validationP95AngularErrorDeg)) {
    json.insert(QStringLiteral("validation_p95_angular_error_deg"), report.validationP95AngularErrorDeg);
  }
  json.insert(QStringLiteral("failure_reason"), report.failureReason);
  return json;
}

QJsonArray vectorJson(const cv::Vec3d &vector) {
  return QJsonArray{finiteJsonNumber(vector[0]), finiteJsonNumber(vector[1]),
                    finiteJsonNumber(vector[2])};
}

QJsonArray cameraMatrixJson(const cv::Matx33d &matrix) {
  QJsonArray json;
  for (int row = 0; row < 3; ++row) {
    for (int column = 0; column < 3; ++column) {
      json.append(finiteJsonNumber(matrix(row, column)));
    }
  }
  return json;
}

QJsonArray poseMatrixJson(const cv::Matx44d &matrix) {
  QJsonArray json;
  for (int row = 0; row < 4; ++row) {
    for (int column = 0; column < 4; ++column) {
      json.append(finiteJsonNumber(matrix(row, column)));
    }
  }
  return json;
}

QJsonObject binocularModelJson(const BinocularGazeModel *model) {
  QJsonObject json;
  const bool available = model != nullptr;
  json.insert(QStringLiteral("implementation"),
              QStringLiteral(
                  "pupil_labs_core_model3d_binocular_cpp_port_lite_measured_rig"));
  json.insert(QStringLiteral("source_revision"),
              QString::fromLatin1(kPupilLabsBinocularSourceRevision));
  json.insert(QStringLiteral("minimum_pupil_confidence"),
              kPupilLabsMinimumPupilConfidence);
  json.insert(QStringLiteral("initial_gaze_depth_mm"), kPupilLabsInitialGazeDepthMm);
  json.insert(QStringLiteral("residual_threshold"),
              kPupilLabsCalibrationResidualThreshold);
  json.insert(QStringLiteral("rig_extrinsics_fixed"), true);
  json.insert(QStringLiteral("available"), available);
  json.insert(QStringLiteral("valid"), available && model->valid);
  json.insert(QStringLiteral("status"),
              available ? QString::fromStdString(model->status)
                        : QStringLiteral("not_calibrated"));
  json.insert(QStringLiteral("sample_count"), available ? model->sampleCount : 0);
  json.insert(QStringLiteral("residual_cost"),
              finiteJsonNumber(available ? model->residualCost
                                         : std::numeric_limits<double>::infinity()));
  json.insert(QStringLiteral("mean_angular_error_deg"),
              finiteJsonNumber(available ? model->meanAngularErrorDeg
                                         : std::numeric_limits<double>::infinity()));
  json.insert(QStringLiteral("mean_pixel_error_px"),
              finiteJsonNumber(available ? model->meanPixelErrorPx
                                         : std::numeric_limits<double>::infinity()));
  json.insert(QStringLiteral("p95_pixel_error_px"),
              finiteJsonNumber(available ? model->p95PixelErrorPx
                                         : std::numeric_limits<double>::infinity()));
  json.insert(QStringLiteral("pixel_error_sample_count"),
              available ? model->pixelErrorSampleCount : 0);
  if (available && model->valid) {
    json.insert(QStringLiteral("rig_source_path"),
                QString::fromStdString(model->rigSourcePath));
    json.insert(QStringLiteral("eye0_right_camera_to_scene"),
                poseMatrixJson(model->eyeCameraToScene0));
    json.insert(QStringLiteral("eye1_left_camera_to_scene"),
                poseMatrixJson(model->eyeCameraToScene1));
    json.insert(QStringLiteral("eye0_right_gaze_correction_scene"),
                cameraMatrixJson(model->gazeCorrectionScene0));
    json.insert(QStringLiteral("eye1_left_gaze_correction_scene"),
                cameraMatrixJson(model->gazeCorrectionScene1));
  }
  return json;
}

QJsonArray coefficientsJson(const std::array<double, 6> &coefficients) {
  QJsonArray json;
  for (double coefficient : coefficients) {
    json.append(finiteJsonNumber(coefficient));
  }
  return json;
}

QJsonObject sceneIntrinsicsJson(const SceneCameraIntrinsics &intrinsics) {
  QJsonObject json;
  json.insert(QStringLiteral("valid"), intrinsics.valid);
  json.insert(QStringLiteral("image_width"), intrinsics.imageWidth);
  json.insert(QStringLiteral("image_height"), intrinsics.imageHeight);
  json.insert(QStringLiteral("camera_matrix"), cameraMatrixJson(intrinsics.K));
  QJsonArray distortion;
  for (double coefficient : intrinsics.D) {
    distortion.append(finiteJsonNumber(coefficient));
  }
  json.insert(QStringLiteral("distortion_coefficients"), distortion);
  json.insert(QStringLiteral("source_path"), intrinsics.sourcePath);
  return json;
}

QJsonObject mapT6Json(const MapT6Model &model, bool nestedReport) {
  QJsonObject json = nestedReport ? QJsonObject{} : reportJson(model.report);
  if (nestedReport) {
    json.insert(QStringLiteral("report"), reportJson(model.report));
  }
  json.insert(QStringLiteral("rvec_scene_eye"), vectorJson(model.rvec));
  json.insert(QStringLiteral("tvec_scene_eye"), vectorJson(model.tvec));
  json.insert(QStringLiteral("scene_intrinsics"), sceneIntrinsicsJson(model.intrinsics));
  return json;
}

QJsonObject quadraticJson(const GazeQuadraticModel &model, bool nestedReport) {
  QJsonObject json = nestedReport ? QJsonObject{} : reportJson(model.report);
  if (nestedReport) {
    json.insert(QStringLiteral("report"), reportJson(model.report));
  }
  json.insert(QStringLiteral("u_coefficients"), coefficientsJson(model.uCoefficients));
  json.insert(QStringLiteral("v_coefficients"), coefficientsJson(model.vCoefficients));
  json.insert(QStringLiteral("phi_mean"), finiteJsonNumber(model.phiMean));
  json.insert(QStringLiteral("theta_mean"), finiteJsonNumber(model.thetaMean));
  json.insert(QStringLiteral("phi_scale"), finiteJsonNumber(model.phiScale));
  json.insert(QStringLiteral("theta_scale"), finiteJsonNumber(model.thetaScale));
  json.insert(QStringLiteral("image_width"), model.imageWidth);
  json.insert(QStringLiteral("image_height"), model.imageHeight);
  return json;
}

QJsonObject binocularRigJson(const BinocularRigExtrinsics &rig) {
  QJsonObject json;
  json.insert(QStringLiteral("valid"), rig.valid);
  json.insert(QStringLiteral("source_path"),
              QString::fromStdString(rig.sourcePath));
  json.insert(QStringLiteral("eye0_right_camera_to_scene"),
              poseMatrixJson(rig.eyeCameraToScene[0]));
  json.insert(QStringLiteral("eye1_left_camera_to_scene"),
              poseMatrixJson(rig.eyeCameraToScene[1]));
  return json;
}

QJsonObject cyclopeanQuadraticJson(const CyclopeanQuadraticModel *model) {
  QJsonObject json;
  const bool available = model != nullptr;
  json.insert(QStringLiteral("available"), available);
  json.insert(QStringLiteral("valid"), available && model->valid);
  json.insert(QStringLiteral("failure_reason"),
              available ? model->failureReason : QStringLiteral("not_calibrated"));
  if (available) {
    json.insert(QStringLiteral("rig"), binocularRigJson(model->rig));
    json.insert(QStringLiteral("eye0_right"),
                quadraticJson(model->eyes[0], true));
    json.insert(QStringLiteral("eye1_left"),
                quadraticJson(model->eyes[1], true));
    json.insert(QStringLiteral("mapping"),
                quadraticJson(model->mapping, true));
  }
  return json;
}

QString activeMappingKindName(ActiveMappingSnapshotKind kind) {
  switch (kind) {
  case ActiveMappingSnapshotKind::Monocular:
    return QStringLiteral("monocular");
  case ActiveMappingSnapshotKind::PupilLabsGeometry:
    return QStringLiteral("pupil_labs_binocular_3d");
  case ActiveMappingSnapshotKind::CyclopeanQuadratic:
    return QStringLiteral("cyclopean_quadratic");
  }
  return QStringLiteral("monocular");
}

bool modelIsValid(CalibrationModel model, const ModelComparison &comparison) {
  switch (model) {
  case CalibrationModel::MapT6:
    return comparison.mapT6.report.valid;
  case CalibrationModel::GazeAnglesQuadratic:
    return comparison.quadratic.report.valid;
  case CalibrationModel::None:
    return false;
  }
  return false;
}

QString inactiveModelReason(CalibrationModel model, const ModelComparison &comparison) {
  switch (model) {
  case CalibrationModel::MapT6:
    return comparison.mapT6.report.failureReason.isEmpty()
               ? QStringLiteral("MapT6 映射模型无效。")
               : comparison.mapT6.report.failureReason;
  case CalibrationModel::GazeAnglesQuadratic:
    return comparison.quadratic.report.failureReason.isEmpty()
               ? QStringLiteral("注视角二次映射模型无效。")
               : comparison.quadratic.report.failureReason;
  case CalibrationModel::None:
    return QStringLiteral("当前没有启用映射模型。");
  }
  return QStringLiteral("当前没有启用映射模型。");
}

} // namespace

bool hasCompleteCalibrationSampleSet(const std::vector<NinePointSample> &samples,
                                     QString *error) {
  return hasExactlyRequiredSamplesPerPoint(samples, error);
}

bool hasVariablePointCalibrationSampleSet(const std::vector<NinePointSample> &samples,
                                          int minimumPointCount,
                                          int *resolvedPointCount,
                                          QString *error) {
  return hasVariableRequiredSamplesPerPoint(samples, minimumPointCount, resolvedPointCount, error);
}

bool MapT6Model::predict(const cv::Vec3d &sphereCenterEye, const cv::Vec3d &circleNormalEye,
                         QPointF *prediction) const {
  return report.valid && mapT6PredictRaw(*this, sphereCenterEye, circleNormalEye, prediction);
}

bool GazeQuadraticModel::predict(double phiRadians, double thetaRadians, QPointF *prediction) const {
  return report.valid && quadraticPredictRaw(*this, phiRadians, thetaRadians, prediction);
}

QString calibrationModelName(CalibrationModel model) {
  switch (model) {
  case CalibrationModel::MapT6:
    return QStringLiteral("map_t6");
  case CalibrationModel::GazeAnglesQuadratic:
    return QStringLiteral("gaze_angles_quadratic");
  case CalibrationModel::None:
    return QStringLiteral("none");
  }
  return QStringLiteral("none");
}

bool scenePixelToUnitRay(const QPointF &point, const SceneCameraIntrinsics &intrinsics,
                         cv::Vec3d *ray) {
  return imagePointToUnitRay(point, intrinsics, ray);
}

bool loadSceneCameraIntrinsics(const QString &path, SceneCameraIntrinsics *intrinsics, QString *error) {
  if (intrinsics == nullptr) {
    if (error != nullptr) {
      *error = QStringLiteral("内参输出对象为空。");
    }
    return false;
  }
  *intrinsics = SceneCameraIntrinsics{};
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    if (error != nullptr) {
      *error = QStringLiteral("无法读取场景相机内参：%1").arg(path);
    }
    return false;
  }
  QJsonParseError parseError;
  const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
  const QJsonObject root = document.object();
  const QJsonArray matrix = root.value(QStringLiteral("K")).toArray();
  const QJsonArray distortion = root.value(QStringLiteral("D")).toArray();
  if (parseError.error != QJsonParseError::NoError || matrix.size() != 3 ||
      root.value(QStringLiteral("image_width")).toInt() <= 0 ||
      root.value(QStringLiteral("image_height")).toInt() <= 0) {
    if (error != nullptr) {
      *error = QStringLiteral("场景相机内参 JSON 格式无效。");
    }
    return false;
  }
  SceneCameraIntrinsics parsed;
  parsed.imageWidth = root.value(QStringLiteral("image_width")).toInt();
  parsed.imageHeight = root.value(QStringLiteral("image_height")).toInt();
  parsed.sourcePath = path;
  for (int row = 0; row < 3; ++row) {
    const QJsonArray sourceRow = matrix.at(row).toArray();
    if (sourceRow.size() != 3) {
      if (error != nullptr) {
        *error = QStringLiteral("场景相机内参矩阵维度无效。");
      }
      return false;
    }
    for (int column = 0; column < 3; ++column) {
      parsed.K(row, column) = sourceRow.at(column).toDouble(std::numeric_limits<double>::quiet_NaN());
      if (!std::isfinite(parsed.K(row, column))) {
        if (error != nullptr) {
          *error = QStringLiteral("场景相机内参矩阵包含无效值。");
        }
        return false;
      }
    }
  }
  for (const QJsonValue &value : distortion) {
    const double coefficient = value.toDouble(std::numeric_limits<double>::quiet_NaN());
    if (!std::isfinite(coefficient)) {
      if (error != nullptr) {
        *error = QStringLiteral("场景相机畸变参数包含无效值。");
      }
      return false;
    }
    parsed.D.push_back(coefficient);
  }
  parsed.valid = true;
  *intrinsics = std::move(parsed);
  return true;
}

ModelComparison fitAndSelectCalibrationModels(const std::vector<NinePointSample> &samples,
                                              const SceneCameraIntrinsics &intrinsics,
                                              bool variablePointCount) {
  ModelComparison comparison;
  QString sampleError;
  int pointCount = kCalibrationPointCount;
  const bool validSamples = variablePointCount
      ? hasVariablePointCalibrationSampleSet(
            samples, kMinimumRealWorldCalibrationPoints, &pointCount, &sampleError)
      : hasCompleteCalibrationSampleSet(samples, &sampleError);
  if (validSamples) {
    sampleError.clear();
  }
  comparison.mapT6 = fitAndCrossValidateMapT6(samples, intrinsics, sampleError, pointCount);
  comparison.quadratic = fitAndCrossValidateQuadratic(samples, intrinsics, sampleError, pointCount);
  if (comparison.mapT6.report.valid && !comparison.quadratic.report.valid) {
    comparison.selected = CalibrationModel::MapT6;
  } else if (!comparison.mapT6.report.valid && comparison.quadratic.report.valid) {
    comparison.selected = CalibrationModel::GazeAnglesQuadratic;
  } else if (comparison.mapT6.report.valid && comparison.quadratic.report.valid) {
    const double difference = comparison.mapT6.report.validationMeanErrorPx -
                              comparison.quadratic.report.validationMeanErrorPx;
    if (std::abs(difference) > 0.1) {
      comparison.selected = difference < 0.0 ? CalibrationModel::MapT6
                                             : CalibrationModel::GazeAnglesQuadratic;
    } else if (std::abs(comparison.mapT6.report.validationP95ErrorPx -
                        comparison.quadratic.report.validationP95ErrorPx) > 0.1) {
      comparison.selected = comparison.mapT6.report.validationP95ErrorPx <
                                      comparison.quadratic.report.validationP95ErrorPx
                                  ? CalibrationModel::MapT6
                                  : CalibrationModel::GazeAnglesQuadratic;
    } else {
      comparison.selected = CalibrationModel::MapT6;
    }
  }
  return comparison;
}

bool makeCyclopeanObservation(
    const BinocularRigExtrinsics &rig,
    const BinocularEyeObservation &eye0Right,
    const BinocularEyeObservation &eye1Left,
    CyclopeanObservation *observation) {
  if (observation == nullptr) {
    return false;
  }
  *observation = CyclopeanObservation{};
  if (!rig.valid || !finitePose(rig.eyeCameraToScene[0]) ||
      !finitePose(rig.eyeCameraToScene[1]) || !eye0Right.valid ||
      eye0Right.eyeId != 0 || !eye1Left.valid || eye1Left.eyeId != 1 ||
      !finiteVector(eye0Right.sphereCenter) ||
      !finiteVector(eye1Left.sphereCenter) ||
      !finiteVector(eye0Right.circleNormal) ||
      !finiteVector(eye1Left.circleNormal) ||
      !std::isfinite(eye0Right.confidence) ||
      !std::isfinite(eye1Left.confidence) ||
      !std::isfinite(eye0Right.timestampSeconds) ||
      !std::isfinite(eye1Left.timestampSeconds)) {
    return false;
  }

  const cv::Vec3d eye0CenterScene =
      transformPoint(rig.eyeCameraToScene[0], eye0Right.sphereCenter);
  const cv::Vec3d eye1CenterScene =
      transformPoint(rig.eyeCameraToScene[1], eye1Left.sphereCenter);
  cv::Vec3d eye0NormalScene;
  cv::Vec3d eye1NormalScene;
  if (!finiteVector(eye0CenterScene) || !finiteVector(eye1CenterScene) ||
      !normalizedVector(poseRotation(rig.eyeCameraToScene[0]) *
                            eye0Right.circleNormal,
                        &eye0NormalScene) ||
      !normalizedVector(poseRotation(rig.eyeCameraToScene[1]) *
                            eye1Left.circleNormal,
                        &eye1NormalScene)) {
    return false;
  }

  CyclopeanObservation fused;
  fused.centerScene = (eye0CenterScene + eye1CenterScene) * 0.5;
  if (!normalizedVector(eye0NormalScene + eye1NormalScene,
                        &fused.gazeNormalScene)) {
    return false;
  }
  // Match pye3d's spherical convention exactly: phi is the X/Z azimuth and
  // theta is the inclination from +Y.
  fused.phiRadians =
      std::atan2(fused.gazeNormalScene[2], fused.gazeNormalScene[0]);
  fused.thetaRadians =
      std::acos(std::clamp(fused.gazeNormalScene[1], -1.0, 1.0));
  fused.confidence = (eye0Right.confidence + eye1Left.confidence) * 0.5;
  fused.timestampSeconds =
      (eye0Right.timestampSeconds + eye1Left.timestampSeconds) * 0.5;
  fused.valid = finiteVector(fused.centerScene) &&
                std::isfinite(fused.phiRadians) &&
                std::isfinite(fused.thetaRadians) &&
                std::isfinite(fused.confidence) &&
                std::isfinite(fused.timestampSeconds);
  if (!fused.valid) {
    return false;
  }
  *observation = fused;
  return true;
}

CyclopeanQuadraticModel fitCyclopeanQuadraticModel(
    const std::vector<NinePointSample> &targetSamples,
    const std::vector<BinocularCalibrationSample> &binocularSamples,
    const SceneCameraIntrinsics &intrinsics,
    const BinocularRigExtrinsics &rig,
    bool variablePointCount) {
  CyclopeanQuadraticModel model;
  model.rig = rig;
  if (targetSamples.size() != binocularSamples.size()) {
    model.failureReason =
        QStringLiteral("Cyclopean 二次模型的目标与双目样本数量不一致。");
    return model;
  }

  std::array<std::vector<NinePointSample>, 2> eyeSamples;
  eyeSamples[0].reserve(targetSamples.size());
  eyeSamples[1].reserve(targetSamples.size());
  std::vector<NinePointSample> fusedSamples;
  fusedSamples.reserve(targetSamples.size());
  for (std::size_t index = 0; index < targetSamples.size(); ++index) {
    const std::array<const BinocularEyeObservation *, 2> eyes = {
        &binocularSamples[index].eye0, &binocularSamples[index].eye1};
    for (int eyeId = 0; eyeId < 2; ++eyeId) {
      const BinocularEyeObservation &eye = *eyes[static_cast<std::size_t>(eyeId)];
      if (!eye.valid || eye.eyeId != eyeId ||
          !std::isfinite(eye.phiRadians) ||
          !std::isfinite(eye.thetaRadians)) {
        model.failureReason =
            QStringLiteral("融合二次模型包含无效的眼 %1 校准样本。").arg(eyeId);
        return model;
      }
      NinePointSample eyeSample = targetSamples[index];
      eyeSample.sphereCenterEye = eye.sphereCenter;
      eyeSample.circleNormalEye = eye.circleNormal;
      eyeSample.phiRadians = eye.phiRadians;
      eyeSample.thetaRadians = eye.thetaRadians;
      eyeSample.gazeConfidence = eye.confidence;
      eyeSample.gazeModelConfidence = eye.modelConfidence;
      eyeSample.eyeSequence = static_cast<quint32>(eye.sequence);
      eyeSample.eyeSteadySeconds = eye.timestampSeconds;
      eyeSamples[static_cast<std::size_t>(eyeId)].push_back(std::move(eyeSample));
    }
    CyclopeanObservation fused;
    if (!makeCyclopeanObservation(rig, binocularSamples[index].eye0,
                                  binocularSamples[index].eye1, &fused)) {
      model.failureReason =
          QStringLiteral("Cyclopean 二次模型包含无效的第 %1 对双眼法向。")
              .arg(index + 1);
      return model;
    }
    NinePointSample sample = targetSamples[index];
    sample.sphereCenterEye = fused.centerScene;
    sample.circleNormalEye = fused.gazeNormalScene;
    sample.phiRadians = fused.phiRadians;
    sample.thetaRadians = fused.thetaRadians;
    sample.gazeConfidence = fused.confidence;
    sample.eyeSteadySeconds = fused.timestampSeconds;
    fusedSamples.push_back(std::move(sample));
  }

  QString sampleError;
  int pointCount = kCalibrationPointCount;
  const bool validSamples = variablePointCount
      ? hasVariablePointCalibrationSampleSet(
            targetSamples, kMinimumRealWorldCalibrationPoints, &pointCount, &sampleError)
      : hasCompleteCalibrationSampleSet(targetSamples, &sampleError);
  if (validSamples) {
    sampleError.clear();
  }
  model.eyes[0] =
      fitAndCrossValidateQuadratic(eyeSamples[0], intrinsics, sampleError, pointCount);
  model.eyes[1] =
      fitAndCrossValidateQuadratic(eyeSamples[1], intrinsics, sampleError, pointCount);
  model.mapping =
      fitAndCrossValidateQuadratic(fusedSamples, intrinsics, sampleError, pointCount);
  model.valid = model.eyes[0].report.valid && model.eyes[1].report.valid &&
                model.mapping.report.valid;
  if (!model.valid) {
    const auto reportText = [](const ModelReport &report) {
      return report.valid ? QStringLiteral("可用") : report.failureReason;
    };
    model.failureReason =
        QStringLiteral("右眼：%1；左眼：%2；融合：%3")
            .arg(reportText(model.eyes[0].report),
                 reportText(model.eyes[1].report),
                 reportText(model.mapping.report));
  }
  return model;
}

CyclopeanQuadraticLivePrediction predictCyclopeanQuadraticLive(
    const CyclopeanQuadraticModel &model,
    const BinocularEyeObservation &eye0Right,
    const BinocularEyeObservation &eye1Left,
    double maximumPairDeltaSeconds) {
  CyclopeanQuadraticLivePrediction prediction;
  const std::array<const BinocularEyeObservation *, 2> eyes = {
      &eye0Right, &eye1Left};
  for (int eyeId = 0; eyeId < 2; ++eyeId) {
    const BinocularEyeObservation &eye = *eyes[static_cast<std::size_t>(eyeId)];
    prediction.eyeValid[static_cast<std::size_t>(eyeId)] =
        eye.valid && eye.eyeId == eyeId &&
        model.eyes[static_cast<std::size_t>(eyeId)].predict(
            eye.phiRadians, eye.thetaRadians,
            &prediction.eyePoints[static_cast<std::size_t>(eyeId)]);
  }

  const bool timestampsSynchronized =
      std::isfinite(maximumPairDeltaSeconds) && maximumPairDeltaSeconds >= 0.0 &&
      std::isfinite(eye0Right.timestampSeconds) &&
      std::isfinite(eye1Left.timestampSeconds) &&
      std::abs(eye0Right.timestampSeconds - eye1Left.timestampSeconds) <=
          maximumPairDeltaSeconds;
  if (!model.mapping.report.valid || !timestampsSynchronized ||
      !makeCyclopeanObservation(model.rig, eye0Right, eye1Left,
                                &prediction.observation) ||
      !model.mapping.predict(prediction.observation.phiRadians,
                             prediction.observation.thetaRadians,
                             &prediction.point)) {
    return prediction;
  }
  prediction.valid = finitePoint(prediction.point);
  return prediction;
}

QString ModelComparison::statusText() const {
  const auto errorText = [](const ModelReport &report) {
    return report.valid
               ? QStringLiteral("均值 %1 px，P95 %2 px")
                     .arg(report.validationMeanErrorPx, 0, 'f', 2)
                     .arg(report.validationP95ErrorPx, 0, 'f', 2)
               : report.failureReason;
  };
  if (selected == CalibrationModel::None) {
    return QStringLiteral("校准完成但两个模型均未通过验证：MapT6（%1）；二次模型（%2）")
        .arg(errorText(mapT6.report), errorText(quadratic.report));
  }
  const QString selectedLabel =
      selected == CalibrationModel::MapT6 ? QStringLiteral("MapT6") : QStringLiteral("注视角二次模型");
  const ModelReport &selectedReport =
      selected == CalibrationModel::MapT6 ? mapT6.report : quadratic.report;
  return QStringLiteral("校准完成：已选择 %1（留点验证 %2 折/%3 对，最终拟合 %4 对；MapT6 %5；二次模型 %6）")
      .arg(selectedLabel)
      .arg(selectedReport.validationFoldCount)
      .arg(selectedReport.validationCount)
      .arg(selectedReport.trainingCount)
      .arg(errorText(mapT6.report), errorText(quadratic.report));
}

bool ModelComparison::predict(const cv::Vec3d &sphereCenterEye, const cv::Vec3d &circleNormalEye,
                              double phiRadians, double thetaRadians, QPointF *prediction) const {
  return predict(selected, sphereCenterEye, circleNormalEye, phiRadians, thetaRadians, prediction);
}

bool ModelComparison::predict(CalibrationModel model, const cv::Vec3d &sphereCenterEye,
                              const cv::Vec3d &circleNormalEye, double phiRadians, double thetaRadians,
                              QPointF *prediction) const {
  switch (model) {
  case CalibrationModel::MapT6:
    return mapT6.predict(sphereCenterEye, circleNormalEye, prediction);
  case CalibrationModel::GazeAnglesQuadratic:
    return quadratic.predict(phiRadians, thetaRadians, prediction);
  case CalibrationModel::None:
    return false;
  }
  return false;
}

bool writeNinePointCalibrationResult(const std::filesystem::path &directory, const QString &mode,
                                     const std::vector<NinePointSample> &samples,
                                     const ModelComparison &comparison,
                                     const BinocularGazeModel *binocularModel, QString *error) {
  std::error_code createError;
  std::filesystem::create_directories(directory, createError);
  if (createError) {
    if (error != nullptr) {
      *error = QStringLiteral("无法创建校准结果目录：%1").arg(QString::fromStdString(createError.message()));
    }
    return false;
  }
  std::ofstream csv(directory / "calibration_samples.csv");
  if (!csv.is_open()) {
    if (error != nullptr) {
      *error = QStringLiteral("无法写入 calibration_samples.csv。");
    }
    return false;
  }
  csv << "point_index,sample_index,target_u,target_v,target_radius_px,target_confidence,"
         "sphere_x,sphere_y,sphere_z,normal_x,normal_y,normal_z,phi,theta,gaze_confidence,"
         "gaze_model_confidence,near_eye_2d_stable,near_eye_stable_seconds,near_eye_diff_mean_norm,"
         "near_eye_diff_max_norm,pupil_u,pupil_v,pupil_major_radius_px,pupil_minor_radius_px,"
         "pupil_theta_radians,eye_sequence,scene_sequence,eye_steady_seconds,scene_steady_seconds,"
         "near_eye_roi_gate_passed,left_near_eye_roi_stable,right_near_eye_roi_stable,"
         "right_near_eye_stable_seconds,right_near_eye_diff_mean_norm,"
         "right_near_eye_diff_max_norm\n";
  for (const NinePointSample &sample : samples) {
    csv << sample.pointIndex << ',' << sample.sampleIndex << ',' << sample.targetPx.x() << ','
        << sample.targetPx.y() << ',' << sample.targetRadiusPx << ',' << sample.targetConfidence << ','
        << sample.sphereCenterEye[0] << ',' << sample.sphereCenterEye[1] << ',' << sample.sphereCenterEye[2]
        << ',' << sample.circleNormalEye[0] << ',' << sample.circleNormalEye[1] << ','
        << sample.circleNormalEye[2] << ',' << sample.phiRadians << ',' << sample.thetaRadians << ','
        << sample.gazeConfidence << ',' << sample.gazeModelConfidence << ','
        << (sample.nearEye2dStable ? 1 : 0) << ',' << sample.nearEyeStableSeconds << ','
        << sample.nearEyeDiffMeanNorm << ',' << sample.nearEyeDiffMaxNorm << ',' << sample.pupilCenterPx.x()
        << ',' << sample.pupilCenterPx.y() << ',' << sample.pupilMajorRadiusPx << ','
        << sample.pupilMinorRadiusPx << ',' << sample.pupilThetaRadians << ',' << sample.eyeSequence << ','
        << sample.sceneSequence << ',' << sample.eyeSteadySeconds << ',' << sample.sceneSteadySeconds
        << ',' << (sample.nearEyeRoiGatePassed ? 1 : 0) << ','
        << (sample.leftNearEyeRoiStable ? 1 : 0) << ','
        << (sample.rightNearEyeRoiStable ? 1 : 0) << ',' << sample.rightNearEyeStableSeconds << ','
        << sample.rightNearEyeDiffMeanNorm << ',' << sample.rightNearEyeDiffMaxNorm << '\n';
  }
  csv.close();
  if (!csv.good()) {
    if (error != nullptr) {
      *error = QStringLiteral("无法完成 calibration_samples.csv 写入。");
    }
    return false;
  }

  QJsonObject root;
  root.insert(QStringLiteral("version"), 1);
  root.insert(QStringLiteral("calibration_mode"), mode);
  int actualTargetCount = kCalibrationPointCount;
  if (samples.size() > 0 && (samples.size() % static_cast<std::size_t>(kCalibrationSamplesRequiredPerPoint)) == 0) {
    actualTargetCount = static_cast<int>(samples.size() / static_cast<std::size_t>(kCalibrationSamplesRequiredPerPoint));
  }
  root.insert(QStringLiteral("target_count"), actualTargetCount);
  root.insert(QStringLiteral("samples_per_point"), kCalibrationSamplesRequiredPerPoint);
  root.insert(QStringLiteral("selected_model"), calibrationModelName(comparison.selected));
  root.insert(QStringLiteral("status_text"), comparison.statusText());
  root.insert(QStringLiteral("near_eye_gaze_source"),
              QStringLiteral("pye3d sphere_center/circle_normal/phi/theta"));
  root.insert(QStringLiteral("near_eye_roi_stability_gate"),
              QStringLiteral("15_frame_roi_diff_max_le_0.020"));
  root.insert(QStringLiteral("near_eye_2d_stability_gate"),
              QStringLiteral("legacy_alias_of_near_eye_roi_stability_gate"));
  root.insert(QStringLiteral("board_detection_gate"),
              QStringLiteral("requires_near_eye_roi_stability"));
  root.insert(QStringLiteral("map_t6"), mapT6Json(comparison.mapT6, false));
  root.insert(QStringLiteral("gaze_angles_quadratic"), quadraticJson(comparison.quadratic, false));
  root.insert(QStringLiteral("pupil_labs_binocular_3d"),
              binocularModelJson(binocularModel));
  QFile json(QString::fromStdWString((directory / "calibration_result.json").wstring()));
  if (!json.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (error != nullptr) {
      *error = QStringLiteral("无法写入 calibration_result.json。");
    }
    return false;
  }
  json.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
  return true;
}

bool writeActiveMappingSnapshot(const std::filesystem::path &directory, CalibrationModel activeModel,
                                const ModelComparison &comparison, int nearEyeInputRotationDegrees,
                                QString *error) {
  if (nearEyeInputRotationDegrees != 0 && nearEyeInputRotationDegrees != 180) {
    if (error != nullptr) {
      *error = QStringLiteral("近眼输入旋转角度只能为 0 或 180 度。" );
    }
    return false;
  }
  std::error_code createError;
  std::filesystem::create_directories(directory, createError);
  if (createError) {
    if (error != nullptr) {
      *error = QStringLiteral("无法创建映射快照目录：%1")
                   .arg(QString::fromStdString(createError.message()));
    }
    return false;
  }

  const bool active = modelIsValid(activeModel, comparison);
  QJsonObject root;
  root.insert(QStringLiteral("schema_version"), 2);
  root.insert(QStringLiteral("active"), active);
  root.insert(QStringLiteral("selected_model"),
              calibrationModelName(active ? activeModel : CalibrationModel::None));
  root.insert(QStringLiteral("requested_model"), calibrationModelName(activeModel));
  root.insert(QStringLiteral("status"), active ? QStringLiteral("active") : QStringLiteral("inactive"));
  root.insert(QStringLiteral("status_reason"),
              active ? QStringLiteral("已保存当前激活映射模型的不可变快照。")
                     : inactiveModelReason(activeModel, comparison));
  root.insert(QStringLiteral("near_eye_gaze_source"),
              QStringLiteral("pye3d sphere_center/circle_normal/phi/theta"));
  root.insert(QStringLiteral("near_eye_input_rotation_degrees"), nearEyeInputRotationDegrees);
  root.insert(QStringLiteral("map_t6"), mapT6Json(comparison.mapT6, true));
  root.insert(QStringLiteral("gaze_angles_quadratic"), quadraticJson(comparison.quadratic, true));

  const QString outputPath = QString::fromStdWString((directory / "active_mapping.json").wstring());
  QSaveFile output(outputPath);
  if (!output.open(QIODevice::WriteOnly)) {
    if (error != nullptr) {
      *error = QStringLiteral("无法写入 active_mapping.json：%1").arg(output.errorString());
    }
    return false;
  }
  const QByteArray contents = QJsonDocument(root).toJson(QJsonDocument::Indented);
  if (output.write(contents) != contents.size()) {
    if (error != nullptr) {
      *error = QStringLiteral("写入 active_mapping.json 失败：%1").arg(output.errorString());
    }
    return false;
  }
  if (!output.commit()) {
    if (error != nullptr) {
      *error = QStringLiteral("提交 active_mapping.json 失败：%1").arg(output.errorString());
    }
    return false;
  }
  return true;
}

bool writeActiveMappingSnapshot(
    const std::filesystem::path &directory, CalibrationModel activeModel,
    const ModelComparison &comparison, int nearEyeInputRotationDegrees,
    const ActiveMappingSnapshotContext &context, QString *error) {
  if (context.kind == ActiveMappingSnapshotKind::Monocular) {
    return writeActiveMappingSnapshot(directory, activeModel, comparison,
                                      nearEyeInputRotationDegrees, error);
  }
  if ((nearEyeInputRotationDegrees != 0 && nearEyeInputRotationDegrees != 180) ||
      (context.rightNearEyeInputRotationDegrees != 0 &&
       context.rightNearEyeInputRotationDegrees != 180)) {
    if (error != nullptr) {
      *error = QStringLiteral("Near-eye input rotation must be 0 or 180 degrees.");
    }
    return false;
  }

  std::error_code createError;
  std::filesystem::create_directories(directory, createError);
  if (createError) {
    if (error != nullptr) {
      *error = QStringLiteral("Unable to create mapping snapshot directory: %1")
                   .arg(QString::fromStdString(createError.message()));
    }
    return false;
  }

  const bool geometry =
      context.kind == ActiveMappingSnapshotKind::PupilLabsGeometry;
  const bool active =
      context.sceneIntrinsics != nullptr && context.sceneIntrinsics->valid &&
      (geometry
           ? context.binocularModel != nullptr && context.binocularModel->valid
           : context.cyclopeanModel != nullptr && context.cyclopeanModel->valid &&
                 context.cyclopeanModel->rig.valid &&
                 context.cyclopeanModel->mapping.report.valid);
  const QString requestedModel = activeMappingKindName(context.kind);

  QJsonObject root;
  root.insert(QStringLiteral("schema_version"), 3);
  root.insert(QStringLiteral("active"), active);
  root.insert(QStringLiteral("selected_model"),
              active ? requestedModel : QStringLiteral("none"));
  root.insert(QStringLiteral("requested_model"), requestedModel);
  root.insert(QStringLiteral("mapping_mode"), requestedModel);
  root.insert(QStringLiteral("status"),
              active ? QStringLiteral("active") : QStringLiteral("inactive"));
  root.insert(
      QStringLiteral("status_reason"),
      active
          ? QStringLiteral("Immutable snapshot of the active binocular mapping model.")
          : geometry
                ? QStringLiteral("Pupil Labs binocular geometry model or scene intrinsics are invalid.")
                : QStringLiteral("Cyclopean quadratic model, rig, or scene intrinsics are invalid."));
  root.insert(QStringLiteral("near_eye_gaze_source"),
              QStringLiteral("pye3d sphere_center/circle_normal/phi/theta"));
  root.insert(QStringLiteral("near_eye_input_rotation_degrees"),
              nearEyeInputRotationDegrees);
  root.insert(QStringLiteral("right_near_eye_input_rotation_degrees"),
              context.rightNearEyeInputRotationDegrees);
  root.insert(QStringLiteral("map_t6"), mapT6Json(comparison.mapT6, true));
  root.insert(QStringLiteral("gaze_angles_quadratic"),
              quadraticJson(comparison.quadratic, true));
  root.insert(QStringLiteral("pupil_labs_binocular_3d"),
              binocularModelJson(context.binocularModel));
  root.insert(QStringLiteral("cyclopean_quadratic"),
              cyclopeanQuadraticJson(context.cyclopeanModel));
  root.insert(QStringLiteral("scene_intrinsics"),
              context.sceneIntrinsics != nullptr
                  ? sceneIntrinsicsJson(*context.sceneIntrinsics)
                  : QJsonObject{{QStringLiteral("valid"), false}});

  const QString outputPath =
      QString::fromStdWString((directory / "active_mapping.json").wstring());
  QSaveFile output(outputPath);
  if (!output.open(QIODevice::WriteOnly)) {
    if (error != nullptr) {
      *error = QStringLiteral("Unable to write active_mapping.json: %1")
                   .arg(output.errorString());
    }
    return false;
  }
  const QByteArray contents = QJsonDocument(root).toJson(QJsonDocument::Indented);
  if (output.write(contents) != contents.size()) {
    if (error != nullptr) {
      *error = QStringLiteral("Unable to complete active_mapping.json: %1")
                   .arg(output.errorString());
    }
    return false;
  }
  if (!output.commit()) {
    if (error != nullptr) {
      *error = QStringLiteral("Unable to commit active_mapping.json: %1")
                   .arg(output.errorString());
    }
    return false;
  }
  return true;
}


bool CxCy2UvQuadraticModel::predict(double cx, double cy, QPointF *prediction) const {
  if (!valid || prediction == nullptr || !std::isfinite(cx) || !std::isfinite(cy)) {
    return false;
  }
  const double cx2 = cx * cx;
  const double cy2 = cy * cy;
  const double u = uCoefficients[0] + uCoefficients[1] * cx + uCoefficients[2] * cy +
                   uCoefficients[3] * cx2 + uCoefficients[4] * cy2;
  const double v = vCoefficients[0] + vCoefficients[1] * cx + vCoefficients[2] * cy +
                   vCoefficients[3] * cx2 + vCoefficients[4] * cy2;
  if (!std::isfinite(u) || !std::isfinite(v)) {
    return false;
  }
  *prediction = QPointF(u, v);
  return true;
}

bool BinocularCxCy2UvModel::predictLive(bool leftDetected, double leftCx, double leftCy,
                                        bool rightDetected, double rightCx, double rightCy,
                                        QPointF *prediction) const {
  if (prediction == nullptr) {
    return false;
  }
  QPointF leftPt;
  const bool leftOk = leftDetected && leftEye.predict(leftCx, leftCy, &leftPt);
  QPointF rightPt;
  const bool rightOk = rightDetected && rightEye.predict(rightCx, rightCy, &rightPt);
  if (leftOk && rightOk) {
    *prediction = QPointF(0.5 * (leftPt.x() + rightPt.x()),
                          0.5 * (leftPt.y() + rightPt.y()));
    return true;
  }
  if (leftOk) {
    *prediction = leftPt;
    return true;
  }
  if (rightOk) {
    *prediction = rightPt;
    return true;
  }
  return false;
}

namespace {

bool solveCxCy2UvOlsSvd(const std::vector<CxCyCalibrationPoint> &points,
                        std::array<double, 5> *uCoeff,
                        std::array<double, 5> *vCoeff) {
  if (points.size() < 5 || uCoeff == nullptr || vCoeff == nullptr) {
    return false;
  }
  const int n = static_cast<int>(points.size());
  cv::Mat design(n, 5, CV_64F);
  cv::Mat targetU(n, 1, CV_64F);
  cv::Mat targetV(n, 1, CV_64F);
  for (int row = 0; row < n; ++row) {
    const CxCyCalibrationPoint &pt = points[static_cast<std::size_t>(row)];
    if (!std::isfinite(pt.cx) || !std::isfinite(pt.cy) ||
        !std::isfinite(pt.u) || !std::isfinite(pt.v)) {
      return false;
    }
    design.at<double>(row, 0) = 1.0;
    design.at<double>(row, 1) = pt.cx;
    design.at<double>(row, 2) = pt.cy;
    design.at<double>(row, 3) = pt.cx * pt.cx;
    design.at<double>(row, 4) = pt.cy * pt.cy;
    targetU.at<double>(row, 0) = pt.u;
    targetV.at<double>(row, 0) = pt.v;
  }
  cv::Mat solU;
  cv::Mat solV;
  if (!cv::solve(design, targetU, solU, cv::DECOMP_SVD) ||
      !cv::solve(design, targetV, solV, cv::DECOMP_SVD) ||
      solU.rows != 5 || solV.rows != 5) {
    return false;
  }
  for (int i = 0; i < 5; ++i) {
    const double a = solU.at<double>(i, 0);
    const double b = solV.at<double>(i, 0);
    if (!std::isfinite(a) || !std::isfinite(b)) {
      return false;
    }
    (*uCoeff)[static_cast<std::size_t>(i)] = a;
    (*vCoeff)[static_cast<std::size_t>(i)] = b;
  }
  return true;
}

QJsonObject cxCyEyeModelJson(const CxCy2UvQuadraticModel &eye) {
  QJsonObject obj;
  obj.insert(QStringLiteral("valid"), eye.valid);
  if (!eye.failureReason.isEmpty()) {
    obj.insert(QStringLiteral("failure_reason"), eye.failureReason);
  }
  obj.insert(QStringLiteral("sample_count"), eye.sampleCount);
  obj.insert(QStringLiteral("point_count"), eye.pointCount);
  QJsonArray uArr;
  QJsonArray vArr;
  for (int i = 0; i < 5; ++i) {
    uArr.push_back(eye.uCoefficients[static_cast<std::size_t>(i)]);
    vArr.push_back(eye.vCoefficients[static_cast<std::size_t>(i)]);
  }
  obj.insert(QStringLiteral("u_coefficients"), uArr);
  obj.insert(QStringLiteral("v_coefficients"), vArr);
  if (eye.validationReport.validationCount > 0 &&
      std::isfinite(eye.validationReport.validationMeanErrorPx)) {
    obj.insert(QStringLiteral("loocv_mean_error_px"),
               eye.validationReport.validationMeanErrorPx);
    obj.insert(QStringLiteral("loocv_p95_error_px"),
               eye.validationReport.validationP95ErrorPx);
  }
  return obj;
}

} // namespace

CxCy2UvQuadraticModel fitCxCy2UvQuadraticModel(
    const std::vector<CxCyCalibrationPoint> &points,
    const SceneCameraIntrinsics &intrinsics) {
  CxCy2UvQuadraticModel model;
  model.imageWidth = intrinsics.valid ? intrinsics.imageWidth : 1920;
  model.imageHeight = intrinsics.valid ? intrinsics.imageHeight : 1080;

  std::vector<CxCyCalibrationPoint> validPoints;
  validPoints.reserve(points.size());
  std::set<int> distinctPoints;
  for (const CxCyCalibrationPoint &pt : points) {
    if (std::isfinite(pt.cx) && std::isfinite(pt.cy) &&
        std::isfinite(pt.u) && std::isfinite(pt.v)) {
      validPoints.push_back(pt);
      if (pt.pointIndex > 0) {
        distinctPoints.insert(pt.pointIndex);
      }
    }
  }
  model.sampleCount = static_cast<int>(validPoints.size());
  model.pointCount = distinctPoints.empty()
                         ? static_cast<int>(validPoints.size())
                         : static_cast<int>(distinctPoints.size());
  if (validPoints.size() < 5) {
    model.failureReason = QStringLiteral("至少需要 5 个检出的校准点，当前仅有 %1 个。")
                              .arg(validPoints.size());
    return model;
  }
  if (!distinctPoints.empty() && distinctPoints.size() < 5) {
    model.failureReason = QStringLiteral("至少需要 5 个不同校准点，当前仅有 %1 个。")
                              .arg(distinctPoints.size());
    return model;
  }
  if (!solveCxCy2UvOlsSvd(validPoints, &model.uCoefficients, &model.vCoefficients)) {
    model.failureReason = QStringLiteral("cxcy2uv_quadratic SVD 最小二乘求解失败。");
    return model;
  }
  model.valid = true;
  model.validationReport.valid = true;
  model.validationReport.trainingCount = static_cast<int>(validPoints.size());

  // Leave-one-point-out cross-validation (when >= 6 distinct points are available).
  if (distinctPoints.size() >= 6) {
    std::vector<double> loocvPx;
    std::vector<double> loocvDeg;
    int folds = 0;
    for (int heldOut : distinctPoints) {
      std::vector<CxCyCalibrationPoint> train;
      std::vector<CxCyCalibrationPoint> val;
      for (const CxCyCalibrationPoint &pt : validPoints) {
        if (pt.pointIndex == heldOut) {
          val.push_back(pt);
        } else {
          train.push_back(pt);
        }
      }
      CxCy2UvQuadraticModel foldModel;
      if (!solveCxCy2UvOlsSvd(train, &foldModel.uCoefficients, &foldModel.vCoefficients)) {
        continue;
      }
      foldModel.valid = true;
      ++folds;
      for (const CxCyCalibrationPoint &pt : val) {
        QPointF pred;
        if (!foldModel.predict(pt.cx, pt.cy, &pred)) {
          continue;
        }
        loocvPx.push_back(std::hypot(pred.x() - pt.u, pred.y() - pt.v));
        double deg = 0.0;
        if (intrinsics.valid &&
            angularErrorDegrees(pred, QPointF(pt.u, pt.v), intrinsics, &deg)) {
          loocvDeg.push_back(deg);
        }
      }
    }
    if (!loocvPx.empty()) {
      model.validationReport.validationFoldCount = folds;
      model.validationReport.validationCount = static_cast<int>(loocvPx.size());
      model.validationReport.validationMeanErrorPx =
          std::accumulate(loocvPx.begin(), loocvPx.end(), 0.0) /
          static_cast<double>(loocvPx.size());
      model.validationReport.validationP95ErrorPx = percentile95(loocvPx);
      if (!loocvDeg.empty()) {
        model.validationReport.validationMeanAngularErrorDeg =
            std::accumulate(loocvDeg.begin(), loocvDeg.end(), 0.0) /
            static_cast<double>(loocvDeg.size());
        model.validationReport.validationP95AngularErrorDeg = percentile95(loocvDeg);
      }
    }
  }
  return model;
}

BinocularCxCy2UvModel fitBinocularCxCy2UvModel(
    const std::vector<NinePointSample> &samples,
    bool binocularMode,
    const SceneCameraIntrinsics &intrinsics) {
  BinocularCxCy2UvModel result;
  std::vector<CxCyCalibrationPoint> leftPoints;
  std::vector<CxCyCalibrationPoint> rightPoints;
  leftPoints.reserve(samples.size());
  rightPoints.reserve(samples.size());
  for (const NinePointSample &s : samples) {
    if (!finitePoint(s.targetPx)) {
      continue;
    }
    const bool hasLeft = s.leftPupilValid ||
                         (std::isfinite(s.pupilCenterPx.x()) && std::isfinite(s.pupilCenterPx.y()) &&
                          (s.pupilCenterPx.x() != 0.0 || s.pupilCenterPx.y() != 0.0));
    if (hasLeft) {
      leftPoints.push_back(CxCyCalibrationPoint{
          s.pointIndex, s.pupilCenterPx.x(), s.pupilCenterPx.y(),
          s.targetPx.x(), s.targetPx.y()});
    }
    if (binocularMode && s.rightPupilValid &&
        std::isfinite(s.rightPupilCenterPx.x()) && std::isfinite(s.rightPupilCenterPx.y())) {
      rightPoints.push_back(CxCyCalibrationPoint{
          s.pointIndex, s.rightPupilCenterPx.x(), s.rightPupilCenterPx.y(),
          s.targetPx.x(), s.targetPx.y()});
    }
  }
  result.leftEye = fitCxCy2UvQuadraticModel(leftPoints, intrinsics);
  if (binocularMode) {
    result.rightEye = fitCxCy2UvQuadraticModel(rightPoints, intrinsics);
  }
  return result;
}

bool writeCxCy2UvMappingJson(
    const std::filesystem::path &directory,
    const BinocularCxCy2UvModel &model,
    bool binocularMode,
    int sceneWidth,
    int sceneHeight,
    QString *error) {
  if (directory.empty()) {
    if (error != nullptr) {
      *error = QStringLiteral("cxcy2uv_mapping.json output directory is empty.");
    }
    return false;
  }
  std::error_code dirErr;
  std::filesystem::create_directories(directory, dirErr);
  if (dirErr) {
    if (error != nullptr) {
      *error = QStringLiteral("Unable to create directory for cxcy2uv_mapping.json: %1")
                   .arg(QString::fromStdString(dirErr.message()));
    }
    return false;
  }

  QJsonObject root;
  root.insert(QStringLiteral("schema_version"), 1);
  root.insert(QStringLiteral("model"), QStringLiteral("cxcy2uv_quadratic"));
  root.insert(QStringLiteral("solver"), QStringLiteral("ols_svd"));
  root.insert(QStringLiteral("features"),
              QJsonArray{QStringLiteral("1"), QStringLiteral("cx"), QStringLiteral("cy"),
                         QStringLiteral("cx^2"), QStringLiteral("cy^2")});
  root.insert(QStringLiteral("binocular_mode"), binocularMode);
  root.insert(QStringLiteral("scene_width_px"), sceneWidth);
  root.insert(QStringLiteral("scene_height_px"), sceneHeight);
  root.insert(QStringLiteral("valid"), model.valid());
  root.insert(QStringLiteral("primary_eye"), cxCyEyeModelJson(model.leftEye));
  if (binocularMode) {
    root.insert(QStringLiteral("left_eye"), cxCyEyeModelJson(model.leftEye));
    root.insert(QStringLiteral("right_eye"), cxCyEyeModelJson(model.rightEye));
  }

  const QString outputPath =
      QString::fromStdWString((directory / "cxcy2uv_mapping.json").wstring());
  QSaveFile output(outputPath);
  if (!output.open(QIODevice::WriteOnly)) {
    if (error != nullptr) {
      *error = QStringLiteral("Unable to write cxcy2uv_mapping.json: %1")
                   .arg(output.errorString());
    }
    return false;
  }
  const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
  if (output.write(bytes) != bytes.size() || !output.commit()) {
    if (error != nullptr) {
      *error = QStringLiteral("Unable to save cxcy2uv_mapping.json: %1")
                   .arg(output.errorString());
    }
    return false;
  }
  return true;
}

} // namespace etcap
