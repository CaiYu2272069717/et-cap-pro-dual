#include "eye_channel_auto_assignment.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <exception>
#include <limits>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

#include <QtCore/QDataStream>
#include <QtCore/QFile>

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace etcap {
namespace {

constexpr std::array<char, 4> kModelMagic{'E', 'C', 'P', '1'};
constexpr quint32 kModelVersion = 1;
constexpr int kCentralCropPercent = 18;
constexpr quint32 kMaximumDescriptorCount = 1U << 20U;
constexpr double kQualityProbeMinimumIntervalSeconds = 0.10;

void setError(std::string *error, std::string message) {
  if (error != nullptr) {
    *error = std::move(message);
  }
}

bool finiteFloat(float value) {
  return std::isfinite(static_cast<double>(value));
}

double steadyClockSeconds() noexcept {
  return std::chrono::duration<double>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

} // namespace

class LiteEyeChannelClassifier::Impl final {
public:
  bool load(const std::filesystem::path &path, std::string *error) {
    reset();
    QFile file(QString::fromStdWString(path.wstring()));
    if (!file.open(QIODevice::ReadOnly)) {
      setError(error, "Could not open the Lite eye-channel classifier model.");
      return false;
    }
    QDataStream stream(&file);
    stream.setByteOrder(QDataStream::LittleEndian);
    stream.setFloatingPointPrecision(QDataStream::SinglePrecision);

    std::array<char, 4> magic{};
    if (stream.readRawData(magic.data(), static_cast<int>(magic.size())) !=
        static_cast<int>(magic.size())) {
      setError(error, "The Lite eye-channel classifier header is truncated.");
      return false;
    }
    quint32 version = 0;
    quint32 width = 0;
    quint32 height = 0;
    quint32 descriptorCount = 0;
    float sideRho = 0.0F;
    float leftMultiplier = 0.0F;
    float sideMinimumMargin = 0.0F;
    float leftPresenceRho = 0.0F;
    float leftPresenceMultiplier = 0.0F;
    float leftPresenceMinimumMargin = 0.0F;
    float rightPresenceRho = 0.0F;
    float rightPresenceMultiplier = 0.0F;
    float rightPresenceMinimumMargin = 0.0F;
    stream >> version >> width >> height >> descriptorCount >> sideRho >> leftMultiplier >>
        sideMinimumMargin >> leftPresenceRho >> leftPresenceMultiplier >>
        leftPresenceMinimumMargin >> rightPresenceRho >> rightPresenceMultiplier >>
        rightPresenceMinimumMargin;
    if (stream.status() != QDataStream::Ok || magic != kModelMagic || version != kModelVersion ||
        width == 0 || height == 0 ||
        width > static_cast<quint32>(std::numeric_limits<int>::max()) ||
        height > static_cast<quint32>(std::numeric_limits<int>::max()) ||
        descriptorCount == 0 || descriptorCount > kMaximumDescriptorCount ||
        static_cast<quint64>(width) * static_cast<quint64>(height) != descriptorCount ||
        !finiteFloat(sideRho) ||
        !finiteFloat(leftMultiplier) || std::abs(leftMultiplier) < 0.5F ||
        !finiteFloat(sideMinimumMargin) || sideMinimumMargin <= 0.0F ||
        !finiteFloat(leftPresenceRho) || !finiteFloat(leftPresenceMultiplier) ||
        std::abs(leftPresenceMultiplier) < 0.5F ||
        !finiteFloat(leftPresenceMinimumMargin) || leftPresenceMinimumMargin <= 0.0F ||
        !finiteFloat(rightPresenceRho) || !finiteFloat(rightPresenceMultiplier) ||
        std::abs(rightPresenceMultiplier) < 0.5F ||
        !finiteFloat(rightPresenceMinimumMargin) || rightPresenceMinimumMargin <= 0.0F) {
      setError(error, "The Lite eye-channel classifier header is invalid.");
      return false;
    }

    const qint64 expectedBytes = 56 + static_cast<qint64>(descriptorCount) * 12;
    if (file.size() != expectedBytes) {
      setError(error, "The Lite eye-channel classifier payload size is invalid.");
      return false;
    }

    std::vector<float> nextSideWeights(descriptorCount);
    std::vector<float> nextLeftPresenceWeights(descriptorCount);
    std::vector<float> nextRightPresenceWeights(descriptorCount);
    for (float &weight : nextSideWeights) {
      stream >> weight;
      if (stream.status() != QDataStream::Ok || !finiteFloat(weight)) {
        setError(error, "The Lite eye-channel classifier weights are invalid.");
        return false;
      }
    }
    for (float &weight : nextLeftPresenceWeights) {
      stream >> weight;
      if (stream.status() != QDataStream::Ok || !finiteFloat(weight)) {
        setError(error, "The Lite left-eye-presence classifier weights are invalid.");
        return false;
      }
    }
    for (float &weight : nextRightPresenceWeights) {
      stream >> weight;
      if (stream.status() != QDataStream::Ok || !finiteFloat(weight)) {
        setError(error, "The Lite right-eye-presence classifier weights are invalid.");
        return false;
      }
    }
    sideWeights_ = std::move(nextSideWeights);
    leftPresenceWeights_ = std::move(nextLeftPresenceWeights);
    rightPresenceWeights_ = std::move(nextRightPresenceWeights);
    inputSize_ = cv::Size(static_cast<int>(width), static_cast<int>(height));
    sideRho_ = sideRho;
    leftMultiplier_ = leftMultiplier;
    sideMinimumMargin_ = sideMinimumMargin;
    leftPresenceRho_ = leftPresenceRho;
    leftPresenceMultiplier_ = leftPresenceMultiplier;
    leftPresenceMinimumMargin_ = leftPresenceMinimumMargin;
    rightPresenceRho_ = rightPresenceRho;
    rightPresenceMultiplier_ = rightPresenceMultiplier;
    rightPresenceMinimumMargin_ = rightPresenceMinimumMargin;
    loaded_ = true;
    setError(error, {});
    return true;
  }

  void reset() {
    loaded_ = false;
    inputSize_ = {};
    sideWeights_.clear();
    leftPresenceWeights_.clear();
    rightPresenceWeights_.clear();
    sideRho_ = 0.0F;
    leftMultiplier_ = 0.0F;
    sideMinimumMargin_ = 0.0F;
    leftPresenceRho_ = 0.0F;
    leftPresenceMultiplier_ = 0.0F;
    leftPresenceMinimumMargin_ = 0.0F;
    rightPresenceRho_ = 0.0F;
    rightPresenceMultiplier_ = 0.0F;
    rightPresenceMinimumMargin_ = 0.0F;
  }

  EyeChannelPrediction classify(const QImage &rawFrame, std::string *error) const {
    EyeChannelPrediction prediction;
    if (!loaded_) {
      setError(error, "The Lite eye-channel classifier is not loaded.");
      return prediction;
    }
    if (rawFrame.isNull()) {
      setError(error, "The Lite eye-channel classifier input image is empty.");
      return prediction;
    }
    try {
      const QImage rgb = rawFrame.convertToFormat(QImage::Format_RGB888);
      const cv::Mat source(rgb.height(), rgb.width(), CV_8UC3,
                           const_cast<uchar *>(rgb.constBits()), rgb.bytesPerLine());
      const int x0 = source.cols * kCentralCropPercent / 100;
      const int x1 = source.cols * (100 - kCentralCropPercent) / 100;
      const int y0 = source.rows * kCentralCropPercent / 100;
      const int y1 = source.rows * (100 - kCentralCropPercent) / 100;
      if (x1 <= x0 || y1 <= y0) {
        setError(error, "The Lite eye-channel classifier input image is too small.");
        return prediction;
      }
      cv::Mat grayscale;
      cv::cvtColor(source(cv::Rect(x0, y0, x1 - x0, y1 - y0)), grayscale,
                       cv::COLOR_RGB2GRAY);
      cv::Mat resized;
      cv::resize(grayscale, resized, inputSize_, 0.0, 0.0, cv::INTER_AREA);
      cv::equalizeHist(resized, resized);
      std::vector<float> descriptor(static_cast<std::size_t>(resized.total()));
      for (int row = 0; row < resized.rows; ++row) {
        const uchar *pixels = resized.ptr<uchar>(row);
        for (int column = 0; column < resized.cols; ++column) {
          descriptor[static_cast<std::size_t>(row * resized.cols + column)] =
              static_cast<float>(pixels[column]) / 255.0F;
        }
      }
      if (descriptor.size() != sideWeights_.size() ||
          descriptor.size() != leftPresenceWeights_.size() ||
          descriptor.size() != rightPresenceWeights_.size()) {
        setError(error, "The Lite eye-channel classifier produced an invalid descriptor.");
        return prediction;
      }
      double leftPresenceRawScore = -static_cast<double>(leftPresenceRho_);
      double rightPresenceRawScore = -static_cast<double>(rightPresenceRho_);
      for (std::size_t index = 0; index < descriptor.size(); ++index) {
        leftPresenceRawScore += static_cast<double>(descriptor[index]) *
                                static_cast<double>(leftPresenceWeights_[index]);
        rightPresenceRawScore += static_cast<double>(descriptor[index]) *
                                 static_cast<double>(rightPresenceWeights_[index]);
      }
      const double leftPresenceScore =
          static_cast<double>(leftPresenceMultiplier_) * leftPresenceRawScore;
      const double rightPresenceScore =
          static_cast<double>(rightPresenceMultiplier_) * rightPresenceRawScore;
      const bool eyePresent =
          (std::isfinite(leftPresenceScore) &&
           leftPresenceScore >= static_cast<double>(leftPresenceMinimumMargin_)) ||
          (std::isfinite(rightPresenceScore) &&
           rightPresenceScore >= static_cast<double>(rightPresenceMinimumMargin_));
      prediction.pupilQualityAccepted = eyePresent;
      if (!eyePresent) {
        setError(error, {});
        return prediction;
      }
      double rawScore = -static_cast<double>(sideRho_);
      for (std::size_t index = 0; index < descriptor.size(); ++index) {
        rawScore += static_cast<double>(descriptor[index]) *
                    static_cast<double>(sideWeights_[index]);
      }
      const double leftScore = static_cast<double>(leftMultiplier_) * rawScore;
      if (!std::isfinite(leftScore) ||
          std::abs(leftScore) < static_cast<double>(sideMinimumMargin_)) {
        setError(error, {});
        return prediction;
      }
      prediction.leftScore = static_cast<float>(leftScore);
      prediction.side = leftScore > 0.0 ? EyeChannelSide::Left : EyeChannelSide::Right;
      prediction.valid = true;
      setError(error, {});
      return prediction;
    } catch (const cv::Exception &exception) {
      setError(error, std::string("Lite eye-channel classification failed: ") + exception.what());
      return prediction;
    }
  }

  bool loaded_ = false;
  cv::Size inputSize_;
  std::vector<float> sideWeights_;
  std::vector<float> leftPresenceWeights_;
  std::vector<float> rightPresenceWeights_;
  float sideRho_ = 0.0F;
  float leftMultiplier_ = 0.0F;
  float sideMinimumMargin_ = 0.0F;
  float leftPresenceRho_ = 0.0F;
  float leftPresenceMultiplier_ = 0.0F;
  float leftPresenceMinimumMargin_ = 0.0F;
  float rightPresenceRho_ = 0.0F;
  float rightPresenceMultiplier_ = 0.0F;
  float rightPresenceMinimumMargin_ = 0.0F;
};

LiteEyeChannelClassifier::LiteEyeChannelClassifier() : impl_(std::make_unique<Impl>()) {}
LiteEyeChannelClassifier::~LiteEyeChannelClassifier() = default;
LiteEyeChannelClassifier::LiteEyeChannelClassifier(LiteEyeChannelClassifier &&) noexcept = default;
LiteEyeChannelClassifier &
LiteEyeChannelClassifier::operator=(LiteEyeChannelClassifier &&) noexcept = default;

bool LiteEyeChannelClassifier::load(const std::filesystem::path &path, std::string *error) {
  return impl_->load(path, error);
}

void LiteEyeChannelClassifier::reset() {
  impl_->reset();
}

bool LiteEyeChannelClassifier::loaded() const noexcept {
  return impl_->loaded_;
}

std::size_t LiteEyeChannelClassifier::descriptorCount() const noexcept {
  return impl_->sideWeights_.size();
}

EyeChannelPrediction LiteEyeChannelClassifier::classify(const QImage &rawFrame,
                                                         std::string *error) const {
  return impl_->classify(rawFrame, error);
}

class EyeChannelClassifierWorker::Impl final {
public:
  ~Impl() {
    stop();
  }

  bool start(const std::filesystem::path &modelPath, std::string *error) {
    stop();
    LiteEyeChannelClassifier nextClassifier;
    if (!nextClassifier.load(modelPath, error)) {
      return false;
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      classifier_ = std::move(nextClassifier);
      running_ = true;
      enabled_ = false;
      qualityProbe_ = false;
      stopRequested_ = false;
      ++generation_;
      clearRoundLocked();
    }
    try {
      worker_ = std::thread([this] { run(); });
    } catch (const std::exception &exception) {
      {
        std::lock_guard<std::mutex> lock(mutex_);
        running_ = false;
        enabled_ = false;
        stopRequested_ = true;
        clearRoundLocked();
      }
      classifier_.reset();
      setError(error, std::string("Could not start the eye-channel classifier worker: ") +
                          exception.what());
      return false;
    }
    return true;
  }

  void stop() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stopRequested_ = true;
      running_ = false;
      enabled_ = false;
      qualityProbe_ = false;
      ++generation_;
      clearRoundLocked();
    }
    cv_.notify_all();
    if (worker_.joinable()) {
      worker_.join();
    }
    classifier_.reset();
  }

  void beginQualityProbe() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!running_ || (enabled_ && qualityProbe_)) {
      return;
    }
    ++generation_;
    clearRoundLocked();
    qualityProbe_ = true;
    enabled_ = true;
  }

  void beginRound() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!running_) {
      return;
    }
    ++generation_;
    clearRoundLocked();
    qualityProbe_ = false;
    enabled_ = true;
  }

  void cancelRound() {
    std::lock_guard<std::mutex> lock(mutex_);
    ++generation_;
    clearRoundLocked();
    qualityProbe_ = false;
    enabled_ = false;
  }

  void submit(EyeChannelStream stream, std::uint32_t sequence, const QImage &rawFrame) {
    if (rawFrame.isNull()) {
      return;
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (!running_ || !enabled_ || stopRequested_) {
        return;
      }
      const std::size_t index = streamIndex(stream);
      const double sampleSeconds = steadyClockSeconds();
      if (qualityProbe_ && std::isfinite(lastProbeSubmissionSeconds_[index]) &&
          sampleSeconds - lastProbeSubmissionSeconds_[index] <
              kQualityProbeMinimumIntervalSeconds) {
        return;
      }
      lastProbeSubmissionSeconds_[index] = sampleSeconds;
      pending_[index] = WorkItem{stream, sequence, sampleSeconds, rawFrame, generation_};
    }
    cv_.notify_one();
  }

  std::vector<EyeChannelClassifiedFrame> takeResults() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<EyeChannelClassifiedFrame> output;
    output.reserve(results_.size());
    while (!results_.empty()) {
      output.push_back(std::move(results_.front()));
      results_.pop_front();
    }
    return output;
  }

  bool running() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return running_;
  }

  bool enabled() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return enabled_;
  }

