#include "onnx_inference.hpp"

#include <opencv2/dnn.hpp>

#ifdef ETCAP_HAS_DIRECTML
#include <dml_provider_factory.h>
#include <onnxruntime_cxx_api.h>
#endif

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <sstream>
#include <utility>

namespace {

bool equalsIgnoreCase(const char *value, const char *expected) {
  if (value == nullptr || expected == nullptr) {
    return false;
  }
  while (*value != '\0' && *expected != '\0') {
    if (std::tolower(static_cast<unsigned char>(*value)) !=
        std::tolower(static_cast<unsigned char>(*expected))) {
      return false;
    }
    ++value;
    ++expected;
  }
  return *value == '\0' && *expected == '\0';
}

std::string requestedBackend() {
#ifdef _WIN32
  char *value = nullptr;
  size_t length = 0;
  if (_dupenv_s(&value, &length, "ETCAP_ONNX_BACKEND") != 0 || value == nullptr) {
    return {};
  }
  std::string result(value);
  std::free(value);
  return result;
#else
  const char *value = std::getenv("ETCAP_ONNX_BACKEND");
  return value == nullptr ? std::string{} : std::string(value);
#endif
}

#ifdef ETCAP_HAS_DIRECTML
Ort::Env &ortEnvironment() {
  static Ort::Env environment(ORT_LOGGING_LEVEL_WARNING, "etcap-directml");
  return environment;
}
#endif

} // namespace

struct OnnxInferenceSession::Impl {
  enum class Backend {
    None,
    DirectML,
    OrtCpu,
    OpenCvCpu
  };

  Backend backend = Backend::None;
  std::string backendLabel = "none";
  cv::dnn::Net openCvNet;

#ifdef ETCAP_HAS_DIRECTML
  std::unique_ptr<Ort::Session> ortSession;
  std::unique_ptr<Ort::MemoryInfo> memoryInfo;
  std::vector<std::string> inputNames;
  std::vector<std::string> outputNames;
  std::vector<const char *> inputNamePointers;
  std::vector<const char *> outputNamePointers;
#endif
};

OnnxInferenceSession::OnnxInferenceSession() : impl_(std::make_unique<Impl>()) {}
OnnxInferenceSession::~OnnxInferenceSession() = default;
OnnxInferenceSession::OnnxInferenceSession(OnnxInferenceSession &&) noexcept = default;
OnnxInferenceSession &OnnxInferenceSession::operator=(OnnxInferenceSession &&) noexcept = default;

