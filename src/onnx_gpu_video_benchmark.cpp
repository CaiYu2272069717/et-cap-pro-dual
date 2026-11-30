#include "onnx_inference.hpp"

#include <opencv2/core.hpp>
#include <opencv2/dnn.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/videoio.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <string>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

double elapsedMilliseconds(Clock::time_point start, Clock::time_point end) {
  return std::chrono::duration<double, std::milli>(end - start).count();
}

double average(const std::vector<double> &values) {
  if (values.empty()) {
    return 0.0;
  }
  return std::accumulate(values.begin(), values.end(), 0.0) / static_cast<double>(values.size());
}

double percentile(std::vector<double> values, double fraction) {
  if (values.empty()) {
    return 0.0;
  }
  std::sort(values.begin(), values.end());
  const size_t index = static_cast<size_t>(
      std::clamp(fraction, 0.0, 1.0) * static_cast<double>(values.size() - 1));
  return values[index];
}

struct FrameTiming {
  int index = 0;
  double decodeMs = 0.0;
  double preprocessMs = 0.0;
  double inferenceMs = 0.0;
  double pipelineMs = 0.0;
  double totalMs = 0.0;
};

void printMetric(const char *label, const std::vector<double> &values) {
  const double mean = average(values);
  std::cout << label << ": average=" << mean << " ms, p50=" << percentile(values, 0.50)
            << " ms, p95=" << percentile(values, 0.95) << " ms, fps=" << (mean > 0.0 ? 1000.0 / mean : 0.0)
            << '\n';
}

} // namespace