private:
  struct WorkItem {
    EyeChannelStream stream = EyeChannelStream::CurrentLeft;
    std::uint32_t sequence = 0;
    double steadySeconds = 0.0;
    QImage rawFrame;
    std::uint64_t generation = 0;
  };

  static std::size_t streamIndex(EyeChannelStream stream) noexcept {
    return stream == EyeChannelStream::CurrentLeft ? 0U : 1U;
  }

  void clearRoundLocked() {
    pending_ = {};
    results_.clear();
    nextStream_ = 0;
    lastProbeSubmissionSeconds_.fill(
        std::numeric_limits<double>::quiet_NaN());
  }

  std::optional<WorkItem> takeNextWorkLocked() {
    for (std::size_t offset = 0; offset < pending_.size(); ++offset) {
      const std::size_t index = (nextStream_ + offset) % pending_.size();
      if (!pending_[index].has_value()) {
        continue;
      }
      std::optional<WorkItem> work = std::move(pending_[index]);
      pending_[index].reset();
      nextStream_ = (index + 1U) % pending_.size();
      return work;
    }
    return std::nullopt;
  }

  void run() {
#if defined(_WIN32)
    (void)SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
    for (;;) {
      WorkItem work;
      {
        std::unique_lock<std::mutex> lock(mutex_);
        cv_.wait(lock, [this] {
          return stopRequested_ ||
                 (enabled_ && (pending_[0].has_value() || pending_[1].has_value()));
        });
        if (stopRequested_) {
          return;
        }
        std::optional<WorkItem> selected = takeNextWorkLocked();
        if (!selected.has_value()) {
          continue;
        }
        work = std::move(*selected);
      }

      EyeChannelPrediction prediction;
      try {
        prediction = classifier_.classify(work.rawFrame);
      } catch (...) {
        // A malformed frame or transient allocation failure is an invalid vote;
        // it must not terminate the long-lived worker or force a channel swap.
      }
      {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_ || !enabled_ || stopRequested_ || work.generation != generation_) {
          continue;
        }
        if (results_.size() >= kMaximumQueuedResults) {
          results_.pop_front();
        }
        results_.push_back(EyeChannelClassifiedFrame{
            work.stream, work.sequence, work.steadySeconds, prediction});
      }
    }
  }

  mutable std::mutex mutex_;
  static constexpr std::size_t kMaximumQueuedResults = 90;
  std::condition_variable cv_;
  std::thread worker_;
  LiteEyeChannelClassifier classifier_;
  std::array<std::optional<WorkItem>, 2> pending_;
  std::deque<EyeChannelClassifiedFrame> results_;
  std::array<double, 2> lastProbeSubmissionSeconds_ = {
      std::numeric_limits<double>::quiet_NaN(),
      std::numeric_limits<double>::quiet_NaN()};
  std::size_t nextStream_ = 0;
  std::uint64_t generation_ = 0;
  bool running_ = false;
  bool enabled_ = false;
  bool qualityProbe_ = false;
  bool stopRequested_ = false;
};

