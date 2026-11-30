#pragma once

#include <filesystem>
#include <fstream>

#include <QtCore/QPointF>
#include <QtCore/QString>

#include "calibration_models.h"
#include "binocular_gaze.h"
#include "near_eye_preview_processor.h"

namespace etcap {

struct MappedGazeSample {
  bool active = false;
  CalibrationModel model = CalibrationModel::None;
  bool valid = false;
  QPointF point;
  QString source = QStringLiteral("none");
  bool rightEyeValid = false;
  BinocularEyeObservation rightEye;
  bool binocularValid = false;
  BinocularGazeResult binocular;
};

enum class RecordedEyeRole {
  Left,
  Right,
};

enum class RawEyeFrameStatus {
  Persisted,
  DroppedByWriterQueue,
  WriteFailed,
  Unavailable,
};

using RawLeftEyeFrameStatus = RawEyeFrameStatus;

class RecordingAnalysisWriter final {
public:
  RecordingAnalysisWriter() = default;
  ~RecordingAnalysisWriter();

  RecordingAnalysisWriter(const RecordingAnalysisWriter &) = delete;
  RecordingAnalysisWriter &operator=(const RecordingAnalysisWriter &) = delete;

  [[nodiscard]] bool start(const std::filesystem::path &csvPath, int nearEyeInputRotationDegrees,
                           QString *error = nullptr);
  [[nodiscard]] bool start(const std::filesystem::path &csvPath, int nearEyeInputRotationDegrees,
                           RecordedEyeRole eyeRole, QString *error = nullptr);
  [[nodiscard]] bool append(const NearEyePreviewResult &result, const MappedGazeSample &gaze,
                             RawEyeFrameStatus rawFrameStatus,
                             QString *error = nullptr);
  [[nodiscard]] bool stop(QString *error = nullptr);
  [[nodiscard]] bool isOpen() const noexcept;

private:
  std::ofstream csv_;
  int nearEyeInputRotationDegrees_ = 0;
  RecordedEyeRole eyeRole_ = RecordedEyeRole::Left;
};

} // namespace etcap
