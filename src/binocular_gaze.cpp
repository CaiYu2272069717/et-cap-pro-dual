// Behavioral C++ port of Pupil Labs pupil (LGPL-3.0), pinned at revision
// 7a3cd9e8d2e54ac123ab0ed292d741732db899a2. Audited Python sources:
// - pupil_src/shared_modules/gaze_mapping/matching.py
// - pupil_src/shared_modules/gaze_mapping/gazer_3d/calibrate_3d.py
// - pupil_src/shared_modules/gaze_mapping/gazer_3d/bundle_adjustment.py
// - pupil_src/shared_modules/gaze_mapping/gazer_3d/gazer_headset.py
#include "binocular_gaze.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

#include <opencv2/calib3d.hpp>

namespace etcap {
namespace {

constexpr int kMaximumBundleAdjustmentIterations = 100;
constexpr double kPi = 3.141592653589793238462643383279502884;

bool finiteVector(const cv::Vec3d &value) {
  return std::isfinite(value[0]) && std::isfinite(value[1]) && std::isfinite(value[2]);
}

bool validMatcherDatum(const BinocularEyeObservation &datum) {
  return datum.eyeId >= 0 && datum.eyeId <= 1 &&
         std::isfinite(datum.timestampSeconds) && std::isfinite(datum.confidence) &&
         datum.confidence >= 0.0 && datum.confidence <= 1.0;
}

bool validGazeGeometry(const BinocularEyeObservation &datum) {
  if (!validMatcherDatum(datum) || !datum.valid || !finiteVector(datum.sphereCenter) ||
      !finiteVector(datum.circleNormal)) {
    return false;
  }
  const double normalLength = cv::norm(datum.circleNormal);
  return std::isfinite(normalLength) && normalLength > 1e-12;
}

bool normalizedVector(const cv::Vec3d &value, cv::Vec3d *normalized) {
  if (normalized == nullptr || !finiteVector(value)) {
    return false;
  }
  const double length = cv::norm(value);
  if (!std::isfinite(length) || length <= 1e-12) {
    return false;
  }
  *normalized = value * (1.0 / length);
  return finiteVector(*normalized);
}

double clampDot(double value) {
  return std::clamp(value, -1.0, 1.0);
}

double angleDegrees(const cv::Vec3d &a, const cv::Vec3d &b) {
  cv::Vec3d normalizedA;
  cv::Vec3d normalizedB;
  if (!normalizedVector(a, &normalizedA) || !normalizedVector(b, &normalizedB)) {
    return std::numeric_limits<double>::infinity();
  }
  return std::acos(clampDot(normalizedA.dot(normalizedB))) * 180.0 / kPi;
}

bool finiteMatrix(const cv::Matx44d &matrix) {
  for (double value : matrix.val) {
    if (!std::isfinite(value)) {
      return false;
    }
  }
  return true;
}

bool finiteMatrix(const cv::Matx33d &matrix) {
  for (double value : matrix.val) {
    if (!std::isfinite(value)) {
      return false;
    }
  }
  return true;
}

cv::Matx33d poseRotation(const cv::Matx44d &pose) {
  return {pose(0, 0), pose(0, 1), pose(0, 2), pose(1, 0), pose(1, 1),
          pose(1, 2), pose(2, 0), pose(2, 1), pose(2, 2)};
}

cv::Vec3d transformPoint(const cv::Matx44d &pose, const cv::Vec3d &point) {
  return poseRotation(pose) * point + cv::Vec3d(pose(0, 3), pose(1, 3), pose(2, 3));
}

bool validRig(const BinocularRigExtrinsics &rig) {
  if (!rig.valid) {
    return false;
  }
  for (const cv::Matx44d &pose : rig.eyeCameraToScene) {
    const cv::Matx33d rotation = poseRotation(pose);
    const double determinant = cv::determinant(cv::Mat(rotation));
    if (!finiteMatrix(pose) || !finiteMatrix(rotation) || !std::isfinite(determinant) ||
        std::abs(determinant - 1.0) > 1e-6 ||
        cv::norm(cv::Mat(rotation.t() * rotation), cv::Mat(cv::Matx33d::eye())) > 1e-6 ||
        std::abs(pose(3, 0)) > 1e-12 || std::abs(pose(3, 1)) > 1e-12 ||
        std::abs(pose(3, 2)) > 1e-12 || std::abs(pose(3, 3) - 1.0) > 1e-12) {
      return false;
    }
  }
  return true;
}

void setError(std::string *error, std::string message) {
  if (error != nullptr) {
    *error = std::move(message);
  }
}

bool readVector3(const cv::FileNode &parent, const char *name, cv::Vec3d *value,
                 std::string *error) {
  if (value == nullptr) {
    setError(error, std::string("Output is null while reading ") + name + '.');
    return false;
  }
  const cv::FileNode node = parent[name];
  if (node.empty() || !node.isSeq() || node.size() != 3) {
    setError(error, std::string("Lite rig field must contain three values: ") + name);
    return false;
  }
  int index = 0;
  for (auto iterator = node.begin(); iterator != node.end(); ++iterator, ++index) {
    (*iterator) >> (*value)[index];
  }
  if (!finiteVector(*value)) {
    setError(error, std::string("Lite rig field contains non-finite values: ") + name);
    return false;
  }
  return true;
}

cv::Vec3d wearerToOpenCv(const cv::Vec3d &value) {
  return cv::Vec3d(value[0], -value[1], value[2]);
}

bool buildMeasuredEyePose(const cv::FileNode &node, double processedImageXToRigXScale,
                          cv::Matx44d *pose, std::string *error) {
  if (node.empty()) {
    setError(error, "Lite rig is missing an eye-camera measurement.");
    return false;
  }
  if (pose == nullptr) {
    setError(error, "Lite rig pose output is null.");
    return false;
  }
  cv::Vec3d positionWearer;
  cv::Vec3d opticalAxisWearer;
  if (!readVector3(node, "position_mm", &positionWearer, error) ||
      !readVector3(node, "optical_axis", &opticalAxisWearer, error)) {
    return false;
  }
  const cv::Vec3d position = wearerToOpenCv(positionWearer);
  cv::Vec3d cameraZ;
  if (!normalizedVector(wearerToOpenCv(opticalAxisWearer), &cameraZ)) {
    setError(error, "Lite eye-camera optical axis is invalid.");
    return false;
  }
  cv::Vec3d cameraX;
  if (!normalizedVector(cv::Vec3d(processedImageXToRigXScale, 0.0, 0.0), &cameraX)) {
    setError(error, "Lite processed-image horizontal-axis scale is invalid.");
    return false;
  }
  cv::Vec3d cameraY;
  if (!normalizedVector(cameraZ.cross(cameraX), &cameraY) ||
      !normalizedVector(cameraY.cross(cameraZ), &cameraX)) {
    setError(error, "Lite eye-camera axes are degenerate.");
    return false;
  }
  const cv::Matx33d rotation(cameraX[0], cameraY[0], cameraZ[0],
                             cameraX[1], cameraY[1], cameraZ[1],
                             cameraX[2], cameraY[2], cameraZ[2]);
  const double determinant = cv::determinant(cv::Mat(rotation));
  if (!finiteMatrix(rotation) || !std::isfinite(determinant) ||
      std::abs(determinant - 1.0) > 1e-9) {
    setError(error, "Lite eye-camera orientation is not a proper rotation.");
    return false;
  }
  cv::Matx44d loaded = cv::Matx44d::eye();
  for (int row = 0; row < 3; ++row) {
    for (int column = 0; column < 3; ++column) {
      loaded(row, column) = rotation(row, column);
    }
    loaded(row, 3) = position[row];
  }
  *pose = loaded;
  return true;
}

bool validCalibrationSample(const BinocularCalibrationSample &sample) {
  cv::Vec3d sceneRay;
  return normalizedVector(sample.sceneRay, &sceneRay) && validGazeGeometry(sample.eye0) &&
         validGazeGeometry(sample.eye1) && sample.eye0.eyeId == 0 && sample.eye1.eyeId == 1;
}

cv::Matx33d rotationMatrix(const cv::Vec3d &rotationVector) {
  cv::Mat matrix;
  cv::Rodrigues(rotationVector, matrix);
  return {matrix.at<double>(0, 0), matrix.at<double>(0, 1), matrix.at<double>(0, 2),
          matrix.at<double>(1, 0), matrix.at<double>(1, 1), matrix.at<double>(1, 2),
          matrix.at<double>(2, 0), matrix.at<double>(2, 1), matrix.at<double>(2, 2)};
}

bool rotationVector(const cv::Matx33d &rotation, cv::Vec3d *vector) {
  if (vector == nullptr || !finiteMatrix(rotation)) {
    return false;
  }
  cv::Mat matrix(rotation);
  cv::Mat rvec;
  cv::Rodrigues(matrix, rvec);
  *vector = cv::Vec3d(rvec.at<double>(0), rvec.at<double>(1), rvec.at<double>(2));
  return finiteVector(*vector);
}

bool initialRotation(const std::vector<BinocularCalibrationSample> &samples, int eyeId,
                     cv::Vec3d *rotationVector) {
  if (rotationVector == nullptr || samples.empty()) {
    return false;
  }
  cv::Mat pupilNormals(static_cast<int>(samples.size()), 3, CV_64F);
  cv::Mat sceneRays(static_cast<int>(samples.size()), 3, CV_64F);
  for (int row = 0; row < static_cast<int>(samples.size()); ++row) {
    const BinocularEyeObservation &eye =
        eyeId == 0 ? samples[static_cast<std::size_t>(row)].eye0
                   : samples[static_cast<std::size_t>(row)].eye1;
    cv::Vec3d pupilNormal;
    cv::Vec3d sceneRay;
    if (!normalizedVector(eye.circleNormal, &pupilNormal) ||
        !normalizedVector(samples[static_cast<std::size_t>(row)].sceneRay, &sceneRay)) {
      return false;
    }
    for (int column = 0; column < 3; ++column) {
      pupilNormals.at<double>(row, column) = pupilNormal[column];
      sceneRays.at<double>(row, column) = sceneRay[column];
    }
  }

  cv::Mat pupilCentroid;
  cv::Mat sceneCentroid;
  cv::reduce(pupilNormals, pupilCentroid, 0, cv::REDUCE_AVG, CV_64F);
  cv::reduce(sceneRays, sceneCentroid, 0, cv::REDUCE_AVG, CV_64F);
  cv::Mat centeredPupil = pupilNormals - cv::repeat(pupilCentroid, pupilNormals.rows, 1);
  cv::Mat centeredScene = sceneRays - cv::repeat(sceneCentroid, sceneRays.rows, 1);
  const cv::Mat covariance = centeredScene.t() * centeredPupil;
  cv::SVD svd(covariance, cv::SVD::FULL_UV);
  cv::Mat correction = cv::Mat::eye(3, 3, CV_64F);
  if (cv::determinant(svd.u * svd.vt) < 0.0) {
    correction.at<double>(2, 2) = -1.0;
  }
  const cv::Mat rotation = svd.u * correction * svd.vt;
  cv::Mat rvec;
  cv::Rodrigues(rotation, rvec);
  *rotationVector = cv::Vec3d(rvec.at<double>(0), rvec.at<double>(1), rvec.at<double>(2));
  return finiteVector(*rotationVector);
}

bool calibrationResiduals(const std::vector<BinocularCalibrationSample> &samples,
                          const BinocularRigExtrinsics &rig,
                          const cv::Mat &parameters, cv::Mat *residuals) {
  if (residuals == nullptr || parameters.type() != CV_64F || parameters.cols != 1 ||
      parameters.rows != 6 + static_cast<int>(samples.size()) * 3) {
    return false;
  }
  const cv::Vec3d rotation0(parameters.at<double>(0), parameters.at<double>(1),
                            parameters.at<double>(2));
  const cv::Vec3d rotation1(parameters.at<double>(3), parameters.at<double>(4),
                            parameters.at<double>(5));
  const cv::Matx33d matrix0 = rotationMatrix(rotation0);
  const cv::Matx33d matrix1 = rotationMatrix(rotation1);
  const cv::Matx33d eyeCameraRotation0 = poseRotation(rig.eyeCameraToScene[0]);
  const cv::Matx33d eyeCameraRotation1 = poseRotation(rig.eyeCameraToScene[1]);
  cv::Mat output(static_cast<int>(samples.size()) * 9, 1, CV_64F);

  for (int index = 0; index < static_cast<int>(samples.size()); ++index) {
    const BinocularCalibrationSample &sample = samples[static_cast<std::size_t>(index)];
    cv::Vec3d sceneRay;
    cv::Vec3d eye0Normal;
    cv::Vec3d eye1Normal;
    if (!normalizedVector(sample.sceneRay, &sceneRay) ||
        !normalizedVector(sample.eye0.circleNormal, &eye0Normal) ||
        !normalizedVector(sample.eye1.circleNormal, &eye1Normal)) {
      return false;
    }
    const int parameterOffset = 6 + index * 3;
    const cv::Vec3d target(parameters.at<double>(parameterOffset),
                           parameters.at<double>(parameterOffset + 1),
                           parameters.at<double>(parameterOffset + 2));
    const cv::Vec3d eye0Center =
        transformPoint(rig.eyeCameraToScene[0], sample.eye0.sphereCenter);
    const cv::Vec3d eye1Center =
        transformPoint(rig.eyeCameraToScene[1], sample.eye1.sphereCenter);
    cv::Vec3d worldDirection;
    cv::Vec3d eye0Direction;
    cv::Vec3d eye1Direction;
    if (!normalizedVector(target, &worldDirection) ||
        !normalizedVector(target - eye0Center, &eye0Direction) ||
        !normalizedVector(target - eye1Center, &eye1Direction)) {
      return false;
    }
    const std::array<cv::Vec3d, 3> blocks = {
        sceneRay - worldDirection,
        matrix0 * eyeCameraRotation0 * eye0Normal - eye0Direction,
        matrix1 * eyeCameraRotation1 * eye1Normal - eye1Direction};
    int residualOffset = index * 9;
    for (const cv::Vec3d &block : blocks) {
      for (int component = 0; component < 3; ++component) {
        output.at<double>(residualOffset++) = block[component];
      }
    }
  }
  *residuals = std::move(output);
  return true;
}

double residualCost(const cv::Mat &residuals) {
  return 0.5 * residuals.dot(residuals);
}

bool runBundleAdjustment(const std::vector<BinocularCalibrationSample> &samples,
                         const BinocularRigExtrinsics &rig, cv::Mat *parameters,
                         double *finalCost) {
  if (parameters == nullptr || finalCost == nullptr) {
    return false;
  }
  cv::Mat residuals;
  if (!calibrationResiduals(samples, rig, *parameters, &residuals)) {
    return false;
  }
  double cost = residualCost(residuals);
  double lambda = 1e-3;
  bool acceptedStep = false;

  for (int iteration = 0; iteration < kMaximumBundleAdjustmentIterations; ++iteration) {
    cv::Mat jacobian(residuals.rows, parameters->rows, CV_64F);
    for (int column = 0; column < parameters->rows; ++column) {
      cv::Mat perturbed = parameters->clone();
      const double step = column < 6 ? 1e-6 : 1e-3;
      perturbed.at<double>(column) += step;
      cv::Mat perturbedResiduals;
      if (!calibrationResiduals(samples, rig, perturbed, &perturbedResiduals)) {
        return false;
      }
      const cv::Mat residualDelta = perturbedResiduals - residuals;
      residualDelta.copyTo(jacobian.col(column));
      jacobian.col(column) *= 1.0 / step;
    }

    cv::Mat normalMatrix = jacobian.t() * jacobian;
    const cv::Mat gradient = jacobian.t() * residuals;
    for (int diagonal = 0; diagonal < normalMatrix.rows; ++diagonal) {
      const double scale = std::max(1e-12, normalMatrix.at<double>(diagonal, diagonal));
      normalMatrix.at<double>(diagonal, diagonal) += lambda * scale;
    }
    cv::Mat delta;
    if (!cv::solve(normalMatrix, -gradient, delta, cv::DECOMP_SVD) || !cv::checkRange(delta)) {
      return false;
    }
    if (cv::norm(delta) <= 1e-8) {
      break;
    }

    const cv::Mat candidate = *parameters + delta;
    cv::Mat candidateResiduals;
    if (!calibrationResiduals(samples, rig, candidate, &candidateResiduals)) {
      lambda = std::min(lambda * 10.0, 1e12);
      continue;
    }
    const double candidateCost = residualCost(candidateResiduals);
    if (std::isfinite(candidateCost) && candidateCost < cost) {
      const double improvement = cost - candidateCost;
      candidate.copyTo(*parameters);
      residuals = std::move(candidateResiduals);
      cost = candidateCost;
      lambda = std::max(lambda * 0.3, 1e-12);
      acceptedStep = true;
      if (improvement <= 1e-12 * std::max(1.0, cost)) {
        break;
      }
    } else {
      lambda = std::min(lambda * 10.0, 1e12);
    }
  }
  *finalCost = cost;
  return acceptedStep || std::isfinite(cost);
}

bool nearestLineMidpoint(const cv::Vec3d &point0, const cv::Vec3d &direction0,
                         const cv::Vec3d &point1, const cv::Vec3d &direction1,
                         cv::Vec3d *midpoint, double *separation) {
  if (midpoint == nullptr || separation == nullptr) {
    return false;
  }
  const cv::Vec3d delta = point0 - point1;
  const double a = direction0.dot(direction0);
  const double b = direction0.dot(direction1);
  const double c = direction1.dot(direction1);
  const double d = direction0.dot(delta);
  const double e = direction1.dot(delta);
  const double denominator = a * c - b * b;
  if (!std::isfinite(denominator) || std::abs(denominator) <= 1e-12) {
    return false;
  }
  const double distance0 = (b * e - c * d) / denominator;
  const double distance1 = (a * e - b * d) / denominator;
  const cv::Vec3d closest0 = point0 + direction0 * distance0;
  const cv::Vec3d closest1 = point1 + direction1 * distance1;
  *midpoint = (closest0 + closest1) * 0.5;
  *separation = cv::norm(closest0 - closest1);
  return finiteVector(*midpoint) && std::isfinite(*separation);
}

BinocularPupilMatch makeMatch(std::vector<BinocularEyeObservation> observations) {
  BinocularPupilMatch match;
  if (observations.empty()) {
    return match;
  }
  double timestampSum = 0.0;
  double confidenceSum = 0.0;
  for (const BinocularEyeObservation &observation : observations) {
    timestampSum += observation.timestampSeconds;
    confidenceSum += observation.confidence;
  }
  const double count = static_cast<double>(observations.size());
  match.timestampSeconds = timestampSum / count;
  match.confidence = confidenceSum / count;
  match.observations = std::move(observations);
  return match;
}

double meanFramePeriod(const std::deque<BinocularEyeObservation> &cache) {
  if (cache.size() < 2) {
    return 0.0;
  }
  double total = 0.0;
  for (std::size_t index = 1; index < cache.size(); ++index) {
    total += cache[index].timestampSeconds - cache[index - 1].timestampSeconds;
  }
  return total / static_cast<double>(cache.size() - 1);
}

} // namespace

bool loadLiteBinocularRigExtrinsics(const std::filesystem::path &path,
                                    BinocularRigExtrinsics *rig,
                                    std::string *error) {
  if (rig == nullptr) {
    setError(error, "Lite binocular rig output is null.");
    return false;
  }
  *rig = BinocularRigExtrinsics{};
  try {
    cv::FileStorage storage(path.string(), cv::FileStorage::READ);
    if (!storage.isOpened()) {
      setError(error, "Could not open Lite eye calibration: " + path.string());
      return false;
    }
    const cv::FileNode measurement = storage["rig_extrinsics_measurement"];
    if (measurement.empty()) {
      setError(error, "Lite eye calibration is missing rig_extrinsics_measurement.");
      return false;
    }
    std::string units;
    measurement["units"] >> units;
    if (units != "mm") {
      setError(error, "Lite rig positions must use millimetres.");
      return false;
    }
    double processedImageXToRigXScale = 0.0;
    measurement["processed_image_x_to_rig_x_scale"] >> processedImageXToRigXScale;
    if (!std::isfinite(processedImageXToRigXScale) ||
        std::abs(processedImageXToRigXScale + 1.0) > 1e-12) {
      setError(error, "Lite processed image right must map to the wearer's left.");
      return false;
    }
    cv::Vec3d axisScale;
    if (!readVector3(measurement, "wearer_to_opencv_axis_scale", &axisScale, error) ||
        cv::norm(axisScale - cv::Vec3d(1.0, -1.0, 1.0)) > 1e-12) {
      setError(error, "Lite wearer-to-OpenCV axis conversion must be [1,-1,1].");
      return false;
    }

    BinocularRigExtrinsics loaded;
    // Pupil eye 0 is right; Pupil eye 1 is left.
    if (!buildMeasuredEyePose(measurement["right_eye_camera"],
                              processedImageXToRigXScale,
                              &loaded.eyeCameraToScene[0], error) ||
        !buildMeasuredEyePose(measurement["left_eye_camera"],
                              processedImageXToRigXScale,
                              &loaded.eyeCameraToScene[1], error)) {
      return false;
    }
    loaded.valid = true;
    loaded.sourcePath = path.string();
    *rig = std::move(loaded);
    if (error != nullptr) {
      error->clear();
    }
    return true;
  } catch (const cv::Exception &exception) {
    setError(error, std::string("Could not parse Lite rig extrinsics: ") + exception.what());
    return false;
  }
}

double RealtimeBinocularMatcher::estimateFramePeriod() {
  const bool eye0Valid = caches_[0].size() >= 2;
  const bool eye1Valid = caches_[1].size() >= 2;
  double rawFramePeriod = recentFramePeriodSeconds_;
  if (eye0Valid && eye1Valid) {
    rawFramePeriod = std::max(meanFramePeriod(caches_[0]), meanFramePeriod(caches_[1]));
  } else if (eye0Valid) {
    rawFramePeriod = meanFramePeriod(caches_[0]);
  } else if (eye1Valid) {
    rawFramePeriod = meanFramePeriod(caches_[1]);
  } else {
    return recentFramePeriodSeconds_;
  }
  if (!std::isfinite(rawFramePeriod)) {
    return recentFramePeriodSeconds_;
  }
  recentFramePeriodSeconds_ +=
      (rawFramePeriod - recentFramePeriodSeconds_) * kPupilLabsFramePeriodSmoothingFactor;
  return recentFramePeriodSeconds_;
}

std::vector<BinocularPupilMatch> RealtimeBinocularMatcher::push(
    const BinocularEyeObservation &observation) {
  std::vector<BinocularPupilMatch> matches;
  if (!validMatcherDatum(observation)) {
    return matches;
  }

  caches_[static_cast<std::size_t>(observation.eyeId)].push_back(observation);
  const double temporalCutoff = 2.0 * estimateFramePeriod();

  if (!caches_[0].empty() &&
      caches_[0].front().confidence < kPupilLabsMinimumPupilConfidence) {
    matches.push_back(makeMatch({caches_[0].front()}));
    caches_[0].pop_front();
  } else if (!caches_[1].empty() &&
             caches_[1].front().confidence < kPupilLabsMinimumPupilConfidence) {
    matches.push_back(makeMatch({caches_[1].front()}));
    caches_[1].pop_front();
  } else if (!caches_[0].empty() && !caches_[1].empty()) {
    BinocularEyeObservation eye0;
    BinocularEyeObservation eye1;
    BinocularEyeObservation older;
    if (caches_[0].front().timestampSeconds < caches_[1].front().timestampSeconds) {
      eye0 = caches_[0].front();
      caches_[0].pop_front();
      eye1 = caches_[1].front();
      older = eye0;
    } else {
      eye0 = caches_[0].front();
      eye1 = caches_[1].front();
      caches_[1].pop_front();
      older = eye1;
    }
    if (std::abs(eye0.timestampSeconds - eye1.timestampSeconds) < temporalCutoff) {
      matches.push_back(makeMatch({eye0, eye1}));
    } else {
      matches.push_back(makeMatch({older}));
    }
  } else if (caches_[0].size() > kPupilLabsSampleCutoff) {
    matches.push_back(makeMatch({caches_[0].front()}));
    caches_[0].pop_front();
  } else if (caches_[1].size() > kPupilLabsSampleCutoff) {
    matches.push_back(makeMatch({caches_[1].front()}));
    caches_[1].pop_front();
  }
  return matches;
}

void RealtimeBinocularMatcher::reset() {
  caches_[0].clear();
  caches_[1].clear();
  recentFramePeriodSeconds_ = kPupilLabsInitialFramePeriodSeconds;
}

bool fitPupilLabsBinocularModel(const std::vector<BinocularCalibrationSample> &samples,
                               const BinocularRigExtrinsics &rig,
                               BinocularGazeModel *model, std::string *error) {
  if (model == nullptr) {
    if (error != nullptr) {
      *error = "binocular model output is null";
    }
    return false;
  }
  *model = BinocularGazeModel{};
  model->sampleCount = static_cast<int>(samples.size());
  if (!validRig(rig)) {
    model->status = "invalid_rig_extrinsics";
    setError(error, "Lite binocular calibration requires valid measured rig extrinsics");
    return false;
  }
  model->rigSourcePath = rig.sourcePath;
  model->eyeCameraToScene0 = rig.eyeCameraToScene[0];
  model->eyeCameraToScene1 = rig.eyeCameraToScene[1];
  if (samples.size() < 6) {
    model->status = "not_enough_samples";
    if (error != nullptr) {
      *error = "binocular calibration requires at least six paired samples";
    }
    return false;
  }
  if (!std::all_of(samples.begin(), samples.end(), validCalibrationSample)) {
    model->status = "invalid_samples";
    if (error != nullptr) {
      *error = "binocular calibration contains invalid scene rays or eye observations";
    }
    return false;
  }

  cv::Vec3d initialCombinedRotation0;
  cv::Vec3d initialCombinedRotation1;
  if (!initialRotation(samples, 0, &initialCombinedRotation0) ||
      !initialRotation(samples, 1, &initialCombinedRotation1)) {
    model->status = "initial_rotation_failed";
    if (error != nullptr) {
      *error = "could not initialize binocular eye-camera rotations";
    }
    return false;
  }

  cv::Vec3d initialCorrection0;
  cv::Vec3d initialCorrection1;
  const cv::Matx33d combinedRotation0 = rotationMatrix(initialCombinedRotation0);
  const cv::Matx33d combinedRotation1 = rotationMatrix(initialCombinedRotation1);
  if (!rotationVector(combinedRotation0 * poseRotation(rig.eyeCameraToScene[0]).t(),
                      &initialCorrection0) ||
      !rotationVector(combinedRotation1 * poseRotation(rig.eyeCameraToScene[1]).t(),
                      &initialCorrection1)) {
    model->status = "initial_correction_failed";
    setError(error, "could not initialize per-eye visual-axis corrections");
    return false;
  }

  cv::Mat parameters(6 + static_cast<int>(samples.size()) * 3, 1, CV_64F);
  for (int component = 0; component < 3; ++component) {
    parameters.at<double>(component) = initialCorrection0[component];
    parameters.at<double>(3 + component) = initialCorrection1[component];
  }
  for (int index = 0; index < static_cast<int>(samples.size()); ++index) {
    cv::Vec3d sceneRay;
    normalizedVector(samples[static_cast<std::size_t>(index)].sceneRay, &sceneRay);
    const cv::Vec3d target = sceneRay * kPupilLabsInitialGazeDepthMm;
    for (int component = 0; component < 3; ++component) {
      parameters.at<double>(6 + index * 3 + component) = target[component];
    }
  }

  double finalCost = std::numeric_limits<double>::infinity();
  if (!runBundleAdjustment(samples, rig, &parameters, &finalCost)) {
    model->status = "optimization_failed";
    if (error != nullptr) {
      *error = "Pupil Labs binocular bundle adjustment did not converge";
    }
    return false;
  }

  if (!std::isfinite(finalCost) ||
      finalCost >= kPupilLabsCalibrationResidualThreshold) {
    model->status = "residual_too_large";
    model->residualCost = finalCost;
    if (error != nullptr) {
      *error = "Pupil Labs binocular calibration residual exceeds 1000";
    }
    return false;
  }

  const cv::Vec3d rotationVector0(parameters.at<double>(0), parameters.at<double>(1),
                                  parameters.at<double>(2));
  const cv::Vec3d rotationVector1(parameters.at<double>(3), parameters.at<double>(4),
                                  parameters.at<double>(5));
  const cv::Matx33d correction0 = rotationMatrix(rotationVector0);
  const cv::Matx33d correction1 = rotationMatrix(rotationVector1);
  const cv::Matx33d eyeCameraRotation0 = poseRotation(rig.eyeCameraToScene[0]);
  const cv::Matx33d eyeCameraRotation1 = poseRotation(rig.eyeCameraToScene[1]);
  double totalAngularError = 0.0;
  int angularErrorCount = 0;
  for (int index = 0; index < static_cast<int>(samples.size()); ++index) {
    const BinocularCalibrationSample &sample = samples[static_cast<std::size_t>(index)];
    const cv::Vec3d target(parameters.at<double>(6 + index * 3),
                           parameters.at<double>(7 + index * 3),
                           parameters.at<double>(8 + index * 3));
    const cv::Vec3d eye0Center =
        transformPoint(rig.eyeCameraToScene[0], sample.eye0.sphereCenter);
    const cv::Vec3d eye1Center =
        transformPoint(rig.eyeCameraToScene[1], sample.eye1.sphereCenter);
    const cv::Vec3d correctedNormal0 =
        correction0 * eyeCameraRotation0 * sample.eye0.circleNormal;
    const cv::Vec3d correctedNormal1 =
        correction1 * eyeCameraRotation1 * sample.eye1.circleNormal;
    const std::array<double, 3> errors = {
        angleDegrees(sample.sceneRay, target),
        angleDegrees(correctedNormal0, target - eye0Center),
        angleDegrees(correctedNormal1, target - eye1Center)};
    for (int errorIndex = 0; errorIndex < static_cast<int>(errors.size()); ++errorIndex) {
      const double angularError = errors[static_cast<std::size_t>(errorIndex)];
      if (!std::isfinite(angularError)) {
        model->status = "invalid_optimized_geometry";
        if (error != nullptr) {
          *error = "optimized binocular calibration contains invalid geometry at sample " +
                   std::to_string(index) + ", ray " + std::to_string(errorIndex) +
                   ", target=(" + std::to_string(target[0]) + "," +
                   std::to_string(target[1]) + "," + std::to_string(target[2]) +
                   "), corrected0=(" + std::to_string(correctedNormal0[0]) + "," +
                   std::to_string(correctedNormal0[1]) + "," +
                   std::to_string(correctedNormal0[2]) + ")";
        }
        return false;
      }
      totalAngularError += angularError;
      ++angularErrorCount;
    }
  }
  const double meanAngularError = totalAngularError / static_cast<double>(angularErrorCount);

  model->gazeCorrectionScene0 = correction0;
  model->gazeCorrectionScene1 = correction1;
  model->residualCost = finalCost;
  model->meanAngularErrorDeg = meanAngularError;
  model->valid = finiteMatrix(model->eyeCameraToScene0) &&
                 finiteMatrix(model->eyeCameraToScene1) &&
                 finiteMatrix(model->gazeCorrectionScene0) &&
                 finiteMatrix(model->gazeCorrectionScene1);
  model->status = model->valid ? "ok" : "invalid_pose";
  if (!model->valid) {
    if (error != nullptr) {
      *error = "measured binocular rig or calibrated visual-axis correction is invalid";
    }
    return false;
  }
  if (error != nullptr) {
    error->clear();
  }
  return true;
}

BinocularGazeResult mapPupilLabsBinocularGaze(const BinocularGazeModel &model,
                                              const BinocularEyeObservation &eye0,
                                              const BinocularEyeObservation &eye1) {
  BinocularGazeResult result;
  result.timestampSeconds = (eye0.timestampSeconds + eye1.timestampSeconds) * 0.5;
  result.confidence = (eye0.confidence + eye1.confidence) * 0.5;
  if (!model.valid || !finiteMatrix(model.eyeCameraToScene0) ||
      !finiteMatrix(model.eyeCameraToScene1) ||
      !finiteMatrix(model.gazeCorrectionScene0) ||
      !finiteMatrix(model.gazeCorrectionScene1)) {
    result.status = "model_not_fitted";
    return result;
  }
  if (!validGazeGeometry(eye0) || !validGazeGeometry(eye1) || eye0.eyeId != 0 ||
      eye1.eyeId != 1) {
    result.status = "invalid_input";
    return result;
  }

  result.eyeCentersScene[0] = transformPoint(model.eyeCameraToScene0, eye0.sphereCenter);
  result.eyeCentersScene[1] = transformPoint(model.eyeCameraToScene1, eye1.sphereCenter);
  if (!normalizedVector(model.gazeCorrectionScene0 *
                            poseRotation(model.eyeCameraToScene0) * eye0.circleNormal,
                        &result.gazeNormalsScene[0]) ||
      !normalizedVector(model.gazeCorrectionScene1 *
                            poseRotation(model.eyeCameraToScene1) * eye1.circleNormal,
                        &result.gazeNormalsScene[1])) {
    result.status = "invalid_transformed_rays";
    return result;
  }

  const cv::Vec3d cyclopNormal =
      (result.gazeNormalsScene[0] + result.gazeNormalsScene[1]) * 0.5;
  const cv::Vec3d baseline = result.eyeCentersScene[1] - result.eyeCentersScene[0];
  cv::Vec3d gazePlane;
  if (!normalizedVector(cyclopNormal.cross(baseline), &gazePlane)) {
    result.status = "degenerate_gaze_plane";
    return result;
  }
  cv::Vec3d projectedNormal0;
  cv::Vec3d projectedNormal1;
  if (!normalizedVector(result.gazeNormalsScene[0] -
                            gazePlane.dot(result.gazeNormalsScene[0]) * gazePlane,
                        &projectedNormal0) ||
      !normalizedVector(result.gazeNormalsScene[1] -
                            gazePlane.dot(result.gazeNormalsScene[1]) * gazePlane,
                        &projectedNormal1)) {
    result.status = "degenerate_projected_rays";
    return result;
  }
  if (!nearestLineMidpoint(result.eyeCentersScene[0], projectedNormal0,
                           result.eyeCentersScene[1], projectedNormal1,
                           &result.gazePointScene, &result.raySeparationMm)) {
    result.status = "parallel_gaze_rays";
    return result;
  }
  if (result.gazePointScene[2] < 0.0) {
    result.gazePointScene *= -1.0;
  }
  result.valid = finiteVector(result.gazePointScene) && std::isfinite(result.timestampSeconds) &&
                 std::isfinite(result.confidence) && std::isfinite(result.raySeparationMm);
  result.status = result.valid ? "ok" : "invalid_result";
  return result;
}

bool projectBinocularGazeToScene(const BinocularGazeResult &gaze,
                                 const cv::Mat &cameraMatrix, const cv::Mat &distortion,
                                 cv::Point2d *pixel) {
  if (pixel == nullptr || !gaze.valid || !finiteVector(gaze.gazePointScene) ||
      std::abs(gaze.gazePointScene[2]) <= 1e-12 || cameraMatrix.rows != 3 ||
      cameraMatrix.cols != 3 || !cv::checkRange(cameraMatrix) ||
      (!distortion.empty() && !cv::checkRange(distortion))) {
    return false;
  }
  try {
    std::vector<cv::Point2d> projected;
    cv::projectPoints(std::vector<cv::Point3d>{cv::Point3d(gaze.gazePointScene)},
                      cv::Vec3d(0.0, 0.0, 0.0), cv::Vec3d(0.0, 0.0, 0.0),
                      cameraMatrix, distortion, projected);
    if (projected.size() != 1 || !std::isfinite(projected[0].x) ||
        !std::isfinite(projected[0].y)) {
      return false;
    }
    *pixel = projected[0];
    return true;
  } catch (const cv::Exception &) {
    return false;
  }
}

} // namespace etcap