int main(int argc, char **argv) {
  if (argc < 3) {
    std::cerr << "Usage: onnx_gpu_video_benchmark.exe MODEL.onnx VIDEO.mjpeg [TIMINGS.csv] [MAX_FRAMES]\n";
    return 2;
  }

  const std::filesystem::path modelPath(argv[1]);
  const std::filesystem::path videoPath(argv[2]);
  const std::filesystem::path csvPath = argc > 3 ? std::filesystem::path(argv[3]) : std::filesystem::path{};
  int maxFrames = 0;
  if (argc > 4) {
    try {
      maxFrames = std::max(0, std::stoi(argv[4]));
    } catch (...) {
      std::cerr << "Invalid MAX_FRAMES value: " << argv[4] << '\n';
      return 2;
    }
  }

  OnnxInferenceSession session;
  std::string error;
  if (!session.load(modelPath, &error)) {
    std::cerr << error << '\n';
    return 1;
  }
  std::cout << "Backend: " << session.backendName() << '\n';
  if (!session.usingGpu()) {
    std::cerr << "GPU validation failed: the active backend is not DirectML.\n";
    return 1;
  }

  const int inputShape[] = {1, 3, 240, 320};
  cv::Mat warmupInput = cv::Mat::zeros(4, inputShape, CV_32F);
  std::vector<cv::Mat> outputs;
  for (int warmup = 0; warmup < 5; ++warmup) {
    if (!session.run(warmupInput, &outputs, &error)) {
      std::cerr << "GPU warmup failed: " << error << '\n';
      return 1;
    }
  }

  cv::VideoCapture capture(videoPath.string());
  if (!capture.isOpened()) {
    std::cerr << "Could not open video: " << videoPath.string() << '\n';
    return 1;
  }

  std::vector<FrameTiming> timings;
  cv::Mat bgrFrame;
  const auto benchmarkStart = Clock::now();
  while (maxFrames <= 0 || static_cast<int>(timings.size()) < maxFrames) {
    const auto frameStart = Clock::now();
    if (!capture.read(bgrFrame)) {
      break;
    }
    const auto decoded = Clock::now();
    if (bgrFrame.empty()) {
      continue;
    }

    cv::Mat rgbFrame;
    cv::cvtColor(bgrFrame, rgbFrame, cv::COLOR_BGR2RGB);
    cv::Mat resized;
    cv::resize(rgbFrame, resized, cv::Size(320, 240), 0.0, 0.0, cv::INTER_LINEAR);
    cv::Mat floatRgb;
    resized.convertTo(floatRgb, CV_32FC3, 1.0 / 255.0);
    cv::Mat input(4, inputShape, CV_32F);
    float *planeR = input.ptr<float>();
    float *planeG = planeR + 240 * 320;
    float *planeB = planeG + 240 * 320;
    constexpr float kMean[3] = {0.485f, 0.456f, 0.406f};
    constexpr float kInvStd[3] = {1.0f / 0.229f, 1.0f / 0.224f, 1.0f / 0.225f};
    for (int y = 0; y < 240; ++y) {
      const cv::Vec3f *row = floatRgb.ptr<cv::Vec3f>(y);
      const int rowOffset = y * 320;
      for (int x = 0; x < 320; ++x) {
        planeR[rowOffset + x] = (row[x][0] - kMean[0]) * kInvStd[0];
        planeG[rowOffset + x] = (row[x][1] - kMean[1]) * kInvStd[1];
        planeB[rowOffset + x] = (row[x][2] - kMean[2]) * kInvStd[2];
      }
    }
    const auto preprocessed = Clock::now();

    if (!session.run(input, &outputs, &error)) {
      std::cerr << "Frame " << timings.size() << " failed: " << error << '\n';
      return 1;
    }
    const auto inferred = Clock::now();

    FrameTiming timing;
    timing.index = static_cast<int>(timings.size());
    timing.decodeMs = elapsedMilliseconds(frameStart, decoded);
    timing.preprocessMs = elapsedMilliseconds(decoded, preprocessed);
    timing.inferenceMs = elapsedMilliseconds(preprocessed, inferred);
    timing.pipelineMs = elapsedMilliseconds(decoded, inferred);
    timing.totalMs = elapsedMilliseconds(frameStart, inferred);
    timings.push_back(timing);
    if (timings.size() % 1000 == 0) {
      std::cout << "Processed " << timings.size() << " frames...\n";
    }
  }
  const auto benchmarkEnd = Clock::now();
  capture.release();

  if (timings.empty()) {
    std::cerr << "No video frames were decoded.\n";
    return 1;
  }

  if (!csvPath.empty()) {
    if (!csvPath.parent_path().empty()) {
      std::filesystem::create_directories(csvPath.parent_path());
    }
    std::ofstream csv(csvPath);
    if (!csv) {
      std::cerr << "Could not create timing CSV: " << csvPath.string() << '\n';
      return 1;
    }
    csv << "frame,decode_ms,preprocess_ms,inference_ms,pipeline_ms,total_ms\n";
    csv << std::fixed << std::setprecision(4);
    for (const auto &timing : timings) {
      csv << timing.index << ',' << timing.decodeMs << ',' << timing.preprocessMs << ',' << timing.inferenceMs << ','
          << timing.pipelineMs << ',' << timing.totalMs << '\n';
    }
  }

  std::vector<double> decodeTimes;
  std::vector<double> preprocessTimes;
  std::vector<double> inferenceTimes;
  std::vector<double> pipelineTimes;
  std::vector<double> totalTimes;
  decodeTimes.reserve(timings.size());
  preprocessTimes.reserve(timings.size());
  inferenceTimes.reserve(timings.size());
  pipelineTimes.reserve(timings.size());
  totalTimes.reserve(timings.size());
  for (const auto &timing : timings) {
    decodeTimes.push_back(timing.decodeMs);
    preprocessTimes.push_back(timing.preprocessMs);
    inferenceTimes.push_back(timing.inferenceMs);
    pipelineTimes.push_back(timing.pipelineMs);
    totalTimes.push_back(timing.totalMs);
  }

  std::cout << std::fixed << std::setprecision(3);
  std::cout << "Frames: " << timings.size() << '\n';
  printMetric("Decode", decodeTimes);
  printMetric("Preprocess", preprocessTimes);
  printMetric("GPU inference", inferenceTimes);
  printMetric("Preprocess + GPU inference", pipelineTimes);
  printMetric("Decode + preprocess + GPU inference", totalTimes);
  const double wallMs = elapsedMilliseconds(benchmarkStart, benchmarkEnd);
  std::cout << "Wall time: " << wallMs << " ms, sustained throughput: "
            << (1000.0 * static_cast<double>(timings.size()) / wallMs) << " fps\n";
  if (!csvPath.empty()) {
    std::cout << "Per-frame CSV: " << csvPath.string() << '\n';
  }
  return 0;
}