bool OnnxInferenceSession::load(const std::filesystem::path &modelPath, std::string *error,
                                bool allowCpuFallback) {
  if (error != nullptr) {
    error->clear();
  }
  impl_ = std::make_unique<Impl>();
  if (modelPath.empty() || !std::filesystem::is_regular_file(modelPath)) {
    if (error != nullptr) {
      *error = "The configured ONNX model does not exist: " + modelPath.string();
    }
    return false;
  }

  const std::string backend = requestedBackend();
  const bool forceOpenCv = equalsIgnoreCase(backend.c_str(), "opencv");
  const bool forceCpu = forceOpenCv || equalsIgnoreCase(backend.c_str(), "cpu");

#ifdef ETCAP_HAS_DIRECTML
  auto loadOrtSession = [&](bool useDirectMl, const std::string &label, std::string *ortError) -> bool {
    try {
      Ort::SessionOptions options;
      options.SetExecutionMode(ExecutionMode::ORT_SEQUENTIAL);
      options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
      if (useDirectMl) {
        options.DisableMemPattern();
        const OrtDmlApi *dmlApi = nullptr;
        Ort::ThrowOnError(Ort::GetApi().GetExecutionProviderApi(
            "DML", ORT_API_VERSION, reinterpret_cast<const void **>(&dmlApi)));
        if (dmlApi == nullptr) {
          throw std::runtime_error("ONNX Runtime did not expose the DirectML provider API.");
        }
        OrtDmlDeviceOptions deviceOptions{};
        deviceOptions.Preference = HighPerformance;
        deviceOptions.Filter = Gpu;
        Ort::ThrowOnError(dmlApi->SessionOptionsAppendExecutionProvider_DML2(options, &deviceOptions));
      } else {
        options.SetIntraOpNumThreads(4);
      }

      auto session = std::make_unique<Ort::Session>(ortEnvironment(), modelPath.c_str(), options);
      if (session->GetInputCount() != 1 || session->GetOutputCount() == 0) {
        throw std::runtime_error("The model must expose one input and at least one output.");
      }

      Ort::AllocatorWithDefaultOptions allocator;
      impl_->inputNames.clear();
      impl_->outputNames.clear();
      impl_->inputNamePointers.clear();
      impl_->outputNamePointers.clear();
      for (size_t index = 0; index < session->GetInputCount(); ++index) {
        auto name = session->GetInputNameAllocated(index, allocator);
        impl_->inputNames.emplace_back(name.get());
      }
      for (size_t index = 0; index < session->GetOutputCount(); ++index) {
        auto name = session->GetOutputNameAllocated(index, allocator);
        impl_->outputNames.emplace_back(name.get());
      }
      for (const auto &name : impl_->inputNames) {
        impl_->inputNamePointers.push_back(name.c_str());
      }
      for (const auto &name : impl_->outputNames) {
        impl_->outputNamePointers.push_back(name.c_str());
      }

      impl_->memoryInfo =
          std::make_unique<Ort::MemoryInfo>(Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault));
      impl_->ortSession = std::move(session);
      impl_->backend = useDirectMl ? Impl::Backend::DirectML : Impl::Backend::OrtCpu;
      impl_->backendLabel = label;
      return true;
    } catch (const Ort::Exception &ex) {
      if (ortError != nullptr) {
        *ortError = ex.what();
      }
    } catch (const std::exception &ex) {
      if (ortError != nullptr) {
        *ortError = ex.what();
      }
    }
    return false;
  };

  if (!forceCpu) {
    std::string dmlError;
    if (loadOrtSession(true, "ONNX Runtime DirectML (GPU)", &dmlError)) {
      return true;
    }
    if (!allowCpuFallback) {
      if (error != nullptr) {
        *error = "DirectML could not load the ONNX model: " + dmlError +
                 ". Set ETCAP_ONNX_BACKEND=cpu only for diagnostic CPU fallback.";
      }
      return false;
    }
    std::string ortCpuError;
    if (loadOrtSession(false, "ONNX Runtime CPU (DirectML fallback)", &ortCpuError)) {
      return true;
    }
    if (error != nullptr) {
      *error = "DirectML failed (" + dmlError + "); ONNX Runtime CPU fallback failed (" + ortCpuError + ").";
    }
    return false;
  }

  if (!forceOpenCv) {
    std::string ortCpuError;
    if (loadOrtSession(false, "ONNX Runtime CPU", &ortCpuError)) {
      return true;
    }
    if (error != nullptr) {
      *error = "ONNX Runtime CPU could not load the ONNX model: " + ortCpuError;
    }
    return false;
  }
#else
  if (!forceCpu && !allowCpuFallback) {
    if (error != nullptr) {
      *error = "This build does not include DirectML. Rebuild after running scripts/setup_gpu_inference.ps1, or set "
               "ETCAP_ONNX_BACKEND=cpu for diagnostic CPU fallback.";
    }
    return false;
  }
#endif

  try {
    impl_->openCvNet = cv::dnn::readNetFromONNX(modelPath.string());
    if (impl_->openCvNet.empty()) {
      if (error != nullptr) {
        *error = "OpenCV loaded an empty ONNX network: " + modelPath.string();
      }
      return false;
    }
    impl_->backend = Impl::Backend::OpenCvCpu;
    impl_->backendLabel = "OpenCV DNN CPU";
    return true;
  } catch (const cv::Exception &ex) {
    if (error != nullptr) {
      *error = std::string("OpenCV CPU fallback could not load the ONNX model: ") + ex.what();
    }
    return false;
  }
}

