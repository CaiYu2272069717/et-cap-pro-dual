#include "pupil_labs_binocular_pipeline.h"

#include <utility>

namespace etcap {

void PupilLabsBinocularPipeline::setModel(const BinocularGazeModel &model) {
  matcher_.reset();
  // Copy the fixed Lite rig poses and calibrated per-eye direction corrections
  // as one model epoch so no observation can be paired across calibrations.
  model_ = model;
  latestBinocularGaze_ = BinocularGazeResult{};
}

std::vector<PupilLabsGazeUpdate> PupilLabsBinocularPipeline::push(
    const BinocularEyeObservation &observation) {
  std::vector<PupilLabsGazeUpdate> updates;
  const std::vector<BinocularPupilMatch> matches = matcher_.push(observation);
  updates.reserve(matches.size());

  for (const BinocularPupilMatch &match : matches) {
    PupilLabsGazeUpdate update;
    update.match = match;
    if (match.observations.size() == 2) {
      update.gaze = mapPupilLabsBinocularGaze(model_, match.observations[0],
                                              match.observations[1]);
      if (update.gaze.valid) {
        update.kind = PupilLabsGazeUpdateKind::Binocular;
        latestBinocularGaze_ = update.gaze;
      } else {
        update.kind = PupilLabsGazeUpdateKind::Rejected;
      }
    } else if (match.observations.size() == 1) {
      update.kind = PupilLabsGazeUpdateKind::MonocularFallback;
    } else {
      update.kind = PupilLabsGazeUpdateKind::Rejected;
    }
    updates.push_back(std::move(update));
  }
  return updates;
}

const BinocularGazeResult &PupilLabsBinocularPipeline::latestBinocularGaze() const noexcept {
  return latestBinocularGaze_;
}

void PupilLabsBinocularPipeline::reset() {
  matcher_.reset();
  latestBinocularGaze_ = BinocularGazeResult{};
}

} // namespace etcap