EyeChannelClassifierWorker::EyeChannelClassifierWorker() : impl_(std::make_unique<Impl>()) {}
EyeChannelClassifierWorker::~EyeChannelClassifierWorker() = default;

bool EyeChannelClassifierWorker::start(const std::filesystem::path &modelPath,
                                       std::string *error) {
  return impl_->start(modelPath, error);
}

void EyeChannelClassifierWorker::stop() {
  impl_->stop();
}

void EyeChannelClassifierWorker::beginQualityProbe() {
  impl_->beginQualityProbe();
}

void EyeChannelClassifierWorker::beginRound() {
  impl_->beginRound();
}

void EyeChannelClassifierWorker::cancelRound() {
  impl_->cancelRound();
}

void EyeChannelClassifierWorker::submit(EyeChannelStream stream, std::uint32_t sequence,
                                        const QImage &rawFrame) {
  impl_->submit(stream, sequence, rawFrame);
}

std::vector<EyeChannelClassifiedFrame> EyeChannelClassifierWorker::takeResults() {
  return impl_->takeResults();
}

bool EyeChannelClassifierWorker::running() const {
  return impl_->running();
}

bool EyeChannelClassifierWorker::enabled() const {
  return impl_->enabled();
}

EyeChannelAssignmentDecider::EyeChannelAssignmentDecider(EyeChannelAssignmentConfig config)
    : config_(config) {
  config_.minimumValidSamplesPerStream = std::max(1, config_.minimumValidSamplesPerStream);
  config_.maximumAttemptsPerStream =
      std::max(config_.minimumValidSamplesPerStream, config_.maximumAttemptsPerStream);
  config_.requiredAgreement = std::clamp(config_.requiredAgreement, 0.5, 1.0);
}

