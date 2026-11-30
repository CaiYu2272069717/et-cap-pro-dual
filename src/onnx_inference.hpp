#pragma once

#include <opencv2/core.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

class OnnxInferenceSession {
public:
  OnnxInferenceSession();
  ~OnnxInferenceSession();
  OnnxInferenceSession(OnnxInferenceSession &&) noexcept;
  OnnxInferenceSession &operator=(OnnxInferenceSession &&) noexcept;

  OnnxInferenceSession(const OnnxInferenceSession &) = delete;
  OnnxInferenceSession &operator=(const OnnxInferenceSession &) = delete;

  bool load(const std::filesystem::path &modelPath, std::string *error = nullptr, bool allowCpuFallback = false);
  bool run(const cv::Mat &nchwFloatInput, std::vector<cv::Mat> *outputs, std::string *error = nullptr);
  bool loaded() const noexcept;
  bool usingGpu() const noexcept;
  std::string backendName() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
