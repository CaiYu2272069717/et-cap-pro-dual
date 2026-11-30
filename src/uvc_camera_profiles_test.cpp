#include "uvc_camera_profiles.hpp"

#include <initializer_list>
#include <iostream>

namespace {

etcap::UvcCapabilities withMjpegMode(int width, int height, int fps) {
  etcap::UvcCapabilities capabilities;
  capabilities.opened = true;
  capabilities.modes.push_back(etcap::UvcVideoMode{true, "MJPG", width, height, fps, {fps}, 0});
  return capabilities;
}

etcap::UvcCapabilities withMjpegModes(std::initializer_list<etcap::UvcVideoMode> modes) {
  etcap::UvcCapabilities capabilities;
  capabilities.opened = true;
  capabilities.modes.assign(modes.begin(), modes.end());
  return capabilities;
}

bool expectModel(const char *name, etcap::CameraModel actual, etcap::CameraModel expected) {
  if (actual == expected) {
    return true;
  }
  std::cerr << name << ": expected " << etcap::cameraModelName(expected) << ", got "
            << etcap::cameraModelName(actual) << "\n";
  return false;
}

bool expectProfile(const char *name, etcap::CameraModel model, int width, int height, int descriptorFps,
                   int actualFps, bool overrideInterval) {
  etcap::CameraStreamProfile profile = etcap::streamProfileForCamera(model);
  if (profile.width == width && profile.height == height && profile.descriptorFps == descriptorFps &&
      profile.actualFps == actualFps && profile.overrideInterval == overrideInterval) {
    return true;
  }
  std::cerr << name << ": unexpected stream profile\n";
  return false;
}

bool expectPupilModel(const char *name, etcap::CameraModel model, const char *expected) {
  std::string actual = etcap::pupilDetectorModelFileName(model);
  if (actual == expected) {
    return true;
  }
  std::cerr << name << ": expected pupil model " << expected << ", got " << actual << "\n";
  return false;
}

bool expectDistortionCalibration(const char *name, etcap::CameraModel model, const char *expected) {
  std::string actual = etcap::distortionCalibrationFileName(model);
  if (actual == expected) {
    return true;
  }
  std::cerr << name << ": expected distortion calibration " << expected << ", got " << actual << "\n";
  return false;
}

bool expectOutputPrefix(const char *name, etcap::CameraModel model, const char *expected) {
  std::string actual = etcap::cameraModelOutputPrefix(model);
  if (actual == expected) {
    return true;
  }
  std::cerr << name << ": expected output prefix " << expected << ", got " << actual << "\n";
  return false;
}

bool expectKit(const char *name, etcap::HardwareKit actual, etcap::HardwareKit expected) {
  if (actual == expected) {
    return true;
  }
  std::cerr << name << ": expected kit " << etcap::hardwareKitName(expected) << ", got "
            << etcap::hardwareKitName(actual) << "\n";
  return false;
}

bool expectBool(const char *name, bool actual, bool expected) {
  if (actual == expected) {
    return true;
  }
  std::cerr << name << ": expected " << (expected ? "true" : "false") << ", got "
            << (actual ? "true" : "false") << "\n";
  return false;
}

bool expectExplicitLiteProfile(const char *name, bool liteHighFps, int width, int height, int descriptorFps,
                               int actualFps, bool overrideInterval) {
  etcap::CameraStreamProfile profile = etcap::streamProfileForCamera(etcap::CameraModel::LiteEye30, liteHighFps);
  if (profile.width == width && profile.height == height && profile.descriptorFps == descriptorFps &&
      profile.actualFps == actualFps && profile.overrideInterval == overrideInterval) {
    return true;
  }
  std::cerr << name << ": unexpected explicit Lite stream profile\n";
  return false;
}

} // namespace