void EyeChannelAssignmentDecider::reset() {
  currentLeft_ = {};
  currentRight_ = {};
  decision_ = EyeChannelAssignmentDecision::Collecting;
}

void EyeChannelAssignmentDecider::observe(EyeChannelStream stream,
                                          const EyeChannelPrediction &prediction) {
  if (decision_ != EyeChannelAssignmentDecision::Collecting) {
    return;
  }
  Votes &target = votes(stream);
  ++target.attempts;
  if (prediction.valid) {
    if (prediction.side == EyeChannelSide::Left) {
      ++target.left;
    } else if (prediction.side == EyeChannelSide::Right) {
      ++target.right;
    }
  }
  updateDecision();
}

EyeChannelAssignmentDecision EyeChannelAssignmentDecider::decision() const noexcept {
  return decision_;
}

int EyeChannelAssignmentDecider::validSamples(EyeChannelStream stream) const noexcept {
  const Votes &sample = votes(stream);
  return sample.left + sample.right;
}

int EyeChannelAssignmentDecider::attempts(EyeChannelStream stream) const noexcept {
  return votes(stream).attempts;
}

const EyeChannelAssignmentDecider::Votes &
EyeChannelAssignmentDecider::votes(EyeChannelStream stream) const noexcept {
  return stream == EyeChannelStream::CurrentLeft ? currentLeft_ : currentRight_;
}

