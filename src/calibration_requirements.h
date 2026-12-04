#pragma once

namespace etcap {

inline constexpr int kCalibrationPointCount = 16;
inline constexpr int kCalibrationSamplesRequiredPerPoint = 5;
inline constexpr int kCalibrationRequiredSampleCount =
    kCalibrationPointCount * kCalibrationSamplesRequiredPerPoint;

} // namespace etcap
