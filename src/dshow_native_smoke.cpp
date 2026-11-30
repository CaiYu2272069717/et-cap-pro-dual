#include "async_recorder.hpp"
#include "dshow_native_backend.hpp"
#include "uvc_camera_profiles.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

struct ChannelRun {
  std::string label;
  etcap::CameraBackendConfig cfg;
  double expectedFps = 30.0;
  std::unique_ptr<etcap::NativeDirectShowBackend> backend;
  etcap::AsyncChannelRecorder recorder;
  std::atomic<uint64_t> rxFrames{0};
  std::mutex latMutex;
  std::vector<double> enqueueUs;
  std::string lastError;
};

double percentile(std::vector<double> v, double p) {
  if (v.empty()) {
    return 0.0;
  }
  std::sort(v.begin(), v.end());
  size_t idx = static_cast<size_t>(p * static_cast<double>(v.size() - 1));
  return v[idx];
}

bool waitFirstFrame(const ChannelRun &ch, int timeoutMs) {
  auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
  while (std::chrono::steady_clock::now() < deadline) {
    if (ch.rxFrames.load(std::memory_order_relaxed) > 0) {
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  return ch.rxFrames.load(std::memory_order_relaxed) > 0;
}

bool runKitSmoke(const std::string &kitName,
                 const std::vector<std::pair<etcap::CameraBackendConfig, double>> &specs,
                 bool masterFirst,
                 int seconds,
                 const std::filesystem::path &outDir) {
  std::cout << "\n================ C++ NativeDirectShow Smoke: " << kitName << " (" << seconds
            << "s) ================\n";
  std::filesystem::create_directories(outDir);

  std::vector<std::unique_ptr<ChannelRun>> channels;
  channels.reserve(specs.size());
  for (const auto &item : specs) {
    auto ch = std::make_unique<ChannelRun>();
    ch->label = item.first.label;
    ch->cfg = item.first;
    ch->expectedFps = item.second;
    ch->backend = std::make_unique<etcap::NativeDirectShowBackend>();
    channels.push_back(std::move(ch));
  }

  std::atomic<bool> recording{false};
  for (size_t i = 0; i < channels.size(); ++i) {
    ChannelRun *ch = channels[i].get();
    bool ok = ch->backend->start(
        ch->cfg,
        [ch, &recording](const etcap::RawFrameView &view) {
          ch->rxFrames.fetch_add(1, std::memory_order_relaxed);
          if (recording.load(std::memory_order_relaxed)) {
            auto t0 = std::chrono::steady_clock::now();
            ch->recorder.enqueue(view.data, view.bytes, view.width, view.height, view.sequence,
                                 view.sequenceAuthoritative, view.steadySeconds, view.wallUtcSeconds,
                                 view.captureSeconds);
            double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
            std::lock_guard<std::mutex> lock(ch->latMutex);
            if (ch->enqueueUs.size() < 20000) {
              ch->enqueueUs.push_back(us);
            }
          }
        },
        [ch](const std::string &err) {
          std::lock_guard<std::mutex> lock(ch->latMutex);
          ch->lastError = err;
          std::cerr << "  [" << ch->label << "] ERROR: " << err << "\n";
        });
    if (!ok) {
      std::cerr << "  [" << ch->label << "] backend->start() returned false!\n";
      for (int j = static_cast<int>(i); j >= 0; --j) {
        channels[static_cast<size_t>(j)]->backend->stop();
      }
      return false;
    }

    if (masterFirst && i == 0) {
      bool got = waitFirstFrame(*ch, 3000);
      std::cout << "  Master [" << ch->label << "] first frame ready=" << (got ? "true" : "false") << "\n";
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
    } else if (masterFirst && i == 1) {
      waitFirstFrame(*ch, 2000);
    }
  }

  // Wait for all streams to produce frames
  for (auto &ch : channels) {
    waitFirstFrame(*ch, 3000);
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(400));

  // Start async recorders
  for (auto &ch : channels) {
    if (!ch->recorder.start(outDir / (ch->label + ".mjpeg"), ch->expectedFps, false)) {
      std::cerr << "  [" << ch->label << "] recorder.start() failed!\n";
      return false;
    }
  }
  recording.store(true, std::memory_order_release);
  std::this_thread::sleep_for(std::chrono::seconds(seconds));
  recording.store(false, std::memory_order_release);

  // Close recorder inputs together, then drain
  for (auto &ch : channels) {
    ch->recorder.finishInput();
  }
  std::vector<etcap::ChannelQualityStats> allStats;
  bool allOk = true;
  for (auto &ch : channels) {
    ch->recorder.stop();
    const auto &st = ch->recorder.lastStats();
    allStats.push_back(st);
    std::vector<double> lats;
    {
      std::lock_guard<std::mutex> lock(ch->latMutex);
      lats = ch->enqueueUs;
    }
    std::cout << "  [" << st.channel << "] frames=" << st.frames << " dur=" << std::fixed << std::setprecision(2)
              << st.duration << "s eff_fps=" << st.effective_fps << "/" << st.expected_fps
              << " (" << (st.delivery_ratio * 100.0) << "%)"
              << " per_sec=[" << st.per_sec_min << ".." << st.per_sec_max << "]"
              << " stalls=" << st.long_stall_count
              << " overflow=" << st.queue_overflow_drops
              << " write_ok=" << (st.write_integrity ? "true" : "false")
              << " enqueue_us(p50=" << std::setprecision(1) << percentile(lats, 0.50)
              << ", p95=" << percentile(lats, 0.95)
              << ", max=" << percentile(lats, 1.0) << ")"
              << " grade=" << st.grade << "\n";
    if (!st.write_integrity || st.frames == 0 || st.grade == "FAIL") {
      allOk = false;
    }
  }

  // Stop slaves first, master last
  for (int i = static_cast<int>(channels.size()) - 1; i >= 0; --i) {
    channels[static_cast<size_t>(i)]->backend->stop();
  }

  bool jsonOk = etcap::writeSessionQualityReportJson(outDir, kitName, "dshow-native", allStats);
  std::cout << "  quality_report.json written=" << (jsonOk ? "true" : "false")
            << " -> " << (outDir / "quality_report.json").string() << "\n";
  return allOk && jsonOk;
}

} // namespace

int main(int argc, char **argv) {
  int seconds = 8;
  std::filesystem::path outRoot = std::filesystem::temp_directory_path() / "etcap_cpp_native_smoke";
  if (argc >= 2) {
    seconds = std::max(2, std::atoi(argv[1]));
  }
  if (argc >= 3) {
    outRoot = argv[2];
  }

  auto devs = etcap::enumerateNativeDirectShowDevices();
  std::cout << "=== Native COM DirectShow Enumerated Devices (" << devs.size() << ") ===\n";
  std::string proV2Scene, proV2Ir1, proV2Ir2;
  std::string proV1Scene, proV1RightEye;
  std::string liteScene;
  std::vector<std::string> liteEyes;
  for (const auto &d : devs) {
    auto kit = etcap::classifyHardwareKit(d.vid, d.pid);
    auto model = etcap::classifyCameraByVidPid(d.vid, d.pid);
    std::cout << "  " << d.friendlyName << " | VID:PID=" << std::hex << std::setw(4) << std::setfill('0') << d.vid
              << ":" << std::setw(4) << std::setfill('0') << d.pid << std::dec
              << " | kit=" << etcap::hardwareKitName(kit)
              << " | model=" << etcap::cameraModelName(model) << "\n";
    if (d.vid == etcap::kProSceneCameraVid && d.pid == etcap::kProSceneCameraPid) {
      proV2Scene = d.devicePath;
    } else if (d.vid == etcap::kProEyeCameraVid && d.pid == etcap::kProIr1CameraPid) {
      proV2Ir1 = d.devicePath;
    } else if (d.vid == etcap::kProEyeCameraVid && d.pid == etcap::kProIr2CameraPid) {
      proV2Ir2 = d.devicePath;
    } else if (d.vid == etcap::kProV1SceneCameraVid && d.pid == etcap::kProV1SceneCameraPid) {
      proV1Scene = d.devicePath;
    } else if (d.vid == etcap::kProV1EyeCameraVid && d.pid == etcap::kProV1EyeCameraPid) {
      proV1RightEye = d.devicePath;
    } else if (d.vid == etcap::kLiteSceneCameraVid && d.pid == etcap::kLiteSceneCameraPid) {
      liteScene = d.devicePath;
    } else if (d.vid == etcap::kLiteEyeCameraVid && d.pid == etcap::kLiteEyeCameraPid) {
      liteEyes.push_back(d.devicePath);
    }
  }

  bool okAll = true;
  int kitsTested = 0;
  if (!proV2Scene.empty() && !proV2Ir1.empty() && !proV2Ir2.empty()) {
    ++kitsTested;
    etcap::CameraBackendConfig s{}, l{}, r{};
    s.label = "Scene"; s.dshowAltName = proV2Scene; s.width = 1920; s.height = 1080; s.descriptorFps = 30; s.actualFps = 30;
    l.label = "Left Eye"; l.dshowAltName = proV2Ir1; l.width = 640; l.height = 480; l.descriptorFps = 24; l.actualFps = 240;
    r.label = "Right Eye"; r.dshowAltName = proV2Ir2; r.width = 640; r.height = 480; r.descriptorFps = 24; r.actualFps = 240;
    okAll = runKitSmoke("pro-v2", {{s, 30.0}, {l, 240.0}, {r, 240.0}}, true, seconds, outRoot / "pro_v2") && okAll;
  } else {
    std::cout << "  [skip] Pro V2 (1-to-3) kit not connected.\n";
  }

  if (!proV1Scene.empty() && !proV1RightEye.empty()) {
    ++kitsTested;
    etcap::CameraBackendConfig s{}, r{};
    s.label = "Scene"; s.dshowAltName = proV1Scene; s.width = 1920; s.height = 1080; s.descriptorFps = 30; s.actualFps = 30;
    r.label = "Right Eye"; r.dshowAltName = proV1RightEye; r.width = 640; r.height = 480; r.descriptorFps = 24; r.actualFps = 240;
    okAll = runKitSmoke("pro-v1", {{s, 30.0}, {r, 240.0}}, false, seconds, outRoot / "pro_v1") && okAll;
  } else {
    std::cout << "  [skip] Pro V1 (2-USB right-eye) kit not connected.\n";
  }

  if (!liteScene.empty() && liteEyes.size() >= 2) {
    ++kitsTested;
    etcap::CameraBackendConfig s{}, l{}, r{};
    s.label = "Scene"; s.dshowAltName = liteScene; s.width = 1920; s.height = 1080; s.descriptorFps = 30; s.actualFps = 30;
    l.label = "Left Eye"; l.dshowAltName = liteEyes[0]; l.width = 320; l.height = 240; l.descriptorFps = 120; l.actualFps = 120;
    r.label = "Right Eye"; r.dshowAltName = liteEyes[1]; r.width = 320; r.height = 240; r.descriptorFps = 120; r.actualFps = 120;
    okAll = runKitSmoke("3usb-lite-120", {{s, 30.0}, {l, 120.0}, {r, 120.0}}, false, seconds, outRoot / "lite120") && okAll;

    l.width = 640; l.height = 480; l.descriptorFps = 30; l.actualFps = 30;
    r.width = 640; r.height = 480; r.descriptorFps = 30; r.actualFps = 30;
    okAll = runKitSmoke("3usb-lite-30", {{s, 30.0}, {l, 30.0}, {r, 30.0}}, false, 5, outRoot / "lite30") && okAll;
  } else {
    std::cout << "  [skip] 3-USB Lite kit not connected.\n";
  }

  if (kitsTested == 0) {
    std::cerr << "No complete eye-tracker kit detected!\n";
    okAll = false;
  }

  std::cout << "\n=== C++ NativeDirectShow Smoke Result: " << (okAll ? "PASSED" : "FAILED") << " ===\n";
  return okAll ? 0 : 1;
}