EyeChannelAssignmentDecider::Votes &
EyeChannelAssignmentDecider::votes(EyeChannelStream stream) noexcept {
  return stream == EyeChannelStream::CurrentLeft ? currentLeft_ : currentRight_;
}

void EyeChannelAssignmentDecider::updateDecision() {
  const int leftValid = currentLeft_.left + currentLeft_.right;
  const int rightValid = currentRight_.left + currentRight_.right;
  if (leftValid >= config_.minimumValidSamplesPerStream &&
      rightValid >= config_.minimumValidSamplesPerStream) {
    const double currentLeftAgreement = static_cast<double>(currentLeft_.left) / leftValid;
    const double currentRightAgreement = static_cast<double>(currentRight_.right) / rightValid;
    const double swappedLeftAgreement = static_cast<double>(currentLeft_.right) / leftValid;
    const double swappedRightAgreement = static_cast<double>(currentRight_.left) / rightValid;
    if (currentLeftAgreement >= config_.requiredAgreement &&
        currentRightAgreement >= config_.requiredAgreement) {
      decision_ = EyeChannelAssignmentDecision::Keep;
      return;
    }
    if (swappedLeftAgreement >= config_.requiredAgreement &&
        swappedRightAgreement >= config_.requiredAgreement) {
      decision_ = EyeChannelAssignmentDecision::Swap;
      return;
    }
  }
  if (currentLeft_.attempts >= config_.maximumAttemptsPerStream &&
      currentRight_.attempts >= config_.maximumAttemptsPerStream) {
    decision_ = EyeChannelAssignmentDecision::Inconclusive;
  }
}

