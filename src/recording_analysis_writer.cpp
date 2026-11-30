#include "recording_analysis_writer.h"

#include <cmath>
#include <cstdint>
#include <iomanip>
#include <system_error>

#include <QtCore/QByteArray>

namespace etcap {
namespace {

constexpr const char kHeader[] =
    "eye_sequence,eye_steady_seconds,eye_capture_time_seconds,eye_width_px,eye_height_px,near_eye_input_rotation_degrees,"
    "raw_left_eye_persisted,raw_left_eye_recording_status,pupil_detected,pupil_valid,"
    "pupil_roi_x_px,pupil_roi_y_px,pupil_roi_width_px,pupil_roi_height_px,pupil_cx_px,"
    "pupil_cy_px,pupil_major_radius_px,pupil_minor_radius_px,pupil_theta_radians,near_eye_stable,"
    "near_eye_stable_seconds,near_eye_diff_mean_norm,near_eye_diff_max_norm,eye_model_computed,"
    "eye_model_valid,eye_model_status,eye_model_sequence,eye_model_timestamp_seconds,eye_confidence,"
    "eye_model_confidence,projected_sphere_valid,projected_sphere_cx_px,projected_sphere_cy_px,"
    "projected_sphere_major_radius_px,projected_sphere_minor_radius_px,projected_sphere_theta_radians,"
    "projected_ellipse_valid,projected_ellipse_cx_px,projected_ellipse_cy_px,"
    "projected_ellipse_major_radius_px,projected_ellipse_minor_radius_px,projected_ellipse_theta_radians,"
    "sphere_center_x_mm,sphere_center_y_mm,sphere_center_z_mm,sphere_radius_mm,"
    "circle_center_x_mm,circle_center_y_mm,circle_center_z_mm,circle_normal_x,circle_normal_y,"
    "circle_normal_z,circle_radius_mm,pupil_diameter_3d_mm,gaze_phi_radians,gaze_theta_radians,"
    "mapping_active,mapping_model,mapped_gaze_valid,mapped_gaze_u_px,mapped_gaze_v_px,error,"
    "mapping_source,right_eye_valid,right_eye_sequence,right_eye_timestamp_seconds,"
    "right_eye_confidence,right_sphere_center_x_mm,right_sphere_center_y_mm,"
    "right_sphere_center_z_mm,right_circle_normal_x,right_circle_normal_y,right_circle_normal_z,"
    "binocular_valid,binocular_timestamp_seconds,binocular_confidence,"
    "binocular_eye0_center_x_mm,binocular_eye0_center_y_mm,binocular_eye0_center_z_mm,"
    "binocular_eye1_center_x_mm,binocular_eye1_center_y_mm,binocular_eye1_center_z_mm,"
    "binocular_eye0_normal_x,binocular_eye0_normal_y,binocular_eye0_normal_z,"
    "binocular_eye1_normal_x,binocular_eye1_normal_y,binocular_eye1_normal_z,"
    "binocular_gaze_x_mm,binocular_gaze_y_mm,binocular_gaze_z_mm,"
    "binocular_ray_separation_mm,binocular_status,binocular_eye_timestamp_delta_ms";

void setError(QString *error, const QString &message) {
  if (error != nullptr) {
    *error = message;
  }
}

QString rawEyeFrameStatusName(RawEyeFrameStatus status) {
  switch (status) {
  case RawEyeFrameStatus::Persisted:
    return QStringLiteral("persisted");
  case RawEyeFrameStatus::DroppedByWriterQueue:
    return QStringLiteral("dropped_by_writer_queue");
  case RawEyeFrameStatus::WriteFailed:
    return QStringLiteral("write_failed");
  case RawEyeFrameStatus::Unavailable:
    return QStringLiteral("unavailable");
  }
  return QStringLiteral("unavailable");
}

bool finitePupil(const NearEyePupilEllipse &pupil) {
  return pupil.valid && std::isfinite(pupil.cx) && std::isfinite(pupil.cy) &&
         std::isfinite(pupil.majorRadius) && std::isfinite(pupil.minorRadius) &&
         std::isfinite(pupil.thetaRadians) && pupil.majorRadius > 0.0 && pupil.minorRadius > 0.0;
}

bool finiteEyeModel(const pye3d::Pye3dResult &model) {
  return std::isfinite(model.sphereCenter[0]) && std::isfinite(model.sphereCenter[1]) &&
         std::isfinite(model.sphereCenter[2]) && std::isfinite(model.sphereRadius) &&
         std::isfinite(model.circleCenter[0]) && std::isfinite(model.circleCenter[1]) &&
         std::isfinite(model.circleCenter[2]) && std::isfinite(model.circleNormal[0]) &&
         std::isfinite(model.circleNormal[1]) && std::isfinite(model.circleNormal[2]) &&
         std::isfinite(model.circleRadius) && std::isfinite(model.diameter3d) &&
         std::isfinite(model.phi) && std::isfinite(model.theta);
}

bool finiteVector(const cv::Vec3d &value) {
  return std::isfinite(value[0]) && std::isfinite(value[1]) &&
         std::isfinite(value[2]);
}

bool finiteRightEyeObservation(const BinocularEyeObservation &observation) {
  return observation.valid && observation.eyeId == 0 && observation.sequence >= 0 &&
         std::isfinite(observation.timestampSeconds) &&
         std::isfinite(observation.confidence) && finiteVector(observation.sphereCenter) &&
         finiteVector(observation.circleNormal);
}

bool finiteBinocularResult(const BinocularGazeResult &result) {
  return result.valid && std::isfinite(result.timestampSeconds) &&
         std::isfinite(result.confidence) &&
         finiteVector(result.eyeCentersScene[0]) && finiteVector(result.eyeCentersScene[1]) &&
         finiteVector(result.gazeNormalsScene[0]) && finiteVector(result.gazeNormalsScene[1]) &&
         finiteVector(result.gazePointScene) && std::isfinite(result.raySeparationMm);
}

bool finiteEllipse(const pye3d::Pye3dEllipse &ellipse) {
  return ellipse.valid && std::isfinite(ellipse.cx) && std::isfinite(ellipse.cy) &&
         std::isfinite(ellipse.majorRadius) && std::isfinite(ellipse.minorRadius) &&
         std::isfinite(ellipse.thetaRadians) && ellipse.majorRadius > 0.0 &&
         ellipse.minorRadius > 0.0;
}

class CsvRow final {
public:
  explicit CsvRow(std::ostream &out) : out_(out) {}

