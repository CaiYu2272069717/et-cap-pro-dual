#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <QtGui/QImage>

namespace etcap {

inline constexpr char kLiteEyeChannelClassifierModelFileName[] =
    "lite_eye_channel_svm.bin";
inline constexpr char kLiteEyeChannelClassifierReportFileName[] =
    "lite_eye_channel_svm.report.json";
inline constexpr double kEyeChannelPupilQualitySecondsRequired = 0.50;
inline constexpr double kEyeChannelPupilQualityMaximumSampleGapSeconds = 0.25;
inline constexpr int kEyeChannelPupilQualitySamplesRequired = 3;

enum class EyeChannelSide {
  Unknown,
  Left,
  Right,
};

struct EyeChannelPrediction {
  EyeChannelSide side = EyeChannelSide::Unknown;
  float leftScore = 0.0F;
  bool valid = false;
  bool pupilQualityAccepted = false;
};

class LiteEyeChannelClassifier final {
public:
  LiteEyeChannelClassifier();
  ~LiteEyeChannelClassifier();

  LiteEyeChannelClassifier(const LiteEyeChannelClassifier &) = delete;
  LiteEyeChannelClassifier &operator=(const LiteEyeChannelClassifier &) = delete;
  LiteEyeChannelClassifier(LiteEyeChannelClassifier &&) noexcept;
  LiteEyeChannelClassifier &operator=(LiteEyeChannelClassifier &&) noexcept;

  bool load(const std::filesystem::path &path, std::string *error = nullptr);
  void reset();
  [[nodiscard]] bool loaded() const noexcept;
  [[nodiscard]] std::size_t descriptorCount() const noexcept;
  [[nodiscard]] EyeChannelPrediction classify(const QImage &rawFrame,
                                               std::string *error = nullptr) const;

private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

enum class EyeChannelStream {
  CurrentLeft,
  CurrentRight,
};

struct EyeChannelClassifiedFrame {
  EyeChannelStream stream = EyeChannelStream::CurrentLeft;
  std::uint32_t sequence = 0;
  double steadySeconds = 0.0;
  EyeChannelPrediction prediction;
};

class EyeChannelClassifierWorker final {
public:
  EyeChannelClassifierWorker();
  ~EyeChannelClassifierWorker();

  EyeChannelClassifierWorker(const EyeChannelClassifierWorker &) = delete;
  EyeChannelClassifierWorker &operator=(const EyeChannelClassifierWorker &) = delete;
  EyeChannelClassifierWorker(EyeChannelClassifierWorker &&) = delete;
  EyeChannelClassifierWorker &operator=(EyeChannelClassifierWorker &&) = delete;

  bool start(const std::filesystem::path &modelPath, std::string *error = nullptr);
  void stop();
  void beginQualityProbe();
  void beginRound();
  void cancelRound();
  void submit(EyeChannelStream stream, std::uint32_t sequence, const QImage &rawFrame);
  [[nodiscard]] std::vector<EyeChannelClassifiedFrame> takeResults();
  [[nodiscard]] bool running() const;
  [[nodiscard]] bool enabled() const;

private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

enum class EyeChannelAssignmentDecision {
  Collecting,
  Keep,
  Swap,
  Inconclusive,
};

struct EyeChannelAssignmentConfig {
  int minimumValidSamplesPerStream = 12;
  int maximumAttemptsPerStream = 45;
  double requiredAgreement = 0.85;
};

class EyeChannelAssignmentDecider final {
public:
  explicit EyeChannelAssignmentDecider(EyeChannelAssignmentConfig config = {});

  void reset();
  void observe(EyeChannelStream stream, const EyeChannelPrediction &prediction);
  [[nodiscard]] EyeChannelAssignmentDecision decision() const noexcept;
  [[nodiscard]] int validSamples(EyeChannelStream stream) const noexcept;
  [[nodiscard]] int attempts(EyeChannelStream stream) const noexcept;

private:
  struct Votes {
    int attempts = 0;
    int left = 0;
    int right = 0;
  };

  [[nodiscard]] const Votes &votes(EyeChannelStream stream) const noexcept;
  [[nodiscard]] Votes &votes(EyeChannelStream stream) noexcept;
  void updateDecision();

  EyeChannelAssignmentConfig config_;
  Votes currentLeft_;
  Votes currentRight_;
  EyeChannelAssignmentDecision decision_ = EyeChannelAssignmentDecision::Collecting;
};

// Tracks a continuous run of accepted pupil detections.  Position, ellipse
// radii and angle are deliberately not inputs: ordinary eye motion must not
// reset the auto-assignment gate.  Repeated UI reads of the same processed
// frame also cannot advance it.
class EyeChannelPupilQualityGate final {
public:
  void reset() noexcept;
  [[nodiscard]] bool observe(std::uint32_t sequence, double steadySeconds,
                             bool qualityAccepted) noexcept;
  [[nodiscard]] bool stable() const noexcept;
  [[nodiscard]] double stableSeconds() const noexcept;
  [[nodiscard]] int acceptedSamples() const noexcept;

private:
  void beginAcceptedRun(double steadySeconds) noexcept;
  void clearAcceptedRun() noexcept;

  bool hasObservedSequence_ = false;
  std::uint32_t lastObservedSequence_ = 0;
  double firstAcceptedSeconds_ = 0.0;
  double lastAcceptedSeconds_ = 0.0;
  double stableSeconds_ = 0.0;
  int acceptedSamples_ = 0;
  bool stable_ = false;
};

enum class EyeChannelAutoAssignmentPhase {
  Disabled,
  WaitingForHardware,
  WaitingForStablePupils,
  Collecting,
  WaitingForNewStableEpisode,
  Completed,
};

enum class EyeChannelAutoAssignmentSessionAction {
  None,
  StartRound,
  CancelRound,
};

// Owns the once-per-hardware-connection lifecycle.  It intentionally contains
// no camera code: the UI supplies the output of the two pupil-quality gates and
// physical connect/disconnect events.  Processor restarts therefore cannot
// masquerade as hardware changes.
class EyeChannelAutoAssignmentSession final {
public:
  void beginApplicationSession(bool modeEnabled);
  [[nodiscard]] EyeChannelAutoAssignmentSessionAction setModeEnabled(bool enabled);
  [[nodiscard]] EyeChannelAutoAssignmentSessionAction setHardwareConnected(
      bool connected, bool newConnection = false);
  [[nodiscard]] EyeChannelAutoAssignmentSessionAction observeStablePupils(
      bool bothStable);
  [[nodiscard]] EyeChannelAutoAssignmentSessionAction cancelForPipelineRestart();
  void markDecision(EyeChannelAssignmentDecision decision);
  void markManualOverride();
  void markUnavailable();

  [[nodiscard]] EyeChannelAutoAssignmentPhase phase() const noexcept;
  [[nodiscard]] bool resolvedForConnection() const noexcept;
  [[nodiscard]] bool finished() const noexcept;

private:
  void selectIdlePhase() noexcept;

  EyeChannelAutoAssignmentPhase phase_ = EyeChannelAutoAssignmentPhase::Disabled;
  bool applicationSessionStarted_ = false;
  bool modeEnabled_ = false;
  bool hardwareConnected_ = false;
  bool resolvedForConnection_ = false;
  bool available_ = true;
};

} // namespace etcap
