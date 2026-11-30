#include <libuvc/libuvc.h>

#include "uvc_camera_profiles.hpp"

#include <atomic>
#include <chrono>
#include <ctime>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr int kDetachKernelDriver = 0;
constexpr float kDefaultBandwidthFactor = 2.0f;

struct CameraSpec {
  std::string label;
  std::string product;
  int vid = 0;
  int pid = 0;
  int descriptor_fps = 0;
  int actual_fps = 0;
  int width = 0;
  int height = 0;
  bool override_interval = false;
  float bandwidth_factor = kDefaultBandwidthFactor;
  etcap::CameraModel model = etcap::CameraModel::Unknown;
};

struct FrameStats {
  std::atomic<int> frames{0};
  std::atomic<uint32_t> first_sequence{0};
  std::atomic<uint32_t> last_sequence{0};
  std::atomic<uint32_t> last_width{0};
  std::atomic<uint32_t> last_height{0};
  std::atomic<size_t> last_bytes{0};
  std::atomic<bool> has_first_sequence{false};
  bool record_enabled = false;
  bool record_write_failed = false;
  std::ofstream mjpeg;
  std::ofstream csv;
  std::filesystem::path mjpeg_path;
  std::filesystem::path csv_path;
  uint64_t record_frame_index = 0;
  uint64_t recorded_bytes = 0;
  double last_record_callback_seconds = 0.0;
  double last_record_capture_seconds = 0.0;
  uint32_t last_record_sequence = 0;
  bool has_last_record_frame = false;
};

struct DeviceMatch {
  uvc_device_t *dev = nullptr;
  std::string product;
  std::string manufacturer;
  std::string serial;
  uint16_t vid = 0;
  uint16_t pid = 0;
  uint8_t bus = 0;
  uint8_t address = 0;
  etcap::UvcCapabilities capabilities;
  etcap::CameraModel model = etcap::CameraModel::Unknown;
};

struct OpenedDevice {
  uvc_device_handle_t *handle = nullptr;
  int subdevice = -1;
};

std::string safe(const char *value) {
  return value ? value : "";
}

std::string hex_id(uint16_t value) {
  std::ostringstream out;
  out << "0x" << std::hex << std::setw(4) << std::setfill('0') << value;
  return out.str();
}

void print_error(const std::string &step, uvc_error_t ret) {
  std::cerr << "[ERR] " << step << ": " << uvc_strerror(ret) << " (" << ret << ")\n";
}

void print_ctrl(const std::string &prefix, const uvc_stream_ctrl_t &ctrl) {
  std::cout << prefix << " bInterfaceNumber=" << static_cast<int>(ctrl.bInterfaceNumber)
            << " bFormatIndex=" << static_cast<int>(ctrl.bFormatIndex)
            << " bFrameIndex=" << static_cast<int>(ctrl.bFrameIndex)
            << " dwFrameInterval=" << ctrl.dwFrameInterval
            << " fps~" << (ctrl.dwFrameInterval ? (10000000 / ctrl.dwFrameInterval) : 0)
            << " dwMaxVideoFrameSize=" << ctrl.dwMaxVideoFrameSize
            << " dwMaxPayloadTransferSize=" << ctrl.dwMaxPayloadTransferSize << "\n";
}

std::string format_name(const uvc_format_desc_t *format) {
  if (!format) {
    return "UNKNOWN";
  }
  switch (format->bDescriptorSubtype) {
  case UVC_VS_FORMAT_MJPEG:
    return "MJPG";
  case UVC_VS_FORMAT_UNCOMPRESSED: {
    char fourcc[5] = {static_cast<char>(format->fourccFormat[0]), static_cast<char>(format->fourccFormat[1]),
                      static_cast<char>(format->fourccFormat[2]), static_cast<char>(format->fourccFormat[3]), 0};
    return std::string(fourcc);
  }
  default:
    return "subtype-" + std::to_string(static_cast<int>(format->bDescriptorSubtype));
  }
}

int interval_to_fps(uint32_t interval) {
  return interval ? static_cast<int>((10000000u + interval / 2u) / interval) : 0;
}

double steady_seconds() {
  using clock = std::chrono::steady_clock;
  return std::chrono::duration<double>(clock::now().time_since_epoch()).count();
}

