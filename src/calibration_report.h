#pragma once

#include <filesystem>
#include <vector>

#include <QtCore/QString>

#include "binocular_gaze.h"
#include "calibration_models.h"

namespace etcap {

struct CalibrationMappingReportContext {
  const std::vector<BinocularCalibrationSample> *binocularSamples = nullptr;
  const BinocularGazeModel *binocularModel = nullptr;
  const CyclopeanQuadraticModel *cyclopeanModel = nullptr;
  const BinocularCxCy2UvModel *cxCy2UvModel = nullptr;
  bool cxCy2UvBinocular = false;
  const SceneCameraIntrinsics *sceneIntrinsics = nullptr;
};

[[nodiscard]] bool writeCalibrationMappingReport(
    const std::filesystem::path &directory, CalibrationModel activeModel,
    const std::vector<NinePointSample> &samples, const ModelComparison &comparison,
    const CalibrationMappingReportContext &context = {}, QString *error = nullptr);

} // namespace etcap
