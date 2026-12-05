#include "dshow_native_backend.hpp"

#ifdef _WIN32
#include <objbase.h>
#include <dshow.h>
#include <strmif.h>
#include <uuids.h>
#include <dvdmedia.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cmath>
#include <iomanip>
#include <limits>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <utility>

namespace etcap {
namespace {
using Microsoft::WRL::ComPtr;

std::atomic<DirectShowLogCallback> gLogCallback{nullptr};

void dshowLog(const char *level, const std::string &message) {
  if (const auto cb = gLogCallback.load(std::memory_order_acquire)) {
    cb(level, message.c_str());
    return;
  }
  OutputDebugStringA((std::string("ETCAP[dshow][") + level + "] " + message + "\n").c_str());
}

std::string formatVidPidHex(uint16_t vid, uint16_t pid) {
  std::ostringstream oss;
  oss << std::uppercase << std::hex << std::setfill('0')
      << std::setw(4) << vid << ':' << std::setw(4) << pid;
  return oss.str();
}

std::string formatHresult(HRESULT hr) {
  std::ostringstream oss;
  oss << "0x" << std::hex << static_cast<unsigned long>(hr);
  return oss.str();
}

std::string formatMjpgModes(const std::vector<NativeDirectShowMode> &modes) {
  if (modes.empty()) {
    return "none";
  }
  std::ostringstream oss;
  const size_t limit = std::min<size_t>(modes.size(), 12U);
  for (size_t i = 0; i < limit; ++i) {
    if (i > 0) oss << ", ";
    oss << modes[i].width << 'x' << modes[i].height << '@' << modes[i].fps;
  }
  if (modes.size() > limit) {
    oss << " (+" << (modes.size() - limit) << " more)";
  }
  return oss.str();
}

// SDK-independent declarations of the legacy quartz sample grabber ABI.
constexpr GUID CLSID_SampleGrabber{0xc1f400a0,0x3f08,0x11d3,{0x9f,0x0b,0x00,0x60,0x08,0x03,0x9e,0x37}};
constexpr GUID CLSID_NullRenderer{0xc1f400a4,0x3f08,0x11d3,{0x9f,0x0b,0x00,0x60,0x08,0x03,0x9e,0x37}};
constexpr GUID IID_ISampleGrabber{0x6b652fff,0x11fe,0x4fce,{0x92,0xad,0x02,0x66,0xb5,0xd7,0xc7,0x8f}};
constexpr GUID IID_ISampleGrabberCB{0x0579154a,0x2b53,0x4994,{0xb0,0xd0,0xe7,0x73,0x14,0x8e,0xff,0x85}};
struct ISampleGrabberCB : IUnknown {
  virtual HRESULT STDMETHODCALLTYPE SampleCB(double, IMediaSample *) = 0;
  virtual HRESULT STDMETHODCALLTYPE BufferCB(double, BYTE *, long) = 0;
};
struct ISampleGrabber : IUnknown {
  virtual HRESULT STDMETHODCALLTYPE SetOneShot(BOOL) = 0;
  virtual HRESULT STDMETHODCALLTYPE SetMediaType(const AM_MEDIA_TYPE *) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetConnectedMediaType(AM_MEDIA_TYPE *) = 0;
  virtual HRESULT STDMETHODCALLTYPE SetBufferSamples(BOOL) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetCurrentBuffer(long *, long *) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetCurrentSample(IMediaSample **) = 0;
  virtual HRESULT STDMETHODCALLTYPE SetCallback(ISampleGrabberCB *, long) = 0;
};

void check(HRESULT hr, const char *step) {
  if (FAILED(hr)) {
    std::ostringstream message;
    message << step << " (HRESULT 0x" << std::hex << static_cast<unsigned long>(hr) << ')';
    throw std::runtime_error(message.str());
  }
}

struct Apartment {
  bool shouldUninitialize = false;
  Apartment() {
    const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (SUCCEEDED(hr)) {
      shouldUninitialize = true;
    } else if (hr != RPC_E_CHANGED_MODE) {
      check(hr, "CoInitializeEx");
    }
  }
  ~Apartment() {
    if (shouldUninitialize) {
      CoUninitialize();
    }
  }
  Apartment(const Apartment &) = delete;
  Apartment &operator=(const Apartment &) = delete;
};

std::string property(IPropertyBag *bag, LPCOLESTR key) {
  VARIANT value;
  VariantInit(&value);
  struct Cleanup { VARIANT *v; ~Cleanup() { VariantClear(v); } } cleanup{&value};
  if (FAILED(bag->Read(key, &value, nullptr)) || value.vt != VT_BSTR || !value.bstrVal) return {};
  const int length = static_cast<int>(SysStringLen(value.bstrVal));
  const int bytes = WideCharToMultiByte(CP_UTF8, 0, value.bstrVal, length, nullptr, 0, nullptr, nullptr);
  std::string text(bytes, '\0');
  if (bytes) WideCharToMultiByte(CP_UTF8, 0, value.bstrVal, length, text.data(), bytes, nullptr, nullptr);
  return text;
}

std::string canonicalPath(std::string path) {
  for (char &c : path) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
  for (const char *prefix : {"@device:pnp:", "@device_pnp_"}) {
    if (path.compare(0, 12, prefix) == 0) return path.substr(12);
  }
  return path;
}

uint16_t usbId(const std::string &path, const char *tag) {
  const auto pos = path.find(tag);
  if (pos == std::string::npos || path.size() - pos < 8) return 0;
  const char *begin = path.data() + pos + 4;
  uint16_t id = 0;
  const auto parsed = std::from_chars(begin, begin + 4, id, 16);
  return parsed.ptr == begin + 4 && parsed.ec == std::errc{} ? id : 0;
}

template<class Visitor> void visitDevices(Visitor visit) {
  ComPtr<ICreateDevEnum> devEnum;
  check(CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&devEnum)), "device enumerator");
  ComPtr<IEnumMoniker> list;
  const auto hr = devEnum->CreateClassEnumerator(CLSID_VideoInputDeviceCategory, &list, 0);
  if (hr == S_FALSE) return;
  check(hr, "CreateClassEnumerator");
  ComPtr<IMoniker> moniker;
  for (;;) {
    const auto next = list->Next(1, moniker.ReleaseAndGetAddressOf(), nullptr);
    if (next == S_FALSE) break;
    check(next, "IEnumMoniker::Next");
    ComPtr<IPropertyBag> bag;
    if (FAILED(moniker->BindToStorage(nullptr, nullptr, IID_PPV_ARGS(&bag)))) continue;
    NativeDirectShowDevice device;
    device.devicePath = property(bag.Get(), L"DevicePath");
    if (device.devicePath.empty()) continue; // Never bind duplicate friendly names.
    device.friendlyName = property(bag.Get(), L"FriendlyName");
    const auto path = canonicalPath(device.devicePath);
    device.vid = usbId(path, "vid_");
    device.pid = usbId(path, "pid_");
    visit(moniker.Get(), device);
  }
}