double timeval_to_seconds(const timeval &value) {
  return static_cast<double>(value.tv_sec) + static_cast<double>(value.tv_usec) / 1000000.0;
}

void frame_cb(uvc_frame_t *frame, void *user_ptr) {
  auto *stats = static_cast<FrameStats *>(user_ptr);
  const double callback_seconds = steady_seconds();
  const double capture_seconds = timeval_to_seconds(frame->capture_time);
  bool expected = false;
  if (stats->has_first_sequence.compare_exchange_strong(expected, true, std::memory_order_relaxed)) {
    stats->first_sequence.store(frame->sequence, std::memory_order_relaxed);
  }
  stats->frames.fetch_add(1, std::memory_order_relaxed);
  stats->last_sequence.store(frame->sequence, std::memory_order_relaxed);
  stats->last_width.store(frame->width, std::memory_order_relaxed);
  stats->last_height.store(frame->height, std::memory_order_relaxed);
  stats->last_bytes.store(frame->data_bytes, std::memory_order_relaxed);

  if (stats->record_enabled) {
    if (stats->mjpeg.is_open() && frame->data != nullptr && frame->data_bytes > 0) {
      stats->mjpeg.write(static_cast<const char *>(frame->data), static_cast<std::streamsize>(frame->data_bytes));
      stats->recorded_bytes += frame->data_bytes;
    }
    if (stats->csv.is_open()) {
      const uint64_t sequence_delta =
          stats->has_last_record_frame
              ? (frame->sequence >= stats->last_record_sequence
                     ? static_cast<uint64_t>(frame->sequence - stats->last_record_sequence)
                     : (uint64_t{1} << 32) + frame->sequence - stats->last_record_sequence)
              : 0;
      const double callback_delta_ms = stats->has_last_record_frame
                                           ? (callback_seconds - stats->last_record_callback_seconds) * 1000.0
                                           : 0.0;
      const double capture_delta_ms = stats->has_last_record_frame && capture_seconds > 0.0 &&
                                              stats->last_record_capture_seconds > 0.0
                                          ? (capture_seconds - stats->last_record_capture_seconds) * 1000.0
                                          : 0.0;
      stats->csv << stats->record_frame_index++ << ',' << std::fixed << std::setprecision(6) << callback_seconds
                 << ',' << static_cast<double>(std::time(nullptr)) << ','
                 << (capture_seconds > 0.0 ? capture_seconds : 0.0) << ',' << frame->sequence << ','
                 << sequence_delta << ',' << callback_delta_ms << ',' << capture_delta_ms << ',' << frame->width
                 << ',' << frame->height << ',' << frame->data_bytes << '\n';
      stats->last_record_callback_seconds = callback_seconds;
      stats->last_record_capture_seconds = capture_seconds > 0.0 ? capture_seconds : 0.0;
      stats->last_record_sequence = frame->sequence;
      stats->has_last_record_frame = true;
    }
    if (!stats->mjpeg.good() || !stats->csv.good()) {
      stats->record_write_failed = true;
    }
  }
}

OpenedDevice open_enumerated_subdevice(uvc_device_t *dev, int subdevice) {
  OpenedDevice opened;
  if (dev == nullptr || subdevice < 0) {
    std::cerr << "[ERR] no enumerated UVC subdevice is available\n";
    return opened;
  }
  uvc_device_handle_t *devh = nullptr;
  uvc_error_t ret = uvc_open_subdevice(dev, &devh, kDetachKernelDriver, subdevice);
  std::cout << "uvc_open_subdevice(" << subdevice << ") => " << ret;
  if (ret != UVC_SUCCESS) {
    std::cout << " (" << uvc_strerror(ret) << ")";
  }
  std::cout << "\n";
  if (ret == UVC_SUCCESS) {
    opened.handle = devh;
    opened.subdevice = subdevice;
  }
  return opened;
}

