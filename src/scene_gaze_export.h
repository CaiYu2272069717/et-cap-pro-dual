#pragma once

#include <cstdint>
#include <filesystem>

#include <QtCore/QString>

namespace etcap {

struct SceneGazeExportResult {
  bool ok = false;
  std::filesystem::path dataCsvPath;
  std::uint64_t sceneFrameCount = 0;
  std::uint64_t validGazeCount = 0;
  QString error;
};

[[nodiscard]] SceneGazeExportResult writeSceneGazeCsv(
    const std::filesystem::path &sessionDirectory);

} // namespace etcap