void freeMediaType(AM_MEDIA_TYPE &mt) {
  CoTaskMemFree(mt.pbFormat);
  if (mt.pUnk) mt.pUnk->Release();
}
struct DeleteMediaType {
  void operator()(AM_MEDIA_TYPE *mt) const { if (mt) { freeMediaType(*mt); CoTaskMemFree(mt); } }
};

REFERENCE_TIME matchingInterval(const AM_MEDIA_TYPE &mt, int targetWidth, int targetHeight) {
  if (mt.majortype != MEDIATYPE_Video || mt.subtype != MEDIASUBTYPE_MJPG || !mt.pbFormat) return -1;
  auto interval = [&](const auto *info) -> REFERENCE_TIME {
    return info->bmiHeader.biWidth == targetWidth &&
           (info->bmiHeader.biHeight == targetHeight || info->bmiHeader.biHeight == -targetHeight)
        ? info->AvgTimePerFrame : -1;
  };
  if (mt.formattype == FORMAT_VideoInfo && mt.cbFormat >= sizeof(VIDEOINFOHEADER))
    return interval(reinterpret_cast<const VIDEOINFOHEADER *>(mt.pbFormat));
  if (mt.formattype == FORMAT_VideoInfo2 && mt.cbFormat >= sizeof(VIDEOINFOHEADER2))
    return interval(reinterpret_cast<const VIDEOINFOHEADER2 *>(mt.pbFormat));
  return -1;
}

