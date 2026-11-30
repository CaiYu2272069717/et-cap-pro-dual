#pragma once

#include "binocular_gaze.h"

#include <vector>

namespace etcap {

enum class PupilLabsGazeUpdateKind {
  Binocular,
  MonocularFallback,
  Rejected,
};

struct PupilLabsGazeUpdate {
  PupilLabsGazeUpdateKind kind = PupilLabsGazeUpdateKind::Rejected;
  BinocularPupilMatch match;
  BinocularGazeResult gaze;
};

class PupilLabsBinocularPipeline final {
public:
  void setModel(const BinocularGazeModel &model);
  [[nodiscard]] std::vector<PupilLabsGazeUpdate> push(
      const BinocularEyeObservation &observation);
  [[nodiscard]] const BinocularGazeResult &latestBinocularGaze() const noexcept;
  void reset();

private:
  RealtimeBinocularMatcher matcher_;
  BinocularGazeModel model_;
  BinocularGazeResult latestBinocularGaze_;
};

} // namespace etcap