bool OnnxInferenceSession::run(const cv::Mat &nchwFloatInput, std::vector<cv::Mat> *outputs,
                               std::string *error) {
  if (error != nullptr) {
    error->clear();
  }
  if (outputs == nullptr) {
    if (error != nullptr) {
      *error = "The ONNX output destination is null.";
    }
    return false;
  }
  outputs->clear();
  if (!loaded()) {
    if (error != nullptr) {
      *error = "The ONNX inference session is not loaded.";
    }
    return false;
  }
  if (nchwFloatInput.empty() || nchwFloatInput.type() != CV_32F || !nchwFloatInput.isContinuous() ||
      nchwFloatInput.dims != 4) {
    if (error != nullptr) {
      *error = "The ONNX input must be a continuous four-dimensional CV_32F tensor.";
    }
    return false;
  }

  try {
#ifdef ETCAP_HAS_DIRECTML
    if (impl_->backend == Impl::Backend::DirectML || impl_->backend == Impl::Backend::OrtCpu) {
      std::vector<int64_t> inputShape;
      inputShape.reserve(static_cast<size_t>(nchwFloatInput.dims));
      for (int axis = 0; axis < nchwFloatInput.dims; ++axis) {
        inputShape.push_back(nchwFloatInput.size[axis]);
      }
      auto inputTensor = Ort::Value::CreateTensor<float>(
          *impl_->memoryInfo, const_cast<float *>(nchwFloatInput.ptr<float>()), nchwFloatInput.total(),
          inputShape.data(), inputShape.size());
      auto ortOutputs = impl_->ortSession->Run(
          Ort::RunOptions{nullptr}, impl_->inputNamePointers.data(), &inputTensor, 1,
          impl_->outputNamePointers.data(), impl_->outputNamePointers.size());

      outputs->reserve(ortOutputs.size());
      for (auto &ortOutput : ortOutputs) {
        if (!ortOutput.IsTensor()) {
          throw std::runtime_error("The ONNX model returned a non-tensor output.");
        }
        auto info = ortOutput.GetTensorTypeAndShapeInfo();
        if (info.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) {
          throw std::runtime_error("The ONNX model returned a non-float output tensor.");
        }
        std::vector<int64_t> shape64 = info.GetShape();
        if (shape64.empty()) {
          throw std::runtime_error("The ONNX model returned a scalar output.");
        }
        std::vector<int> shape;
        shape.reserve(shape64.size());
        for (int64_t dimension : shape64) {
          if (dimension <= 0 || dimension > (std::numeric_limits<int>::max)()) {
            throw std::runtime_error("The ONNX model returned an invalid output shape.");
          }
          shape.push_back(static_cast<int>(dimension));
        }
        cv::Mat view(static_cast<int>(shape.size()), shape.data(), CV_32F, ortOutput.GetTensorMutableData<float>());
        outputs->push_back(view.clone());
      }
      return !outputs->empty();
    }
#endif

    impl_->openCvNet.setInput(nchwFloatInput);
    impl_->openCvNet.forward(*outputs, impl_->openCvNet.getUnconnectedOutLayersNames());
    return !outputs->empty();
  } catch (const cv::Exception &ex) {
    if (error != nullptr) {
      *error = std::string("OpenCV ONNX inference failed: ") + ex.what();
    }
#ifdef ETCAP_HAS_DIRECTML
  } catch (const Ort::Exception &ex) {
    if (error != nullptr) {
      *error = std::string("DirectML ONNX inference failed: ") + ex.what();
    }
#endif
  } catch (const std::exception &ex) {
    if (error != nullptr) {
      *error = std::string("ONNX inference failed: ") + ex.what();
    }
  }
  outputs->clear();
  return false;
}

bool OnnxInferenceSession::loaded() const noexcept {
  return impl_ != nullptr && impl_->backend != Impl::Backend::None;
}

bool OnnxInferenceSession::usingGpu() const noexcept {
  return impl_ != nullptr && impl_->backend == Impl::Backend::DirectML;
}

std::string OnnxInferenceSession::backendName() const {
  if (impl_ == nullptr) {
    return "none";
  }
  return impl_->backendLabel;
}