bool extractMjpgMode(const AM_MEDIA_TYPE &mt, NativeDirectShowMode *outMode) {
  if (!outMode || mt.majortype != MEDIATYPE_Video || mt.subtype != MEDIASUBTYPE_MJPG || !mt.pbFormat) {
    return false;
  }
  int w = 0, h = 0;
  REFERENCE_TIME interval = 0;
  if (mt.formattype == FORMAT_VideoInfo && mt.cbFormat >= sizeof(VIDEOINFOHEADER)) {
    const auto *v = reinterpret_cast<const VIDEOINFOHEADER *>(mt.pbFormat);
    w = v->bmiHeader.biWidth;
    h = std::abs(v->bmiHeader.biHeight);
    interval = v->AvgTimePerFrame;
  } else if (mt.formattype == FORMAT_VideoInfo2 && mt.cbFormat >= sizeof(VIDEOINFOHEADER2)) {
    const auto *v = reinterpret_cast<const VIDEOINFOHEADER2 *>(mt.pbFormat);
    w = v->bmiHeader.biWidth;
    h = std::abs(v->bmiHeader.biHeight);
    interval = v->AvgTimePerFrame;
  } else {
    return false;
  }
  if (w <= 0 || h <= 0) return false;
  const int fps = interval > 0 ? static_cast<int>(std::lround(1e7 / static_cast<double>(interval))) : 30;
  outMode->width = w;
  outMode->height = h;
  outMode->fps = std::max(1, fps);
  return true;
}