std::vector<DeviceMatch> enumerate_devices(uvc_context_t *ctx, bool print) {
  std::vector<DeviceMatch> devices;
  uvc_device_t **list = nullptr;
  uvc_error_t ret = uvc_get_device_list(ctx, &list);
  if (ret != UVC_SUCCESS) {
    print_error("uvc_get_device_list", ret);
    return devices;
  }

  if (print) {
    std::cout << "UVC devices:\n";
  }

  for (int i = 0; list[i] != nullptr; ++i) {
    uvc_device_descriptor_t *desc = nullptr;
    ret = uvc_get_device_descriptor(list[i], &desc);
    if (ret != UVC_SUCCESS) {
      print_error("uvc_get_device_descriptor", ret);
      continue;
    }

    DeviceMatch match;
    match.dev = list[i];
    match.product = safe(desc->product);
    match.manufacturer = safe(desc->manufacturer);
    match.serial = safe(desc->serialNumber);
    match.vid = desc->idVendor;
    match.pid = desc->idProduct;
    match.bus = uvc_get_bus_number(list[i]);
    match.address = uvc_get_device_address(list[i]);
    match.capabilities = etcap::probeUvcCapabilities(list[i]);
    match.model = etcap::classifyCamera(match.capabilities);
    uvc_ref_device(match.dev);
    devices.push_back(match);

    if (print) {
      std::cout << "  [" << i << "] product=\"" << match.product << "\""
                << " manufacturer=\"" << match.manufacturer << "\""
                << " serial=\"" << match.serial << "\""
                << " vid=" << match.vid << " (" << hex_id(match.vid) << ")"
                << " pid=" << match.pid << " (" << hex_id(match.pid) << ")"
                << " bus=" << static_cast<int>(match.bus)
                << " address=" << static_cast<int>(match.address)
                << " subdevice=" << match.capabilities.subdevice
                << " model=" << etcap::cameraModelName(match.model)
                << " pupil_model=\"" << etcap::pupilDetectorModelFileName(match.model) << "\""
                << " distortion_calibration=\"" << etcap::distortionCalibrationFileName(match.model) << "\""
                << " mjpg_modes=\"" << etcap::cameraCapabilitySummary(match.capabilities) << "\"\n";
    }

    uvc_free_device_descriptor(desc);
  }

  uvc_free_device_list(list, 1);
  return devices;
}

void release_devices(std::vector<DeviceMatch> &devices) {
  for (auto &device : devices) {
    if (device.dev) {
      uvc_unref_device(device.dev);
      device.dev = nullptr;
    }
  }
}

DeviceMatch *find_device(std::vector<DeviceMatch> &devices, const CameraSpec &spec) {
  for (auto &device : devices) {
    if (device.model == spec.model) {
      return &device;
    }
  }
  return nullptr;
}

void print_formats(const DeviceMatch &device) {
  std::cout << "\n== formats: " << device.product << " " << hex_id(device.vid) << ":" << hex_id(device.pid)
            << " ==\n";
  OpenedDevice opened = open_enumerated_subdevice(device.dev, device.capabilities.subdevice);
  if (!opened.handle) {
    std::cerr << "[ERR] no usable UVC subdevice opened\n";
    return;
  }

  std::cout << "using subdevice=" << opened.subdevice << "\n";
  const uvc_format_desc_t *format = uvc_get_format_descs(opened.handle);
  for (; format; format = format->next) {
    std::cout << "  format_index=" << static_cast<int>(format->bFormatIndex)
              << " format=" << format_name(format)
              << " frames=" << static_cast<int>(format->bNumFrameDescriptors) << "\n";
    for (const uvc_frame_desc_t *frame = format->frame_descs; frame; frame = frame->next) {
      std::cout << "    frame_index=" << static_cast<int>(frame->bFrameIndex) << " " << frame->wWidth << "x"
                << frame->wHeight << " default_fps=" << interval_to_fps(frame->dwDefaultFrameInterval)
                << " max_frame_bytes=" << frame->dwMaxVideoFrameBufferSize << " intervals=";
      if (frame->intervals) {
        bool first = true;
        for (const uint32_t *interval = frame->intervals; *interval; ++interval) {
          if (!first) {
            std::cout << '/';
          }
          first = false;
          std::cout << interval_to_fps(*interval);
        }
      } else {
        std::cout << interval_to_fps(frame->dwMinFrameInterval) << ".."
                  << interval_to_fps(frame->dwMaxFrameInterval);
      }
      std::cout << "\n";
    }
  }

  uvc_close(opened.handle);
}

std::string recording_stem(const CameraSpec &spec) {
  switch (spec.model) {
  case etcap::CameraModel::Scene:
    return "Scene";
  case etcap::CameraModel::LiteEye30:
    return "Lite Eye";
  case etcap::CameraModel::ProEye240:
    return "Pro Eye";
  default:
    return "Camera";
  }
}