  void boolean(bool value) {
    beginField();
    out_ << (value ? '1' : '0');
  }

  void integer(bool available, std::int64_t value) {
    beginField();
    if (available) {
      out_ << value;
    }
  }

  void unsignedInteger(bool available, std::uint32_t value) {
    beginField();
    if (available) {
      out_ << value;
    }
  }

  void number(bool available, double value) {
    beginField();
    if (available && std::isfinite(value)) {
      out_ << std::setprecision(17) << value;
    }
  }

  void text(const QString &value) {
    beginField();
    out_.put('"');
    const QByteArray utf8 = value.toUtf8();
    for (const char character : utf8) {
      if (character == '"') {
        out_ << "\"\"";
      } else {
        out_.put(character);
      }
    }
    out_.put('"');
  }

private:
  void beginField() {
    if (hasField_) {
      out_.put(',');
    }
    hasField_ = true;
  }

  std::ostream &out_;
  bool hasField_ = false;
};

} // namespace

RecordingAnalysisWriter::~RecordingAnalysisWriter() {
  (void)stop();
}

bool RecordingAnalysisWriter::start(const std::filesystem::path &csvPath, int nearEyeInputRotationDegrees,
                                    QString *error) {
  return start(csvPath, nearEyeInputRotationDegrees, RecordedEyeRole::Left, error);
}

bool RecordingAnalysisWriter::start(const std::filesystem::path &csvPath,
                                    int nearEyeInputRotationDegrees,
                                    RecordedEyeRole eyeRole, QString *error) {
  (void)stop();
  if (nearEyeInputRotationDegrees != 0 && nearEyeInputRotationDegrees != 180) {
    setError(error, QStringLiteral("近眼输入旋转角度只能为 0 或 180 度。"));
    return false;
  }
  nearEyeInputRotationDegrees_ = nearEyeInputRotationDegrees;
  eyeRole_ = eyeRole;

  const std::filesystem::path parent = csvPath.parent_path();
  std::error_code filesystemError;
  if (!parent.empty()) {
    std::filesystem::create_directories(parent, filesystemError);
  }
  if (filesystemError) {
    setError(error, QStringLiteral("无法创建眼动分析结果目录：%1")
                        .arg(QString::fromStdWString(parent.wstring())));
    return false;
  }

  csv_.open(csvPath, std::ios::out | std::ios::trunc | std::ios::binary);
  if (!csv_.is_open()) {
    setError(error,
             QStringLiteral("无法打开眼动分析 CSV 文件：%1").arg(QString::fromStdWString(csvPath.wstring())));
    return false;
  }

  QByteArray header(kHeader);
  if (eyeRole_ == RecordedEyeRole::Right) {
    header.replace("raw_left_eye_persisted", "raw_right_eye_persisted");
    header.replace("raw_left_eye_recording_status", "raw_right_eye_recording_status");
  }
  csv_ << header.constData() << '\n';
  csv_.flush();
  if (!csv_) {
    setError(error,
             QStringLiteral("无法写入眼动分析 CSV 文件：%1").arg(QString::fromStdWString(csvPath.wstring())));
    (void)stop();
    return false;
  }
  return true;
}

bool RecordingAnalysisWriter::append(const NearEyePreviewResult &result, const MappedGazeSample &gaze,
                                      RawEyeFrameStatus rawFrameStatus, QString *error) {
  if (!isOpen()) {
    setError(error, QStringLiteral("眼动分析 CSV 文件尚未打开。"));
    return false;
  }

  const bool hasFrame = result.frame.hasFrame;
  const bool pupilRoiAvailable = result.pupilDetected && result.pupilRoi.width() > 0 &&
                                  result.pupilRoi.height() > 0;
  const bool pupilValid = finitePupil(result.pupil);
  const bool eyeModelComputed = result.eyeModelValid || result.eyeModel.valid ||
                                 result.eyeModel.status != "not_run";
  const bool eyeModelIdentityMatches =
      hasFrame && result.eyeModel.sequence == static_cast<std::int64_t>(result.frame.sequence) &&
      std::isfinite(result.eyeModel.timestampSeconds) &&
      std::abs(result.eyeModel.timestampSeconds - result.frame.steadySeconds) <= 1e-6;
  const bool eyeModelValid = result.eyeModelValid && result.eyeModel.valid && eyeModelIdentityMatches &&
                             finiteEyeModel(result.eyeModel);
  const bool projectedSphereValid = eyeModelValid && finiteEllipse(result.eyeModel.projectedSphere);
  const bool projectedEllipseValid = eyeModelValid && finiteEllipse(result.eyeModel.projectedEllipse);
  const bool mappedGazeValid = gaze.valid && std::isfinite(gaze.point.x()) && std::isfinite(gaze.point.y());
  const bool rightEyeValid = gaze.rightEyeValid && finiteRightEyeObservation(gaze.rightEye);
  const bool binocularValid = gaze.binocularValid && finiteBinocularResult(gaze.binocular);
  const bool binocularTimingAvailable =
      binocularValid && gaze.rightEyeValid && gaze.rightEye.valid && hasFrame &&
      std::isfinite(gaze.rightEye.timestampSeconds) &&
      std::isfinite(result.frame.steadySeconds);

  CsvRow row(csv_);
  row.unsignedInteger(hasFrame, result.frame.sequence);
  row.number(hasFrame, result.frame.steadySeconds);
  row.number(hasFrame && result.frame.hasCaptureTime, result.frame.captureSeconds);
  row.integer(hasFrame && result.frame.width > 0, result.frame.width);
  row.integer(hasFrame && result.frame.height > 0, result.frame.height);
  row.integer(hasFrame, nearEyeInputRotationDegrees_);
  row.boolean(rawFrameStatus == RawEyeFrameStatus::Persisted);
  row.text(rawEyeFrameStatusName(rawFrameStatus));
  row.boolean(result.pupilDetected);
  row.boolean(pupilValid);
  row.integer(pupilRoiAvailable, result.pupilRoi.x());
  row.integer(pupilRoiAvailable, result.pupilRoi.y());
  row.integer(pupilRoiAvailable, result.pupilRoi.width());
  row.integer(pupilRoiAvailable, result.pupilRoi.height());
  row.number(pupilValid, result.pupil.cx);
  row.number(pupilValid, result.pupil.cy);
  row.number(pupilValid, result.pupil.majorRadius);
  row.number(pupilValid, result.pupil.minorRadius);
  row.number(pupilValid, result.pupil.thetaRadians);
  row.boolean(result.stable);
  row.number(hasFrame, result.stableSeconds);
  row.number(hasFrame, result.diffMeanNorm);
  row.number(hasFrame, result.diffMaxNorm);
  row.boolean(eyeModelComputed);
  row.boolean(eyeModelValid);
  row.text(QString::fromStdString(result.eyeModel.status));
  row.integer(eyeModelComputed, result.eyeModel.sequence);
  row.number(eyeModelComputed, result.eyeModel.timestampSeconds);
  row.number(eyeModelComputed, result.eyeModel.confidence);
  row.number(eyeModelComputed, result.eyeModel.modelConfidence);
  row.boolean(projectedSphereValid);
  row.number(projectedSphereValid, result.eyeModel.projectedSphere.cx);
  row.number(projectedSphereValid, result.eyeModel.projectedSphere.cy);
  row.number(projectedSphereValid, result.eyeModel.projectedSphere.majorRadius);
  row.number(projectedSphereValid, result.eyeModel.projectedSphere.minorRadius);
  row.number(projectedSphereValid, result.eyeModel.projectedSphere.thetaRadians);
  row.boolean(projectedEllipseValid);
  row.number(projectedEllipseValid, result.eyeModel.projectedEllipse.cx);
  row.number(projectedEllipseValid, result.eyeModel.projectedEllipse.cy);
  row.number(projectedEllipseValid, result.eyeModel.projectedEllipse.majorRadius);
  row.number(projectedEllipseValid, result.eyeModel.projectedEllipse.minorRadius);
  row.number(projectedEllipseValid, result.eyeModel.projectedEllipse.thetaRadians);
  row.number(eyeModelValid, result.eyeModel.sphereCenter[0]);
  row.number(eyeModelValid, result.eyeModel.sphereCenter[1]);
  row.number(eyeModelValid, result.eyeModel.sphereCenter[2]);
  row.number(eyeModelValid, result.eyeModel.sphereRadius);
  row.number(eyeModelValid, result.eyeModel.circleCenter[0]);
  row.number(eyeModelValid, result.eyeModel.circleCenter[1]);
  row.number(eyeModelValid, result.eyeModel.circleCenter[2]);
  row.number(eyeModelValid, result.eyeModel.circleNormal[0]);
  row.number(eyeModelValid, result.eyeModel.circleNormal[1]);
  row.number(eyeModelValid, result.eyeModel.circleNormal[2]);
  row.number(eyeModelValid, result.eyeModel.circleRadius);
  row.number(eyeModelValid, result.eyeModel.diameter3d);
  row.number(eyeModelValid, result.eyeModel.phi);
  row.number(eyeModelValid, result.eyeModel.theta);
  row.boolean(gaze.active);
  row.text(gaze.active ? calibrationModelName(gaze.model) : calibrationModelName(CalibrationModel::None));
  row.boolean(mappedGazeValid);
  row.number(mappedGazeValid, gaze.point.x());
  row.number(mappedGazeValid, gaze.point.y());
  row.text(result.error);
  row.text(gaze.source);
  row.boolean(rightEyeValid);
  row.integer(rightEyeValid, gaze.rightEye.sequence);
  row.number(rightEyeValid, gaze.rightEye.timestampSeconds);
  row.number(rightEyeValid, gaze.rightEye.confidence);
  row.number(rightEyeValid, gaze.rightEye.sphereCenter[0]);
  row.number(rightEyeValid, gaze.rightEye.sphereCenter[1]);
  row.number(rightEyeValid, gaze.rightEye.sphereCenter[2]);
  row.number(rightEyeValid, gaze.rightEye.circleNormal[0]);
  row.number(rightEyeValid, gaze.rightEye.circleNormal[1]);
  row.number(rightEyeValid, gaze.rightEye.circleNormal[2]);
  row.boolean(binocularValid);
  row.number(binocularValid, gaze.binocular.timestampSeconds);
  row.number(binocularValid, gaze.binocular.confidence);
  for (const cv::Vec3d &center : gaze.binocular.eyeCentersScene) {
    row.number(binocularValid, center[0]);
    row.number(binocularValid, center[1]);
    row.number(binocularValid, center[2]);
  }
  for (const cv::Vec3d &normal : gaze.binocular.gazeNormalsScene) {
    row.number(binocularValid, normal[0]);
    row.number(binocularValid, normal[1]);
    row.number(binocularValid, normal[2]);
  }
  row.number(binocularValid, gaze.binocular.gazePointScene[0]);
  row.number(binocularValid, gaze.binocular.gazePointScene[1]);
  row.number(binocularValid, gaze.binocular.gazePointScene[2]);
  row.number(binocularValid, gaze.binocular.raySeparationMm);
  row.text(binocularValid ? QString::fromStdString(gaze.binocular.status) : QString());
  row.number(binocularTimingAvailable,
             std::abs(gaze.rightEye.timestampSeconds - result.frame.steadySeconds) * 1000.0);
  csv_.put('\n');
  csv_.flush();
  if (!csv_) {
    setError(error, QStringLiteral("无法写入或刷新眼动分析 CSV 文件。"));
    return false;
  }
  return true;
}

bool RecordingAnalysisWriter::stop(QString *error) {
  bool success = true;
  if (csv_.is_open()) {
    csv_.flush();
    success = static_cast<bool>(csv_);
    csv_.close();
    success = success && static_cast<bool>(csv_);
  }
  if (!success) {
    setError(error, QStringLiteral("眼动分析 CSV 关闭或刷新失败；本次会话不完整。"));
  }
  csv_.clear();
  return success;
}

bool RecordingAnalysisWriter::isOpen() const noexcept {
  return csv_.is_open();
}

} // namespace etcap