void probeDeviceMjpgModes(IMoniker *moniker, std::vector<NativeDirectShowMode> *modes,
                          std::string *probeError, double *probeElapsedMs) {
  if (!moniker || !modes) return;
  const double startSec = nowSteadySeconds();
  auto finish = [&] {
    if (probeElapsedMs) {
      *probeElapsedMs = (nowSteadySeconds() - startSec) * 1000.0;
    }
  };
  try {
    ComPtr<IBaseFilter> src;
    HRESULT hr = moniker->BindToObject(nullptr, nullptr, IID_PPV_ARGS(&src));
    if (FAILED(hr) || !src) {
      if (probeError) *probeError = "BindToObject failed (" + formatHresult(hr) + ")";
      finish();
      return;
    }
    ComPtr<ICaptureGraphBuilder2> builder;
    hr = CoCreateInstance(CLSID_CaptureGraphBuilder2, nullptr, CLSCTX_INPROC_SERVER,
                          IID_PPV_ARGS(&builder));
    if (FAILED(hr) || !builder) {
      if (probeError) *probeError = "CaptureGraphBuilder2 failed (" + formatHresult(hr) + ")";
      finish();
      return;
    }
    ComPtr<IAMStreamConfig> config;
    hr = builder->FindInterface(&PIN_CATEGORY_CAPTURE, &MEDIATYPE_Video, src.Get(),
                                IID_PPV_ARGS(&config));
    if (FAILED(hr) || !config) {
      if (probeError) *probeError = "FindInterface(IAMStreamConfig) failed (" + formatHresult(hr) + ")";
      finish();
      return;
    }
    int count = 0, size = 0;
    hr = config->GetNumberOfCapabilities(&count, &size);
    if (FAILED(hr) || count <= 0 || size <= 0) {
      if (probeError) {
        *probeError = "GetNumberOfCapabilities failed (" + formatHresult(hr) +
                      ", count=" + std::to_string(count) + ")";
      }
      finish();
      return;
    }
    std::vector<BYTE> caps(static_cast<size_t>(size));
    std::vector<std::string> nonMjpgSubtypes;
    for (int i = 0; i < count; ++i) {
      AM_MEDIA_TYPE *raw = nullptr;
      const HRESULT capHr = config->GetStreamCaps(i, &raw, caps.data());
      std::unique_ptr<AM_MEDIA_TYPE, DeleteMediaType> mt(raw);
      if (capHr != S_OK || !mt) continue;
      NativeDirectShowMode mode;
      if (!extractMjpgMode(*mt, &mode)) {
        if (mt->majortype == MEDIATYPE_Video && nonMjpgSubtypes.size() < 6) {
          std::string tag;
          const uint32_t fcc = mt->subtype.Data1;
          char c0 = static_cast<char>(fcc & 0xFFu);
          char c1 = static_cast<char>((fcc >> 8) & 0xFFu);
          char c2 = static_cast<char>((fcc >> 16) & 0xFFu);
          char c3 = static_cast<char>((fcc >> 24) & 0xFFu);
          const auto isPr = [](char c) { return c >= 32 && c <= 126; };
          if (isPr(c0) && isPr(c1) && isPr(c2) && isPr(c3)) {
            tag = std::string{c0, c1, c2, c3};
          } else {
            std::ostringstream g;
            g << "0x" << std::hex << std::uppercase << fcc;
            tag = g.str();
          }
          if (std::find(nonMjpgSubtypes.begin(), nonMjpgSubtypes.end(), tag) ==
              nonMjpgSubtypes.end()) {
            nonMjpgSubtypes.push_back(std::move(tag));
          }
        }
        continue;
      }
      const bool dup = std::any_of(modes->begin(), modes->end(), [&](const NativeDirectShowMode &m) {
        return m.width == mode.width && m.height == mode.height && m.fps == mode.fps;
      });
      if (!dup) modes->push_back(mode);
    }
    std::sort(modes->begin(), modes->end(), [](const NativeDirectShowMode &a, const NativeDirectShowMode &b) {
      const int areaA = a.width * a.height;
      const int areaB = b.width * b.height;
      if (areaA != areaB) return areaA > areaB;
      return a.fps > b.fps;
    });
    if (modes->empty() && probeError) {
      std::string subList;
      for (size_t k = 0; k < nonMjpgSubtypes.size(); ++k) {
        if (k > 0) subList += ',';
        subList += nonMjpgSubtypes[k];
      }
      *probeError = "no MJPG modes among " + std::to_string(count) +
                    " stream caps" +
                    (subList.empty() ? std::string() : (" (subtypes=" + subList + ")"));
    }
  } catch (const std::exception &ex) {
    if (probeError) *probeError = std::string("exception: ") + ex.what();
  } catch (...) {
    // A busy or third-party virtual camera must never break enumeration of other devices.
    if (probeError) *probeError = "unknown exception during capability probe";
  }
  finish();
}

