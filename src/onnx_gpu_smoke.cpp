#include "onnx_inference.hpp"

#include <opencv2/core.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <string>
#include <vector>

int main(int argc, char **argv) {
  bool allowCpu = false;
  for (int i = 1; i < argc; ++i) {
    if (std::string(argv[i]) == "--allow-cpu") {
      allowCpu = true;
    }
  }
  const std::filesystem::path model =
      (argc > 1 && std::string(argv[1]) != "--allow-cpu")
          ? std::filesystem::path(argv[1])
          : std::filesystem::path("assets/xdc_pro_lraspp.onnx");
  int iterations = 20;
  if (argc > 2 && std::string(argv[2]) != "--allow-cpu") {
    try {
      iterations = std::clamp(std::stoi(argv[2]), 1, 1000);
    } catch (...) {
      std::cerr << "Invalid iteration count: " << argv[2] << '\n';
      return 2;
    }
  }

  OnnxInferenceSession session;
  std::string error;
  if (!session.load(model, &error)) {
    std::cerr << error << '\n';
    return 1;
  }
  std::cout << "Backend: " << session.backendName() << '\n';
  if (!session.usingGpu() && !allowCpu) {
    std::cerr << "GPU validation failed: the active backend is not DirectML.\n";
    return 1;
  }

  const int shape[] = {1, 3, 240, 320};
  cv::Mat input = cv::Mat::zeros(4, shape, CV_32F);
  std::vector<cv::Mat> outputs;
  for (int warmup = 0; warmup < 3; ++warmup) {
    if (!session.run(input, &outputs, &error)) {
      std::cerr << error << '\n';
      return 1;
    }
  }

  std::vector<double> elapsedMilliseconds;
  elapsedMilliseconds.reserve(static_cast<size_t>(iterations));
  for (int iteration = 0; iteration < iterations; ++iteration) {
    const auto start = std::chrono::steady_clock::now();
    if (!session.run(input, &outputs, &error)) {
      std::cerr << error << '\n';
      return 1;
    }
    const auto end = std::chrono::steady_clock::now();
    elapsedMilliseconds.push_back(std::chrono::duration<double, std::milli>(end - start).count());
  }

  std::cout << "Outputs:";
  for (const auto &output : outputs) {
    std::cout << " [";
    for (int axis = 0; axis < output.dims; ++axis) {
      if (axis != 0) {
        std::cout << ',';
      }
      std::cout << output.size[axis];
    }
    std::cout << ']';
  }
  std::cout << '\n';

  std::sort(elapsedMilliseconds.begin(), elapsedMilliseconds.end());
  const double average = std::accumulate(elapsedMilliseconds.begin(), elapsedMilliseconds.end(), 0.0) /
                         static_cast<double>(elapsedMilliseconds.size());
  const double median = elapsedMilliseconds[elapsedMilliseconds.size() / 2];
  std::cout << std::fixed << std::setprecision(2) << "Iterations: " << iterations << ", average: " << average
            << " ms, median: " << median << " ms\n";
  return 0;
}