void EyeChannelPupilQualityGate::reset() noexcept {
  hasObservedSequence_ = false;
  lastObservedSequence_ = 0;
  clearAcceptedRun();
}

bool EyeChannelPupilQualityGate::observe(std::uint32_t sequence,
                                         double steadySeconds,
                                         bool qualityAccepted) noexcept {
  if (hasObservedSequence_ && sequence == lastObservedSequence_) {
    return stable_;
  }
  hasObservedSequence_ = true;
  lastObservedSequence_ = sequence;

  if (!qualityAccepted || !std::isfinite(steadySeconds)) {
    clearAcceptedRun();
    return false;
  }
  const double sampleGapSeconds = steadySeconds - lastAcceptedSeconds_;
  if (acceptedSamples_ == 0 || sampleGapSeconds < 0.0 ||
      sampleGapSeconds > kEyeChannelPupilQualityMaximumSampleGapSeconds) {
    beginAcceptedRun(steadySeconds);
    return false;
  }

  lastAcceptedSeconds_ = steadySeconds;
  ++acceptedSamples_;
  stableSeconds_ = std::max(0.0, steadySeconds - firstAcceptedSeconds_);
  stable_ = acceptedSamples_ >= kEyeChannelPupilQualitySamplesRequired &&
            stableSeconds_ >= kEyeChannelPupilQualitySecondsRequired;
  return stable_;
}