void setCaptureFormat(IAMStreamConfig *config, const CameraBackendConfig &cfg,
                      int *negotiatedWidth, int *negotiatedHeight,
                      int *negotiatedFps, bool *usedFallback) {
  int count = 0, size = 0;
  check(config->GetNumberOfCapabilities(&count, &size), "GetNumberOfCapabilities");
  if (size <= 0 || cfg.descriptorFps <= 0) throw std::runtime_error("Invalid capture capabilities/profile");
  std::vector<BYTE> caps(static_cast<size_t>(size));
  std::unique_ptr<AM_MEDIA_TYPE, DeleteMediaType> exactBest;
  double exactDistance = std::numeric_limits<double>::infinity();
  NativeDirectShowMode exactMode{};

  // Graceful fallback candidate for Scene cameras when a different batch does not expose exact 1920x1080@30.
  std::unique_ptr<AM_MEDIA_TYPE, DeleteMediaType> fallbackBest;
  double fallbackScore = -1.0;
  NativeDirectShowMode fallbackMode{};
  const bool allowResolutionFallback = (cfg.label == "Scene" || cfg.width >= 1280);
  int seenMjpgCount = 0;

  for (int i = 0; i < count; ++i) {
    AM_MEDIA_TYPE *raw = nullptr;
    const HRESULT hr = config->GetStreamCaps(i, &raw, caps.data());
    std::unique_ptr<AM_MEDIA_TYPE, DeleteMediaType> mt(raw);
    if (hr != S_OK || !mt) continue;
    NativeDirectShowMode mode;
    if (!extractMjpgMode(*mt, &mode)) continue;
    ++seenMjpgCount;
    const auto interval = matchingInterval(*mt, cfg.width, cfg.height);
    if (interval > 0) {
      const double delta = std::abs(static_cast<double>(interval) - 1e7 / cfg.descriptorFps);
      if (delta < exactDistance) {
        exactBest = std::move(mt);
        exactDistance = delta;
        exactMode = mode;
      }
      continue;
    }
    if (allowResolutionFallback && mode.width >= 640 && mode.height >= 480) {
      // Prefer resolution closest to requested (1080p > 720p > others) and FPS closest to 30.
      const double area = static_cast<double>(mode.width) * static_cast<double>(mode.height);
      const double targetArea = static_cast<double>(cfg.width) * static_cast<double>(cfg.height);
      const double resPenalty = std::abs(area - targetArea) / std::max(1.0, targetArea);
      const double fpsPenalty = std::abs(static_cast<double>(mode.fps - cfg.descriptorFps)) / 60.0;
      const double score = 1000.0 - resPenalty * 500.0 - fpsPenalty * 40.0;
      if (score > fallbackScore) {
        fallbackBest = std::move(mt);
        fallbackScore = score;
        fallbackMode = mode;
      }
    }
  }
  AM_MEDIA_TYPE *chosen = exactBest ? exactBest.get() : fallbackBest.get();
  const NativeDirectShowMode chosenMode = exactBest ? exactMode : fallbackMode;
  if (!chosen) {
    std::ostringstream oss;
    oss << "No matching MJPG capture mode: " << cfg.label
        << " (requested " << cfg.width << 'x' << cfg.height << '@' << cfg.descriptorFps
        << ", totalCaps=" << count << ", mjpgCaps=" << seenMjpgCount << ')';
    throw std::runtime_error(oss.str());
  }
  check(config->SetFormat(chosen), "IAMStreamConfig::SetFormat(MJPG)");
  if (negotiatedWidth) *negotiatedWidth = chosenMode.width;
  if (negotiatedHeight) *negotiatedHeight = chosenMode.height;
  if (negotiatedFps) *negotiatedFps = chosenMode.fps;
  if (usedFallback) *usedFallback = !exactBest;
}

class Callback final : public ISampleGrabberCB {
public:
  Callback(const CameraBackendConfig &c, FrameCallback cb)
      : width_(c.width), height_(c.height), onFrame_(std::move(cb)) {}
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (iid != IID_IUnknown && iid != IID_ISampleGrabberCB) return E_NOINTERFACE;
    *out = static_cast<ISampleGrabberCB *>(this);
    AddRef();
    return S_OK;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
  ULONG STDMETHODCALLTYPE Release() override {
    const ULONG count = --refs_;
    if (!count) delete this;
    return count;
  }
  HRESULT STDMETHODCALLTYPE SampleCB(double, IMediaSample *) override { return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE BufferCB(double time, BYTE *buf, long len) override {
    if (!buf || len <= 0) return S_OK;
    try {
      const char *data = reinterpret_cast<const char *>(buf);
      size_t size = static_cast<size_t>(len);
      // Trim UVC/DirectShow leading junk before SOI (0xFF 0xD8) and trailing padding after EOI (0xFF 0xD9).
      // Drop incomplete/corrupted USB transfer packets that lack valid JPEG markers.
      if (size < 4) return S_OK;
      size_t start = 0;
      while (start + 1 < size && !(static_cast<unsigned char>(data[start]) == 0xFF &&
                                   static_cast<unsigned char>(data[start + 1]) == 0xD8)) {
        ++start;
      }
      if (start + 3 >= size) return S_OK;
      size_t end = size;
      while (end >= start + 4 && !(static_cast<unsigned char>(data[end - 2]) == 0xFF &&
                                   static_cast<unsigned char>(data[end - 1]) == 0xD9)) {
        --end;
      }
      if (end < start + 4) return S_OK;
      data += start;
      size = end - start;
      onFrame_({data, size, width_, height_,
                ++sequence_, false, nowSteadySeconds(), nowWallUtcSeconds(), time});
      return S_OK;
    } catch (...) { return E_FAIL; } // No C++ exception across a COM boundary.
  }
private:
  std::atomic<ULONG> refs_{1};
  uint32_t width_, height_, sequence_ = 0;
  FrameCallback onFrame_;
};
} // namespace

