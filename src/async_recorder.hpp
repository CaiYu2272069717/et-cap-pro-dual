#pragma once

#include "camera_backend.hpp"

#include <array>
#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <future>
#include <mutex>
#include <thread>

namespace etcap {

enum class RecorderWriteState {
  Written,
  DroppedByQueue,
  WriteFailed,
};

using RecorderWriteStateCallback = std::function<void(uint32_t sequence, RecorderWriteState state)>;

struct ChannelQualityStats {
  std::string channel, backend, grade = "FAIL";
  uint64_t frames = 0, sequence_missing_frames = 0, sequence_resets = 0;
  uint64_t bytes_written = 0;
  double duration = 0, effective_fps = 0, expected_fps = 0, delivery_ratio = 0;
  double dt_p50_ms = 0, dt_p95_ms = 0, dt_max_ms = 0;
  bool sequence_authoritative = false, write_integrity = false;
  uint64_t per_sec_min = 0, per_sec_max = 0, per_sec_deficit_frames = 0;
  uint64_t long_stall_count = 0, queue_overflow_drops = 0;
  std::vector<uint32_t> fps_buckets;
};

class AsyncChannelRecorder {
public:
  static constexpr size_t kQueueCapacity = 256;
  static constexpr unsigned kFlagQueueOverflow = 1, kFlagWriteError = 2;
  ~AsyncChannelRecorder();
  bool start(const std::filesystem::path &mjpegPath, double expectedFps, bool authoritative,
             RecorderWriteStateCallback onWriteState = {});
  bool enqueue(const char *data, size_t bytes, uint32_t width, uint32_t height, uint32_t sequence,
               bool sequenceAuthoritative, double steadySeconds, double wallUtcSeconds, double captureSeconds);
  // The control thread can close several inputs together before joining their writers.
  void finishInput();
  void stop();
  const ChannelQualityStats &lastStats() const { return stats_; } // Control thread, after stop().
  uint64_t writtenFrames() const noexcept { return writtenFrames_.load(std::memory_order_relaxed); }
  uint64_t droppedByQueue() const noexcept { return droppedByQueue_.load(std::memory_order_relaxed); }
  uint64_t failedWrites() const noexcept { return failedWrites_.load(std::memory_order_relaxed); }
  uint64_t sequenceDiscontinuities() const noexcept {
    return sequenceDiscontinuities_.load(std::memory_order_relaxed);
  }
  size_t queuedBytes() const noexcept { return queuedBytes_.load(std::memory_order_relaxed); }

private:
  struct Slot { RawFramePacket packet; unsigned flags = 0; };
  void writeLoop(const std::filesystem::path &, std::promise<bool> &);
  void notifyWriteState(uint32_t sequence, RecorderWriteState state);
  std::array<Slot, kQueueCapacity> ring_;
  std::mutex inputMutex_, wakeMutex_;
  std::condition_variable ready_;
  std::atomic<bool> accepting_{false}, done_{true};
  std::atomic<uint64_t> published_{0}, consumed_{0};
  std::atomic<uint64_t> writtenFrames_{0}, droppedByQueue_{0}, failedWrites_{0}, sequenceDiscontinuities_{0};
  std::atomic<size_t> queuedBytes_{0};
  uint64_t queueOverflowDrops_ = 0;
  bool overflowPending_ = false;
  double startSeconds_ = 0, endSeconds_ = 0;
  RecorderWriteStateCallback onWriteState_;
  ChannelQualityStats stats_;
  std::thread writer_;
};

struct SessionChannelMeta {
  std::string channel;
  int vid = 0;
  int pid = 0;
  int width = 0;
  int height = 0;
  double expected_fps = 30.0;
  bool rotate180 = false;
  bool sequence_authoritative = false;
  std::string backend;
};

struct SessionUsabilityStats {
  bool available = false;
  uint64_t scene_frames = 0;
  uint64_t pupil_detected_frames = 0;
  uint64_t eye_model_valid_frames = 0;
  uint64_t mapped_gaze_valid_frames = 0;
  double pupil_detected_ratio = 0.0;
  double eye_model_valid_ratio = 0.0;
  double mapped_gaze_valid_ratio = 0.0;
  double gaze_age_p50_ms = 0.0;
  double gaze_age_p95_ms = 0.0;
};

struct CalibrationSummaryStats {
  bool valid = false;
  std::string model_id;
  double fit_mean_px = 0.0;
  double fit_rms_px = 0.0;
  double fit_max_px = 0.0;
  double loocv_mean_px = 0.0;
  double loocv_p95_px = 0.0;
  double loocv_mean_deg = 0.0;
  double loocv_p95_deg = 0.0;
};

SessionUsabilityStats summarizeDataCsvUsability(const std::filesystem::path &dataCsvPath);

bool writeSessionMetaJson(const std::filesystem::path &sessionDir,
                          const std::string &kitName,
                          const std::string &backendName,
                          const std::string &pupilModelName,
                          bool binocularMode,
                          bool rawRecordingOnly,
                          const std::vector<SessionChannelMeta> &channels);

std::string computeOverallSessionGrade(const std::vector<ChannelQualityStats> &channels);

bool writeSessionQualityReportJson(const std::filesystem::path &sessionDir, const std::string &kitName,
                                   const std::string &backendName, const std::vector<ChannelQualityStats> &channels);

bool writeSessionQualityReportJson(const std::filesystem::path &sessionDir, const std::string &kitName,
                                   const std::string &backendName, const std::vector<ChannelQualityStats> &channels,
                                   const SessionUsabilityStats *usability,
                                   const CalibrationSummaryStats *calibration);

bool writeSessionQualityReportHtml(const std::filesystem::path &sessionDir, const std::string &kitName,
                                   const std::string &backendName, const std::vector<ChannelQualityStats> &channels,
                                   const SessionUsabilityStats *usability = nullptr,
                                   const CalibrationSummaryStats *calibration = nullptr);

} // namespace etcap