bool start_recording(FrameStats &stats, const CameraSpec &spec, const std::filesystem::path &record_dir) {
  if (record_dir.empty()) {
    return true;
  }

  std::error_code ec;
  std::filesystem::create_directories(record_dir, ec);
  if (ec) {
    std::cerr << "[ERR] create record directory: " << ec.message() << "\n";
    return false;
  }

  const std::string stem = recording_stem(spec);
  stats.mjpeg_path = record_dir / (stem + ".mjpeg");
  stats.csv_path = record_dir / (stem + "_timestamps.csv");
  if (std::filesystem::exists(stats.mjpeg_path) || std::filesystem::exists(stats.csv_path)) {
    std::cerr << "[ERR] recording output already exists; choose a new --record-dir\n";
    return false;
  }
  stats.mjpeg.open(stats.mjpeg_path, std::ios::binary);
  stats.csv.open(stats.csv_path);
  if (!stats.mjpeg.is_open() || !stats.csv.is_open()) {
    std::cerr << "[ERR] could not open recording output files in " << record_dir.string() << "\n";
    return false;
  }

  stats.csv << "frame_index,callback_steady_seconds,wall_time_seconds,uvc_capture_time_seconds,sequence,sequence_delta,"
               "callback_dt_ms,capture_dt_ms,width,height,bytes\n";
  stats.record_enabled = true;
  std::cout << "recording_mjpeg=\"" << stats.mjpeg_path.string() << "\"\n"
            << "recording_timestamps=\"" << stats.csv_path.string() << "\"\n";
  return true;
}