void setDirectShowLogCallback(DirectShowLogCallback callback) {
  gLogCallback.store(callback, std::memory_order_release);
}

std::vector<NativeDirectShowDevice> enumerateNativeDirectShowDevices() {
  std::vector<NativeDirectShowDevice> devices;
  std::string failure;
  const double startSec = nowSteadySeconds();
  try {
    // Use a dedicated OS thread (not std::async's Windows thread pool, whose
    // workers may already be STA-initialized by Qt/Shell/DirectML).
    std::thread worker([&devices, &failure] {
      try {
        Apartment apartment;
        visitDevices([&](IMoniker *moniker, NativeDirectShowDevice d) {
          probeDeviceMjpgModes(moniker, &d.mjpgModes, &d.probeError, &d.probeElapsedMs);
          devices.push_back(std::move(d));
        });
      } catch (const std::exception &e) {
        failure = e.what();
      } catch (...) {
        failure = "unknown DirectShow enumeration exception";
      }
    });
    worker.join();
  } catch (const std::exception &e) {
    failure = e.what();
  }
  const double elapsedMs = (nowSteadySeconds() - startSec) * 1000.0;

  if (!failure.empty()) {
    std::ostringstream oss;
    oss << "enumerateNativeDirectShowDevices failed in " << std::fixed << std::setprecision(1)
        << elapsedMs << " ms: " << failure;
    dshowLog("WARN", oss.str());
  } else {
    // Build a signature so idle 2-second polls only dump full device details when
    // something changes, a probe fails, or enumeration is noticeably slow.
    std::ostringstream sig;
    bool anyProbeError = false;
    for (const auto &d : devices) {
      sig << d.vid << ':' << d.pid << '|' << d.friendlyName << '|' << canonicalPath(d.devicePath)
          << '|' << d.mjpgModes.size() << '|' << d.probeError << ';';
      if (!d.probeError.empty()) {
        anyProbeError = true;
      }
    }
    static std::mutex lastSigMutex;
    static std::string lastSignature;
    static bool hasLoggedOnce = false;
    bool shouldLogFull = false;
    {
      std::lock_guard<std::mutex> lock(lastSigMutex);
      const std::string currentSig = sig.str();
      if (!hasLoggedOnce || currentSig != lastSignature || elapsedMs >= 400.0) {
        shouldLogFull = true;
        lastSignature = currentSig;
        hasLoggedOnce = true;
      }
    }
    if (shouldLogFull) {
      std::ostringstream header;
      header << "DirectShow enum: " << devices.size() << " video device(s) in "
             << std::fixed << std::setprecision(1) << elapsedMs << " ms"
             << (anyProbeError ? " (some probes reported errors)" : "");
      dshowLog("INFO", header.str());
      for (size_t i = 0; i < devices.size(); ++i) {
        const auto &d = devices[i];
        std::ostringstream line;
        line << "  dev[" << i << "] vid:pid=" << formatVidPidHex(d.vid, d.pid)
             << " name=\"" << d.friendlyName << "\""
             << " probe=" << std::fixed << std::setprecision(1) << d.probeElapsedMs << "ms"
             << " mjpg=[" << formatMjpgModes(d.mjpgModes) << "]";
        if (!d.probeError.empty()) {
          line << " probeErr=\"" << d.probeError << "\"";
        }
        line << " path=\"" << d.devicePath << "\"";
        dshowLog(d.probeError.empty() ? "INFO" : "WARN", line.str());
      }
    }
  }
  return devices;
}

