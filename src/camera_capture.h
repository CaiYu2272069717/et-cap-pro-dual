#pragma once

#include "async_recorder.hpp"
#include "uvc_camera_profiles.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include <QtCore/QByteArray>

struct CameraSpec {
  std::string label;
  std::string product;
  std::string serial;
  int vid = 0;
  int pid = 0;
  int width = 0;
  int height = 0;
  int descriptorFps = 0;
  int actualFps = 0;
  bool overrideInterval = false;
  bool rotate180 = false;
  float bandwidthFactor = 2.0f;
  int bus = 0;
  int address = 0;
  int matchIndex = 0;
  std::vector<std::pair<int, int>> excludedDevices;
  std::string dshowDevicePath;
  etcap::HardwareKit hardwareKit = etcap::HardwareKit::Unknown;
  etcap::CameraModel cameraModel = etcap::CameraModel::Unknown;
  etcap::CaptureBackend backend = etcap::CaptureBackend::DirectShowNative;
};

CameraSpec scene1080pCameraSpec();
CameraSpec leftEyeCameraSpec();
CameraSpec rightEyeCameraSpec();
CameraSpec liteLeftEye120CameraSpec();
CameraSpec liteRightEye120CameraSpec();
CameraSpec proV1Scene1080pCameraSpec();
CameraSpec proV1RightEyeCameraSpec();
CameraSpec proScene1080pCameraSpec();
CameraSpec proLeftEyeCameraSpec();
CameraSpec proRightEyeCameraSpec();
CameraSpec disabledCameraSpec(const std::string &label);

namespace etcap {

struct CameraDeviceInfo {
  std::string product;
  std::string serial;
  int vid = 0;
  int pid = 0;
  int bus = 0;
  int address = 0;
  std::string dshowDevicePath;
  HardwareKit hardwareKit = HardwareKit::Unknown;
  CameraModel cameraModel = CameraModel::Unknown;
  CaptureBackend backend = CaptureBackend::DirectShowNative;
  std::vector<CameraStreamProfile> mjpgProfiles;
  std::string probeError;
  double probeElapsedMs = 0.0;
};

[[nodiscard]] bool preferNativeDirectShowCapture();
[[nodiscard]] std::vector<CameraDeviceInfo> enumerateCameraDevices();
[[nodiscard]] std::vector<CameraStreamProfile>
enumerateCameraStreamProfiles(const CameraDeviceInfo &device);

} // namespace etcap

struct Snapshot {
  QByteArray jpeg;
  double fps = 0.0;
  double steadySeconds = 0.0;
  double captureSeconds = 0.0;
  uint32_t sequence = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  std::size_t bytes = 0;
  bool hasFrame = false;
  bool hasCaptureTime = false;
  std::string error;
  std::string directShowDevicePath;
};

struct RecordingStats {
  std::size_t queuedBytes = 0;
  std::uint64_t writtenFrames = 0;
  std::uint64_t droppedByWriterQueue = 0;
  std::uint64_t failedWrites = 0;
  std::uint64_t sequenceDiscontinuities = 0;
};

enum class RecordingFrameWriteState {
  Pending,
  Written,
  DroppedByWriterQueue,
  WriteFailed,
  Unavailable,
};

class CameraCapture final {
public:
  explicit CameraCapture(CameraSpec spec);
  ~CameraCapture();
  CameraCapture(const CameraCapture &) = delete;
  CameraCapture &operator=(const CameraCapture &) = delete;

  void start();
  void stop();
  void restart();
  void setSpec(CameraSpec spec);

  [[nodiscard]] Snapshot snapshot() const;
  [[nodiscard]] const CameraSpec &spec() const noexcept;
  [[nodiscard]] bool enabled() const noexcept;
  [[nodiscard]] bool isRunning() const noexcept;

  bool startRecording(const std::filesystem::path &mjpegPath);
  void finishRecordingInput();
  void stopRecording();
  [[nodiscard]] bool isRecording() const noexcept;
  [[nodiscard]] RecordingStats recordingStats() const;
  [[nodiscard]] etcap::ChannelQualityStats lastQualityStats() const;
  [[nodiscard]] RecordingFrameWriteState recordingFrameWriteState(uint32_t sequence) const;

private:
  struct MatchedDevice;

  static void uvcFrameCallback(struct uvc_frame *frame, void *userPtr);
  void runSafely();
  void runDirectShow();
  void runLibUvc();
  void onRawFrame(const char *data, size_t bytes, uint32_t width, uint32_t height,
                  uint32_t rawSequence, bool sequenceAuthoritative,
                  double steadySec, double wallUtcSec, double captureSec, bool hasCaptureTime,
                  std::string_view directShowDevicePath = {});
  void setError(const std::string &error);
  void setDisconnected(const std::string &error);
  void waitForReconnectRetry();
  MatchedDevice findUvcDevice(struct uvc_context *context);
  struct uvc_device_handle *openCompatibleSubdevice(struct uvc_device *device,
                                                     struct uvc_stream_ctrl *control);
  bool configureUvcStream(struct uvc_device_handle *handle, struct uvc_stream_ctrl *control,
                          bool reportError = true);
  void setRecordingFrameWriteStateLocked(uint32_t sequence, RecordingFrameWriteState state);

  CameraSpec spec_;
  std::atomic<bool> running_{false};
  std::thread streamThread_;

  mutable std::mutex frameMutex_;
  Snapshot snapshot_;
  std::atomic<int> fpsCount_{0};
  std::atomic<double> fps_{0.0};
  std::atomic<double> lastFrameSeconds_{0.0};
  double fpsStartSeconds_ = 0.0;
  double lastMonotonicSteady_ = 0.0;
  std::atomic<uint32_t> monotonicSequence_{0};

  std::atomic<bool> recording_{false};
  mutable std::mutex recordStateMutex_;
  etcap::AsyncChannelRecorder asyncRecorder_;
  etcap::ChannelQualityStats lastQualityStats_;
  std::unordered_map<uint32_t, RecordingFrameWriteState> recordingFrameWriteStates_;
  std::deque<uint32_t> recordingFrameWriteOrder_;
};
