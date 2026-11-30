#include "camera_capture.h"
#include "camera_selection_policy.h"
#include "near_eye_preview_processor.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QString>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <limits>
#include <string>
#include <thread>
#include <vector>

namespace {

struct Options {
  std::filesystem::path output = "lite_eye_preview.png";
  int seconds = 6;
  etcap::EyeCameraRole role = etcap::EyeCameraRole::Left;
};

void printUsage(const char *executable) {
  std::cout << "Usage: " << executable
            << " [--output preview.png] [--seconds N] [--role left|right]\n";
}

bool parseOptions(int argc, char **argv, Options *options) {
  for (int index = 1; index < argc; ++index) {
    const std::string argument = argv[index];
    if (argument == "--help" || argument == "-h") {
      printUsage(argv[0]);
      return false;
    }
    if (argument == "--output" && index + 1 < argc) {
      options->output = std::filesystem::path(argv[++index]);
    } else if (argument == "--seconds" && index + 1 < argc) {
      options->seconds = std::stoi(argv[++index]);
    } else if (argument == "--role" && index + 1 < argc) {
      const std::string role = argv[++index];
      if (role == "left") {
        options->role = etcap::EyeCameraRole::Left;
      } else if (role == "right") {
        options->role = etcap::EyeCameraRole::Right;
      } else {
        std::cerr << "Unknown eye role: " << role << '\n';
        return false;
      }
    } else {
      std::cerr << "Unknown or incomplete argument: " << argument << '\n';
      return false;
    }
  }
  if (options->seconds < 3 || options->seconds > 60) {
    std::cerr << "--seconds must be between 3 and 60.\n";
    return false;
  }
  return true;
}

QJsonObject cameraJson(const etcap::CameraDeviceInfo &device) {
  return QJsonObject{{QStringLiteral("product"), QString::fromStdString(device.product)},
                     {QStringLiteral("serial"), QString::fromStdString(device.serial)},
                     {QStringLiteral("vid"), QStringLiteral("%1").arg(device.vid, 4, 16, QLatin1Char('0')).toUpper()},
                     {QStringLiteral("pid"), QStringLiteral("%1").arg(device.pid, 4, 16, QLatin1Char('0')).toUpper()},
                     {QStringLiteral("bus"), device.bus},
                     {QStringLiteral("address"), device.address}};
}

void printJson(const QJsonObject &object) {
  std::cout << QJsonDocument(object).toJson(QJsonDocument::Compact).constData() << '\n';
}

std::uint64_t sequenceDelta(std::uint32_t first, std::uint32_t last) {
  return last >= first ? static_cast<std::uint64_t>(last - first)
                       : (std::uint64_t{1} << 32U) + last - first;
}

} // namespace