struct NativeDirectShowBackend::State {
  Apartment apartment; // Destructed last, on the capture control thread.
  ComPtr<Callback> callback;
  ComPtr<IFilterGraph2> graph;
  ComPtr<ISampleGrabber> grabber;
  ComPtr<IMediaControl> control;
  ~State() {
    if (control) control->Stop();
    if (grabber) grabber->SetCallback(nullptr, 1);
  }
};

NativeDirectShowBackend::NativeDirectShowBackend() = default;
NativeDirectShowBackend::~NativeDirectShowBackend() = default;
void NativeDirectShowBackend::stop() { state_.reset(); }
bool NativeDirectShowBackend::start(const CameraBackendConfig &cfg, FrameCallback onFrame, ErrorCallback onError) {
  stop();
  const double startSec = nowSteadySeconds();
  {
    std::ostringstream oss;
    oss << "DirectShow start [" << cfg.label << "] vid:pid="
        << formatVidPidHex(static_cast<uint16_t>(cfg.vid), static_cast<uint16_t>(cfg.pid))
        << " req=" << cfg.width << 'x' << cfg.height
        << " descFps=" << cfg.descriptorFps << " actualFps=" << cfg.actualFps
        << " overrideInterval=" << (cfg.overrideInterval ? 1 : 0)
        << " path=\"" << cfg.dshowAltName << "\"";
    dshowLog("INFO", oss.str());
  }
  try {
    auto s = std::make_unique<State>();
    const auto path = canonicalPath(cfg.dshowAltName);
    ComPtr<IMoniker> match;
    int scannedMonikers = 0;
    visitDevices([&](IMoniker *moniker, const auto &d) {
      ++scannedMonikers;
      if (!path.empty() && canonicalPath(d.devicePath) == path) match = moniker;
    });
    if (!match || !onFrame) {
      std::ostringstream oss;
      oss << "No matching DirectShow device/callback: " << cfg.label
          << " (scanned=" << scannedMonikers << ")";
      throw std::runtime_error(oss.str());
    }
    ComPtr<IBaseFilter> src, grab, sink;
    check(match->BindToObject(nullptr, nullptr, IID_PPV_ARGS(&src)), "BindToObject");
    check(CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&s->graph)), "FilterGraph");
    ComPtr<ICaptureGraphBuilder2> builder;
    check(CoCreateInstance(CLSID_CaptureGraphBuilder2, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&builder)), "CaptureGraphBuilder2");
    check(builder->SetFiltergraph(s->graph.Get()), "SetFiltergraph");
    check(s->graph->AddFilter(src.Get(), L"Camera"), "AddFilter(camera)");
    ComPtr<IAMStreamConfig> config;
    check(builder->FindInterface(&PIN_CATEGORY_CAPTURE, &MEDIATYPE_Video, src.Get(), IID_PPV_ARGS(&config)), "FindInterface(IAMStreamConfig)");
    int negotiatedWidth = cfg.width;
    int negotiatedHeight = cfg.height;
    int negotiatedFps = cfg.descriptorFps;
    bool usedFallback = false;
    setCaptureFormat(config.Get(), cfg, &negotiatedWidth, &negotiatedHeight,
                     &negotiatedFps, &usedFallback); // Must precede RenderStream; no YUY2 fallback.
    CameraBackendConfig effectiveCfg = cfg;
    effectiveCfg.width = negotiatedWidth;
    effectiveCfg.height = negotiatedHeight;
    check(CoCreateInstance(CLSID_SampleGrabber, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&grab)), "SampleGrabber");
    check(CoCreateInstance(CLSID_NullRenderer, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&sink)), "NullRenderer");
    check(s->graph->AddFilter(grab.Get(), L"MJPG grabber"), "AddFilter(grabber)");
    check(s->graph->AddFilter(sink.Get(), L"Null renderer"), "AddFilter(renderer)");
    check(grab->QueryInterface(IID_ISampleGrabber, reinterpret_cast<void **>(s->grabber.GetAddressOf())), "ISampleGrabber");
    AM_MEDIA_TYPE requested{};
    requested.majortype = MEDIATYPE_Video;
    requested.subtype = MEDIASUBTYPE_MJPG;
    check(s->grabber->SetMediaType(&requested), "SetMediaType(MJPG)");
    check(s->grabber->SetBufferSamples(FALSE), "SetBufferSamples");
    check(s->grabber->SetOneShot(FALSE), "SetOneShot");
    s->callback.Attach(new Callback(effectiveCfg, std::move(onFrame)));
    check(s->grabber->SetCallback(s->callback.Get(), 1), "SetCallback(BufferCB)");
    ComPtr<IPin> srcOut, grabIn, grabOut, sinkIn;
    check(builder->FindPin(src.Get(), PINDIR_OUTPUT, &PIN_CATEGORY_CAPTURE, &MEDIATYPE_Video, TRUE, 0, &srcOut),
          "FindPin(Camera capture out)");
    check(builder->FindPin(grab.Get(), PINDIR_INPUT, nullptr, nullptr, TRUE, 0, &grabIn),
          "FindPin(SampleGrabber in)");
    check(builder->FindPin(grab.Get(), PINDIR_OUTPUT, nullptr, nullptr, TRUE, 0, &grabOut),
          "FindPin(SampleGrabber out)");
    check(builder->FindPin(sink.Get(), PINDIR_INPUT, nullptr, nullptr, TRUE, 0, &sinkIn),
          "FindPin(NullRenderer in)");
    check(s->graph->ConnectDirect(srcOut.Get(), grabIn.Get(), nullptr), "ConnectDirect(Camera->Grabber MJPG)");
    check(s->graph->ConnectDirect(grabOut.Get(), sinkIn.Get(), nullptr), "ConnectDirect(Grabber->NullRenderer)");
    AM_MEDIA_TYPE connected{};
    const HRESULT connectedHr = s->grabber->GetConnectedMediaType(&connected);
    const bool mjpg = matchingInterval(connected, negotiatedWidth, negotiatedHeight) >= 0;
    freeMediaType(connected);
    check(connectedHr, "GetConnectedMediaType");
    if (!mjpg) throw std::runtime_error("Graph negotiated a non-matching capture mode");
    ComPtr<IMediaFilter> mediaFilter;
    if (SUCCEEDED(s->graph.As(&mediaFilter))) {
      // Disable reference clock pacing so NullRenderer does not throttle high-FPS
      // UVC cameras (e.g. 1-to-3 Pro advertising 24 fps while outputting ~240 fps).
      mediaFilter->SetSyncSource(nullptr);
    }
    check(s->graph.As(&s->control), "IMediaControl");
    check(s->control->Run(), "IMediaControl::Run");
    state_ = std::move(s);
    const double elapsedMs = (nowSteadySeconds() - startSec) * 1000.0;
    {
      std::ostringstream oss;
      oss << "DirectShow started [" << cfg.label << "] negotiated="
          << negotiatedWidth << 'x' << negotiatedHeight << '@' << negotiatedFps
          << (usedFallback ? " (fallback)" : " (exact)")
          << " in " << std::fixed << std::setprecision(1) << elapsedMs << " ms";
      dshowLog("INFO", oss.str());
    }
    return true;
  } catch (const std::exception &e) {
    const double elapsedMs = (nowSteadySeconds() - startSec) * 1000.0;
    {
      std::ostringstream oss;
      oss << "DirectShow start FAILED [" << cfg.label << "] after "
          << std::fixed << std::setprecision(1) << elapsedMs << " ms: " << e.what();
      dshowLog("WARN", oss.str());
    }
    if (onError) onError(e.what());
    return false;
  }
}
} // namespace etcap

#else
namespace etcap {
struct NativeDirectShowBackend::State {};
void setDirectShowLogCallback(DirectShowLogCallback) {}
NativeDirectShowBackend::NativeDirectShowBackend() = default;
NativeDirectShowBackend::~NativeDirectShowBackend() = default;
std::vector<NativeDirectShowDevice> enumerateNativeDirectShowDevices() { return {}; }
void NativeDirectShowBackend::stop() {}
bool NativeDirectShowBackend::start(const CameraBackendConfig &, FrameCallback, ErrorCallback onError) {
  if (onError) onError("DirectShow is only available on Windows");
  return false;
}
} // namespace etcap
#endif