bool run_camera(const CameraSpec &spec, const DeviceMatch &device, int seconds,
                const std::filesystem::path &record_dir) {
  std::cout << "\n== " << spec.label << " ==\n";
  OpenedDevice opened = open_enumerated_subdevice(device.dev, device.capabilities.subdevice);
  if (!opened.handle) {
    std::cerr << "[ERR] no usable UVC subdevice opened\n";
    return false;
  }
  uvc_device_handle_t *devh = opened.handle;
  std::cout << "using subdevice=" << opened.subdevice << "\n";

  uvc_stream_ctrl_t ctrl{};
  uvc_error_t ret = uvc_get_stream_ctrl_format_size(
      devh, &ctrl, UVC_FRAME_FORMAT_MJPEG, spec.width, spec.height, spec.descriptor_fps, kDetachKernelDriver);
  std::cout << "uvc_get_stream_ctrl_format_size => " << ret << "\n";
  if (ret != UVC_SUCCESS) {
    print_error("uvc_get_stream_ctrl_format_size", ret);
    uvc_close(devh);
    return false;
  }

  print_ctrl("ctrl after descriptor probe:", ctrl);

  if (spec.override_interval) {
    uint32_t override_interval = 10000000u / static_cast<uint32_t>(spec.actual_fps);
    std::cout << "overriding dwFrameInterval " << ctrl.dwFrameInterval << " -> " << override_interval
              << " (" << spec.actual_fps << " fps)\n";
    ctrl.dwFrameInterval = override_interval;
    ret = uvc_probe_stream_ctrl(devh, &ctrl, kDetachKernelDriver);
    std::cout << "uvc_probe_stream_ctrl after override => " << ret << "\n";
    print_ctrl("ctrl after override probe:", ctrl);
    if (ret != UVC_SUCCESS) {
      print_error("uvc_probe_stream_ctrl", ret);
      uvc_close(devh);
      return false;
    }
  }

  uvc_stream_handle_t *stream = nullptr;
  ret = uvc_stream_open_ctrl(devh, &stream, &ctrl, kDetachKernelDriver);
  std::cout << "uvc_stream_open_ctrl => " << ret << "\n";
  if (ret != UVC_SUCCESS) {
    print_error("uvc_stream_open_ctrl", ret);
    uvc_close(devh);
    return false;
  }

  FrameStats stats;
  if (!start_recording(stats, spec, record_dir)) {
    uvc_stream_close(stream);
    uvc_close(devh);
    return false;
  }
  auto start = std::chrono::steady_clock::now();
  ret = uvc_stream_start(stream, frame_cb, &stats, spec.bandwidth_factor, 0);
  std::cout << "uvc_stream_start => " << ret << "\n";
  if (ret != UVC_SUCCESS) {
    print_error("uvc_stream_start", ret);
    uvc_stream_close(stream);
    uvc_close(devh);
    return false;
  }

  std::this_thread::sleep_for(std::chrono::seconds(seconds));
  auto end = std::chrono::steady_clock::now();

  uvc_stream_stop(stream);
  uvc_stream_close(stream);
  uvc_close(devh);

  if (stats.mjpeg.is_open()) {
    stats.mjpeg.close();
  }
  if (stats.csv.is_open()) {
    stats.csv.close();
  }

  double elapsed = std::chrono::duration<double>(end - start).count();
  int frames = stats.frames.load(std::memory_order_relaxed);
  uint32_t first_sequence = stats.first_sequence.load(std::memory_order_relaxed);
  uint32_t last_sequence = stats.last_sequence.load(std::memory_order_relaxed);
  uint64_t sequence_advance =
      last_sequence >= first_sequence ? static_cast<uint64_t>(last_sequence - first_sequence)
                                      : (uint64_t{1} << 32) + last_sequence - first_sequence;
  double fps = elapsed > 0.0 ? frames / elapsed : 0.0;
  double sequence_fps = elapsed > 0.0 ? sequence_advance / elapsed : 0.0;
  double delivered_ratio = sequence_advance > 0 ? static_cast<double>(frames > 0 ? frames - 1 : 0) / sequence_advance : 1.0;
  std::cout << "frames=" << frames
            << " elapsed=" << elapsed
            << " fps=" << fps
            << " first_sequence=" << first_sequence
            << " last_sequence=" << last_sequence
            << " sequence_advance=" << sequence_advance
            << " sequence_fps=" << sequence_fps
            << " delivered_ratio=" << delivered_ratio
            << " last_width=" << stats.last_width.load(std::memory_order_relaxed)
            << " last_height=" << stats.last_height.load(std::memory_order_relaxed)
            << " last_data_bytes=" << stats.last_bytes.load(std::memory_order_relaxed) << "\n";

  bool recording_ok = true;
  if (stats.record_enabled) {
    std::error_code size_ec;
    const uint64_t file_bytes = std::filesystem::file_size(stats.mjpeg_path, size_ec);
    recording_ok = !stats.record_write_failed && !size_ec && stats.record_frame_index == static_cast<uint64_t>(frames) &&
                   file_bytes == stats.recorded_bytes;
    std::cout << "recorded_frames=" << stats.record_frame_index << " recorded_bytes=" << stats.recorded_bytes
              << " mjpeg_file_bytes=" << (size_ec ? 0 : file_bytes)
              << " write_integrity=" << (recording_ok ? "ok" : "failed") << "\n";
  }

  return frames > 0 && recording_ok;
}

void print_usage(const char *exe) {
  std::cout << "Usage: " << exe
            << " [--list] [--formats] [--scene] [--eye] [--eye-lite] [--eye-pro] [--dual] [--all] [--seconds N]"
               " [--record-dir PATH]\n"
            << "Default: --all --seconds 5\n";
}

} // namespace