int main(int argc, char **argv) {
  QCoreApplication application(argc, argv);
  Options options;
  if (!parseOptions(argc, argv, &options)) {
    return argc > 1 && (std::string(argv[1]) == "--help" || std::string(argv[1]) == "-h") ? 0 : 2;
  }

  const auto devices = etcap::enumerateCameraDevices();
  std::vector<etcap::CameraDeviceInfo> eyeDevices;
  std::copy_if(devices.begin(), devices.end(), std::back_inserter(eyeDevices), [](const auto &candidate) {
    return candidate.vid == 0x0C45 && candidate.pid == 0x6366 &&
           candidate.product == "USB 2.0 Camera";
  });
  const std::size_t deviceIndex = static_cast<std::size_t>(etcap::automaticEyeCameraMatchIndex(
      options.role == etcap::EyeCameraRole::Right,
      etcap::kLiteDefaultEyeChannelsSwapped));
  if (deviceIndex >= eyeDevices.size()) {
    printJson(QJsonObject{{QStringLiteral("ok"), false},
                          {QStringLiteral("error"),
                           QStringLiteral("Lite eye camera ID %1 was not found.").arg(deviceIndex)}});
    return 3;
  }
  const auto &device = eyeDevices[deviceIndex];

  CameraSpec spec = options.role == etcap::EyeCameraRole::Left ? leftEyeCameraSpec()
                                                               : rightEyeCameraSpec();
  spec.bus = device.bus;
  spec.address = device.address;
  spec.serial = device.serial;
  spec.matchIndex = 0;

  etcap::NearEyePreviewProcessor processor;
  QString processorError;
  if (!processor.start(options.role, &processorError)) {
    printJson(QJsonObject{{QStringLiteral("ok"), false},
                          {QStringLiteral("device"), cameraJson(device)},
                          {QStringLiteral("error"), processorError}});
    return 4;
  }

  CameraCapture capture(spec);
  capture.start();
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(options.seconds);
  std::uint32_t lastSubmitted = std::numeric_limits<std::uint32_t>::max();
  std::uint32_t firstSequence = 0;
  std::uint32_t lastSequence = 0;
  double firstFrameSeconds = 0.0;
  double lastFrameSeconds = 0.0;
  int uniqueFrames = 0;
  Snapshot lastSnapshot;

  while (std::chrono::steady_clock::now() < deadline) {
    const Snapshot snapshot = capture.snapshot();
    if (snapshot.hasFrame && snapshot.sequence != lastSubmitted) {
      if (uniqueFrames == 0) {
        firstSequence = snapshot.sequence;
        firstFrameSeconds = snapshot.steadySeconds;
      }
      lastSequence = snapshot.sequence;
      lastFrameSeconds = snapshot.steadySeconds;
      lastSnapshot = snapshot;
      ++uniqueFrames;
      lastSubmitted = snapshot.sequence;
      processor.submit(etcap::NearEyePreviewFrame{snapshot.jpeg,
                                                  snapshot.sequence,
                                                  snapshot.steadySeconds,
                                                  snapshot.captureSeconds,
                                                  snapshot.hasCaptureTime,
                                                  static_cast<int>(snapshot.width),
                                                  static_cast<int>(snapshot.height),
                                                  true});
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(4));
  }
  capture.stop();

  etcap::NearEyePreviewResult result;
  const auto processingDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  do {
    result = processor.result();
    if (result.frame.hasFrame && result.frame.sequence == lastSubmitted &&
        !result.orientedFrame.isNull()) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  } while (std::chrono::steady_clock::now() < processingDeadline);
  const QString yoloBackend = processor.backendName();
  processor.stop();

  if (uniqueFrames < 2 || !lastSnapshot.hasFrame) {
    printJson(QJsonObject{{QStringLiteral("ok"), false},
                          {QStringLiteral("device"), cameraJson(device)},
                          {QStringLiteral("error"), QString::fromStdString(lastSnapshot.error.empty()
                                                                              ? "No Lite eye frames were captured."
                                                                              : lastSnapshot.error)}});
    return 5;
  }

  const double elapsed = lastFrameSeconds - firstFrameSeconds;
  const double measuredFps = elapsed > 0.0
                                 ? static_cast<double>(sequenceDelta(firstSequence, lastSequence)) / elapsed
                                 : 0.0;
  const bool rawProfileValid = lastSnapshot.width == 640 && lastSnapshot.height == 480;
  const bool fpsValid = std::isfinite(measuredFps) && measuredFps >= 27.0 && measuredFps <= 33.0;
  const bool transformedFrameValid = result.frame.hasFrame && !result.orientedFrame.isNull() &&
                                     result.orientedFrame.width() == 480 &&
                                     result.orientedFrame.height() == 360;
  const bool inferenceBackendValid =
      yoloBackend.contains(QStringLiteral("DirectML"), Qt::CaseInsensitive) ||
      yoloBackend.contains(QStringLiteral("OpenCV DNN CPU"), Qt::CaseInsensitive);

  const std::filesystem::path output = std::filesystem::absolute(options.output);
  std::error_code directoryError;
  if (!output.parent_path().empty()) {
    std::filesystem::create_directories(output.parent_path(), directoryError);
  }
  const bool imageSaved = !directoryError && transformedFrameValid &&
                          result.orientedFrame.save(QString::fromStdWString(output.wstring()), "PNG");
  const bool ok = rawProfileValid && fpsValid && transformedFrameValid &&
                  inferenceBackendValid && imageSaved;

  printJson(QJsonObject{
      {QStringLiteral("ok"), ok},
      {QStringLiteral("device"), cameraJson(device)},
      {QStringLiteral("requested_profile"), QStringLiteral("MJPEG 640x480 @ 30 fps")},
      {QStringLiteral("yolo_backend"), yoloBackend},
      {QStringLiteral("captured_frames"), uniqueFrames},
      {QStringLiteral("measured_fps"), measuredFps},
      {QStringLiteral("raw_width"), static_cast<int>(lastSnapshot.width)},
      {QStringLiteral("raw_height"), static_cast<int>(lastSnapshot.height)},
      {QStringLiteral("output_width"), result.orientedFrame.width()},
      {QStringLiteral("output_height"), result.orientedFrame.height()},
      {QStringLiteral("pupil_detected"), result.pupilDetected},
      {QStringLiteral("processor_status"), result.error},
      {QStringLiteral("output"), QDir::toNativeSeparators(QString::fromStdWString(output.wstring()))}});
  return ok ? 0 : 6;
}
