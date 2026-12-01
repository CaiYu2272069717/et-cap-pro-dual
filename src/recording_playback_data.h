#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>

#include <QtCore/QPointF>
#include <QtCore/QRect>
#include <QtCore/QString>
#include <QtGui/QImage>

#include "pye3d_core.h"

namespace etcap {

struct PlaybackVideoFrame {
  std::uint32_t sequence = 0;
  int sourceWidth = 0;
  int sourceHeight = 0;
  QImage image;
  bool valid = false;
};

struct PlaybackEllipse {
  bool valid = false;
  double cxPx = 0.0;
  double cyPx = 0.0;
  double majorRadiusPx = 0.0;
  double minorRadiusPx = 0.0;
  double thetaRadians = 0.0;
};

struct PlaybackTrackingSample {
  bool valid = false;
  std::uint32_t eyeSequence = 0;
  double eyeSteadySeconds = 0.0;
  int nearEyeInputRotationDegrees = 0;
  bool rawEyePersisted = false;
  bool pupilDetected = false;
  bool pupilValid = false;
  QRect pupilRoi;
  PlaybackEllipse pupilEllipse;
  PlaybackEllipse projectedSphere;
  PlaybackEllipse projectedEllipse;
  bool eyeModelValid = false;
  pye3d::Pye3dResult eyeModel;
  bool mappedGazeValid = false;
  QPointF mappedGazePoint;
  QString mappingModel;
};

struct PlaybackFrame {
  PlaybackVideoFrame scene;
  PlaybackVideoFrame eye;
  PlaybackVideoFrame rightEye;
  PlaybackTrackingSample tracking;
  PlaybackTrackingSample rightTracking;
};

class RecordingPlaybackData final {
public:
  RecordingPlaybackData();
  ~RecordingPlaybackData();

  RecordingPlaybackData(const RecordingPlaybackData &) = delete;
  RecordingPlaybackData &operator=(const RecordingPlaybackData &) = delete;
  RecordingPlaybackData(RecordingPlaybackData &&) noexcept;
  RecordingPlaybackData &operator=(RecordingPlaybackData &&) noexcept;

  [[nodiscard]] bool open(const std::filesystem::path &path, QString *error = nullptr);
  void close();
  [[nodiscard]] bool isOpen() const noexcept;
  [[nodiscard]] QString sessionName() const;
  [[nodiscard]] double durationSeconds() const noexcept;
  [[nodiscard]] PlaybackFrame frameAt(double seconds, QString *error = nullptr);
  [[nodiscard]] PlaybackFrame representativeFrame(
      bool requireRightEye, QString *error = nullptr);

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace etcap