int main() {
  bool ok = true;
  ok = expectModel("scene capability", etcap::classifyCamera(withMjpegMode(1920, 1080, 30)),
                   etcap::CameraModel::Scene) &&
       ok;
  ok = expectModel("Lite eye", etcap::classifyCamera(withMjpegModes({
                                       {true, "MJPG", 640, 480, 30, {30}, 0},
                                       {true, "MJPG", 320, 240, 30, {120, 60, 30}, 0},
                                   })),
                   etcap::CameraModel::LiteEye30) &&
       ok;
  ok = expectModel("Pro eye", etcap::classifyCamera(withMjpegMode(640, 480, 24)),
                   etcap::CameraModel::ProEye240) &&
       ok;
  ok = expectModel("unrelated 640x480 webcam", etcap::classifyCamera(withMjpegMode(640, 480, 30)),
                   etcap::CameraModel::Unknown) &&
       ok;
  ok = expectModel("Pro without advertised 24 fps", etcap::classifyCamera(withMjpegMode(640, 480, 30)),
                   etcap::CameraModel::Unknown) &&
       ok;
  ok = expectModel("identity without enumeration", etcap::classifyCamera({}),
                   etcap::CameraModel::Unknown) &&
       ok;
  ok = expectModel("scene wins over eye signatures",
                   etcap::classifyCamera(withMjpegModes({
                       {true, "MJPG", 1920, 1080, 30, {30}, 0},
                       {true, "MJPG", 640, 480, 24, {24}, 0},
                       {true, "MJPG", 320, 240, 120, {120}, 0},
                   })),
                   etcap::CameraModel::Scene) &&
       ok;
  ok = expectProfile("scene stream", etcap::CameraModel::Scene, 1920, 1080, 30, 30, false) && ok;
  ok = expectProfile("Lite stream", etcap::CameraModel::LiteEye30, 640, 480, 30, 30, false) && ok;
  ok = expectProfile("Pro 24 to 240 stream", etcap::CameraModel::ProEye240, 640, 480, 24, 240, true) && ok;
  ok = expectPupilModel("Lite pupil model", etcap::CameraModel::LiteEye30,
                        "xdc_lite_lraspp.onnx") &&
       ok;
  ok = expectPupilModel("Pro pupil model", etcap::CameraModel::ProEye240,
                        "xdc_pro_lraspp.onnx") &&
       ok;
  ok = expectPupilModel("scene has no pupil model", etcap::CameraModel::Scene, "") && ok;
  ok = expectPupilModel("unknown has no pupil model", etcap::CameraModel::Unknown, "") && ok;
  ok = expectDistortionCalibration("Lite distortion calibration", etcap::CameraModel::LiteEye30,
                                   "xdc_lite_eye_fisheye_calibration.yaml") &&
       ok;
  ok = expectDistortionCalibration("Pro has no distortion calibration", etcap::CameraModel::ProEye240, "") && ok;
  ok = expectDistortionCalibration("scene has no distortion calibration", etcap::CameraModel::Scene, "") && ok;
  ok = expectDistortionCalibration("unknown has no distortion calibration", etcap::CameraModel::Unknown, "") && ok;
  ok = expectOutputPrefix("Lite output prefix", etcap::CameraModel::LiteEye30, "lite") && ok;
  ok = expectOutputPrefix("Pro output prefix", etcap::CameraModel::ProEye240, "pro") && ok;
  ok = expectOutputPrefix("scene-only output prefix", etcap::CameraModel::Scene, "scene") && ok;
  ok = expectOutputPrefix("unknown output prefix", etcap::CameraModel::Unknown, "unknown") && ok;

  // Dual-kit VID/PID and hardware kit classification tests
  ok = expectKit("1-to-3 Pro Scene kit (0BDE:B740)", etcap::classifyHardwareKit(0x0bde, 0xb740),
                 etcap::HardwareKit::OneToThreePro) &&
       ok;
  ok = expectKit("1-to-3 Pro IR1 kit (0BDE:C0A1)", etcap::classifyHardwareKit(0x0bde, 0xc0a1),
                 etcap::HardwareKit::OneToThreePro) &&
       ok;
  ok = expectKit("1-to-3 Pro IR2 kit (0BDE:C0A2)", etcap::classifyHardwareKit(0x0bde, 0xc0a2),
                 etcap::HardwareKit::OneToThreePro) &&
       ok;
  ok = expectKit("Pro V1 eye kit (0BDE:8076)", etcap::classifyHardwareKit(0x0bde, 0x8076),
                 etcap::HardwareKit::ProV1) &&
       ok;
  ok = expectKit("3-USB Lite Scene kit (10BB:2B08)", etcap::classifyHardwareKit(0x10bb, 0x2b08),
                 etcap::HardwareKit::ThreeUsbLite) &&
       ok;
  ok = expectKit("Pro V1 Scene kit (0EDC:2B10)", etcap::classifyHardwareKit(0x0edc, 0x2b10),
                 etcap::HardwareKit::ProV1) &&
       ok;
  ok = expectKit("3-USB Lite Eye kit (0C45:6366)", etcap::classifyHardwareKit(0x0c45, 0x6366),
                 etcap::HardwareKit::ThreeUsbLite) &&
       ok;
  ok = expectKit("Built-in webcam kit (174F:246A)", etcap::classifyHardwareKit(0x174f, 0x246a),
                 etcap::HardwareKit::Generic) &&
       ok;
  ok = expectKit("Zero VID/PID kit", etcap::classifyHardwareKit(0, 0), etcap::HardwareKit::Unknown) && ok;

  ok = expectBool("0BDE:B740 is known glasses", etcap::isKnownGlassesDevice(0x0bde, 0xb740), true) && ok;
  ok = expectBool("0BDE:C0A1 is known glasses", etcap::isKnownGlassesDevice(0x0bde, 0xc0a1), true) && ok;
  ok = expectBool("0BDE:C0A2 is known glasses", etcap::isKnownGlassesDevice(0x0bde, 0xc0a2), true) && ok;
  ok = expectBool("10BB:2B08 is known glasses", etcap::isKnownGlassesDevice(0x10bb, 0x2b08), true) && ok;
  ok = expectBool("0C45:6366 is known glasses", etcap::isKnownGlassesDevice(0x0c45, 0x6366), true) && ok;
  ok = expectBool("174F:246A built-in webcam excluded from known glasses",
                  etcap::isKnownGlassesDevice(0x174f, 0x246a), false) &&
       ok;

  ok = expectModel("VID/PID classify 0BDE:B740", etcap::classifyCameraByVidPid(0x0bde, 0xb740),
                   etcap::CameraModel::Scene) &&
       ok;
  ok = expectModel("VID/PID classify 0BDE:C0A1", etcap::classifyCameraByVidPid(0x0bde, 0xc0a1),
                   etcap::CameraModel::ProEye240) &&
       ok;
  ok = expectModel("VID/PID classify 0BDE:C0A2", etcap::classifyCameraByVidPid(0x0bde, 0xc0a2),
                   etcap::CameraModel::ProEye240) &&
       ok;
  ok = expectModel("VID/PID classify 10BB:2B08", etcap::classifyCameraByVidPid(0x10bb, 0x2b08),
                   etcap::CameraModel::Scene) &&
       ok;
  ok = expectModel("VID/PID classify 0C45:6366", etcap::classifyCameraByVidPid(0x0c45, 0x6366),
                   etcap::CameraModel::LiteEye30) &&
       ok;
  ok = expectModel("VID/PID exclude 174F:246A", etcap::classifyCameraByVidPid(0x174f, 0x246a),
                   etcap::CameraModel::Unknown) &&
       ok;

  ok = expectModel("Combined classify 0BDE:B740",
                   etcap::classifyCamera(withMjpegMode(1920, 1080, 30), 0x0bde, 0xb740),
                   etcap::CameraModel::Scene) &&
       ok;
  ok = expectModel("Combined classify 0BDE:C0A1",
                   etcap::classifyCamera(withMjpegMode(640, 480, 24), 0x0bde, 0xc0a1),
                   etcap::CameraModel::ProEye240) &&
       ok;
  ok = expectModel("Combined classify 0BDE:C0A2",
                   etcap::classifyCamera(withMjpegMode(640, 480, 24), 0x0bde, 0xc0a2),
                   etcap::CameraModel::ProEye240) &&
       ok;
  ok = expectModel("Combined classify 10BB:2B08",
                   etcap::classifyCamera(withMjpegMode(1920, 1080, 30), 0x10bb, 0x2b08),
                   etcap::CameraModel::Scene) &&
       ok;
  ok = expectModel("Combined classify 0C45:6366",
                   etcap::classifyCamera(withMjpegMode(640, 480, 30), 0x0c45, 0x6366),
                   etcap::CameraModel::LiteEye30) &&
       ok;
  ok = expectModel("Built-in 1080p webcam 174F:246A excluded",
                   etcap::classifyCamera(withMjpegMode(1920, 1080, 30), 0x174f, 0x246a),
                   etcap::CameraModel::Unknown) &&
       ok;

  ok = expectExplicitLiteProfile("Lite 30 fps profile", false, 640, 480, 30, 30, false) && ok;
  ok = expectExplicitLiteProfile("Lite 120 fps profile", true, 320, 240, 120, 120, false) && ok;

  return ok ? 0 : 1;
}