bool EyeChannelPupilQualityGate::stable() const noexcept {
  return stable_;
}

double EyeChannelPupilQualityGate::stableSeconds() const noexcept {
  return stableSeconds_;
}

int EyeChannelPupilQualityGate::acceptedSamples() const noexcept {
  return acceptedSamples_;
}

void EyeChannelPupilQualityGate::beginAcceptedRun(double steadySeconds) noexcept {
  firstAcceptedSeconds_ = steadySeconds;
  lastAcceptedSeconds_ = steadySeconds;
  stableSeconds_ = 0.0;
  acceptedSamples_ = 1;
  stable_ = false;
}

void EyeChannelPupilQualityGate::clearAcceptedRun() noexcept {
  firstAcceptedSeconds_ = 0.0;
  lastAcceptedSeconds_ = 0.0;
  stableSeconds_ = 0.0;
  acceptedSamples_ = 0;
  stable_ = false;
}

void EyeChannelAutoAssignmentSession::beginApplicationSession(bool modeEnabled) {
  applicationSessionStarted_ = true;
  modeEnabled_ = modeEnabled;
  hardwareConnected_ = false;
  resolvedForConnection_ = false;
  available_ = true;
  selectIdlePhase();
}

EyeChannelAutoAssignmentSessionAction
EyeChannelAutoAssignmentSession::setModeEnabled(bool enabled) {
  if (modeEnabled_ == enabled) {
    return EyeChannelAutoAssignmentSessionAction::None;
  }
  const bool cancelRound = phase_ == EyeChannelAutoAssignmentPhase::Collecting && !enabled;
  modeEnabled_ = enabled;
  selectIdlePhase();
  return cancelRound ? EyeChannelAutoAssignmentSessionAction::CancelRound
                     : EyeChannelAutoAssignmentSessionAction::None;
}

EyeChannelAutoAssignmentSessionAction
EyeChannelAutoAssignmentSession::setHardwareConnected(bool connected,
                                                       bool newConnection) {
  if (hardwareConnected_ == connected && !newConnection) {
    return EyeChannelAutoAssignmentSessionAction::None;
  }
  const bool cancelRound = phase_ == EyeChannelAutoAssignmentPhase::Collecting &&
                           (!connected || newConnection);
  hardwareConnected_ = connected;
  if (!connected || newConnection) {
    resolvedForConnection_ = false;
  }
  selectIdlePhase();
  return cancelRound ? EyeChannelAutoAssignmentSessionAction::CancelRound
                     : EyeChannelAutoAssignmentSessionAction::None;
}