int main(int argc, char **argv) {
  bool do_list = false;
  bool do_formats = false;
  bool do_scene = false;
  bool do_eye_640 = false;
  bool do_dual = false;
  bool force_lite_eye = false;
  bool force_pro_eye = false;
  int seconds = 5;
  std::filesystem::path record_dir;

  if (argc == 1) {
    do_list = do_scene = do_eye_640 = do_dual = true;
  }

  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "--help" || arg == "-h") {
      print_usage(argv[0]);
      return 0;
    }
    if (arg == "--list") {
      do_list = true;
    } else if (arg == "--formats") {
      do_formats = true;
    } else if (arg == "--scene") {
      do_scene = true;
    } else if (arg == "--eye" || arg == "--eye-640" || arg == "--eye-override") {
      do_eye_640 = true;
    } else if (arg == "--eye-lite") {
      do_eye_640 = true;
      force_lite_eye = true;
    } else if (arg == "--eye-pro") {
      do_eye_640 = true;
      force_pro_eye = true;
    } else if (arg == "--dual") {
      do_dual = true;
    } else if (arg == "--all") {
      do_list = do_scene = do_eye_640 = do_dual = true;
    } else if (arg == "--seconds" && i + 1 < argc) {
      seconds = std::stoi(argv[++i]);
    } else if (arg == "--record-dir" && i + 1 < argc) {
      record_dir = std::filesystem::path(argv[++i]);
    } else {
      std::cerr << "Unknown argument: " << arg << "\n";
      print_usage(argv[0]);
      return 2;
    }
  }

  const etcap::CameraStreamProfile scene_profile = etcap::streamProfileForCamera(etcap::CameraModel::Scene);
  CameraSpec scene{"scene 1920x1080@30 MJPG", "", 0, 0, scene_profile.descriptorFps, scene_profile.actualFps,
                   scene_profile.width, scene_profile.height, scene_profile.overrideInterval, 2.0f,
                   etcap::CameraModel::Scene};
  if (force_lite_eye && force_pro_eye) {
    std::cerr << "Choose only one of --eye-lite and --eye-pro.\n";
    return 2;
  }
  const etcap::CameraStreamProfile lite_profile = etcap::streamProfileForCamera(etcap::CameraModel::LiteEye30);
  CameraSpec lite_eye{"eye Lite 640x480@30 MJPG (detected by 320x240@120)", "", 0, 0,
                      lite_profile.descriptorFps, lite_profile.actualFps, lite_profile.width, lite_profile.height,
                      lite_profile.overrideInterval, 2.0f, etcap::CameraModel::LiteEye30};
  // Pro must first probe its advertised 24 fps descriptor, then override dwFrameInterval for actual 240 fps.
  const etcap::CameraStreamProfile pro_profile = etcap::streamProfileForCamera(etcap::CameraModel::ProEye240);
  CameraSpec pro_eye{"eye Pro 640x480 descriptor 24 -> actual 240 MJPG", "", 0, 0, pro_profile.descriptorFps,
                     pro_profile.actualFps, pro_profile.width, pro_profile.height, pro_profile.overrideInterval, 2.0f,
                     etcap::CameraModel::ProEye240};

  uvc_context_t *ctx = nullptr;
  uvc_error_t ret = uvc_init(&ctx, nullptr);
  if (ret != UVC_SUCCESS) {
    print_error("uvc_init", ret);
    return 1;
  }

  auto devices = enumerate_devices(ctx, do_list);
  bool ok = true;

  auto *scene_device = find_device(devices, scene);
  auto *lite_eye_device = find_device(devices, lite_eye);
  auto *pro_eye_device = find_device(devices, pro_eye);
  CameraSpec *eye_640 = nullptr;
  DeviceMatch *eye_device = nullptr;
  if (!force_pro_eye && lite_eye_device) {
    eye_640 = &lite_eye;
    eye_device = lite_eye_device;
  } else if (!force_lite_eye && pro_eye_device) {
    eye_640 = &pro_eye;
    eye_device = pro_eye_device;
  }

  if (do_formats) {
    for (const auto &device : devices) {
      print_formats(device);
    }
  }

  if ((do_scene || do_dual) && !scene_device) {
    std::cerr << "[ERR] scene camera not found: requires enumerated 1920x1080 MJPG @ 30\n";
    ok = false;
  }
  if ((do_eye_640 || do_dual) && !eye_device) {
    std::cerr << "[ERR] supported eye camera not found"
              << (force_lite_eye ? " (Lite requested)" : (force_pro_eye ? " (Pro requested)" : "")) << "\n";
    ok = false;
  }

  if (ok && do_scene) {
    ok = run_camera(scene, *scene_device, seconds, record_dir) && ok;
  }
  if (ok && do_eye_640) {
    ok = run_camera(*eye_640, *eye_device, seconds, record_dir) && ok;
  }
  if (ok && do_dual) {
    std::cout << "\n== dual stream ==\n";
    bool scene_ok = false;
    bool eye_ok = false;
    std::thread scene_thread([&] { scene_ok = run_camera(scene, *scene_device, seconds, record_dir); });
    std::thread eye_thread([&] { eye_ok = run_camera(*eye_640, *eye_device, seconds, record_dir); });
    scene_thread.join();
    eye_thread.join();
    ok = scene_ok && eye_ok && ok;
  }

  release_devices(devices);
  uvc_exit(ctx);
  return ok ? 0 : 1;
}