EyeChannelAutoAssignmentSessionAction
EyeChannelAutoAssignmentSession::observeStablePupils(bool bothStable) {
  if (phase_ == EyeChannelAutoAssignmentPhase::WaitingForNewStableEpisode) {
    if (!bothStable) {
      phase_ = EyeChannelAutoAssignmentPhase::WaitingForStablePupils;
    }
    return EyeChannelAutoAssignmentSessionAction::None;
  }
  if (phase_ == EyeChannelAutoAssignmentPhase::WaitingForStablePupils &&
      bothStable) {
    phase_ = EyeChannelAutoAssignmentPhase::Collecting;
    return EyeChannelAutoAssignmentSessionAction::StartRound;
  }
  if (phase_ == EyeChannelAutoAssignmentPhase::Collecting && !bothStable) {
    phase_ = EyeChannelAutoAssignmentPhase::WaitingForStablePupils;
    return EyeChannelAutoAssignmentSessionAction::CancelRound;
  }
  return EyeChannelAutoAssignmentSessionAction::None;
}

EyeChannelAutoAssignmentSessionAction
EyeChannelAutoAssignmentSession::cancelForPipelineRestart() {
  const bool cancelRound = phase_ == EyeChannelAutoAssignmentPhase::Collecting;
  if (cancelRound || phase_ == EyeChannelAutoAssignmentPhase::WaitingForNewStableEpisode) {
    selectIdlePhase();
  }
  return cancelRound ? EyeChannelAutoAssignmentSessionAction::CancelRound
                     : EyeChannelAutoAssignmentSessionAction::None;
}

void EyeChannelAutoAssignmentSession::markDecision(
    EyeChannelAssignmentDecision decision) {
  if (phase_ != EyeChannelAutoAssignmentPhase::Collecting) {
    return;
  }
  switch (decision) {
  case EyeChannelAssignmentDecision::Keep:
  case EyeChannelAssignmentDecision::Swap:
    resolvedForConnection_ = true;
    phase_ = EyeChannelAutoAssignmentPhase::Completed;
    return;
  case EyeChannelAssignmentDecision::Inconclusive:
    phase_ = EyeChannelAutoAssignmentPhase::WaitingForNewStableEpisode;
    return;
  case EyeChannelAssignmentDecision::Collecting:
    return;
  }
}

void EyeChannelAutoAssignmentSession::markManualOverride() {
  resolvedForConnection_ = true;
  selectIdlePhase();
}

void EyeChannelAutoAssignmentSession::markUnavailable() {
  available_ = false;
  phase_ = EyeChannelAutoAssignmentPhase::Disabled;
}

EyeChannelAutoAssignmentPhase EyeChannelAutoAssignmentSession::phase() const noexcept {
  return phase_;
}

bool EyeChannelAutoAssignmentSession::resolvedForConnection() const noexcept {
  return resolvedForConnection_;
}

bool EyeChannelAutoAssignmentSession::finished() const noexcept {
  return phase_ == EyeChannelAutoAssignmentPhase::Disabled ||
         phase_ == EyeChannelAutoAssignmentPhase::Completed;
}

void EyeChannelAutoAssignmentSession::selectIdlePhase() noexcept {
  if (!applicationSessionStarted_ || !modeEnabled_ || !available_) {
    phase_ = EyeChannelAutoAssignmentPhase::Disabled;
  } else if (!hardwareConnected_) {
    phase_ = EyeChannelAutoAssignmentPhase::WaitingForHardware;
  } else if (resolvedForConnection_) {
    phase_ = EyeChannelAutoAssignmentPhase::Completed;
  } else {
    phase_ = EyeChannelAutoAssignmentPhase::WaitingForStablePupils;
  }
}

} // namespace etcap
