#pragma once

#include <array>
#include <string_view>

namespace etcap {

enum class CameraDriverRole {
  Scene,
  Eye,
};

struct CameraDriverPackage {
  int vid;
  int pid;
  CameraDriverRole role;
  std::string_view expectedDeviceName;
  std::string_view hardwareId;
  std::string_view directory;
  std::string_view infName;
  std::string_view label;
  std::string_view driverVersion;
};

inline constexpr std::array<CameraDriverPackage, 4> kCameraDriverPackages{{
    {0x0EDC,
     0x2B10,
     CameraDriverRole::Scene,
     "USB Camera",
     "USB\\VID_0EDC&PID_2B10",
     "scene_0edc_2b10",
     "usb_camera_(composite_parent).inf",
     "前视相机 0EDC:2B10",
     "3.0.7.0"},
    {0x10BB,
     0x2B08,
     CameraDriverRole::Scene,
     "USB HDR Camera",
     "USB\\VID_10BB&PID_2B08",
     "scene_10bb_2b08",
     "usb_hdr_camera_(composite_parent).inf",
     "前视相机 10BB:2B08",
     "3.1.0.0"},
    {0x0C45,
     0x6366,
     CameraDriverRole::Eye,
     "USB 2.0 Camera",
     "USB\\VID_0C45&PID_6366",
     "eye_0c45_6366",
     "usb_2.0_camera_(composite_parent).inf",
     "Lite 近眼相机 0C45:6366",
     "3.1.0.0"},
    {0x0BDE,
     0x8076,
     CameraDriverRole::Eye,
     "USB Camera",
     "USB\\VID_0BDE&PID_8076",
     "eye_0bde_8076",
     "usb_camera_(composite_parent).inf",
     "近眼相机 0BDE:8076",
     "3.1.0.0"},
}};

inline constexpr std::string_view kCameraDriverInstallerSha256 =
    "07e8bf040b9971b449efb360e19f1163ee772c8810a0d06fa522cc310b5c57d9";

[[nodiscard]] constexpr const CameraDriverPackage *cameraDriverPackageFor(int vid, int pid) noexcept {
  for (const CameraDriverPackage &package : kCameraDriverPackages) {
    if (package.vid == vid && package.pid == pid) {
      return &package;
    }
  }
  return nullptr;
}

namespace detail {

[[nodiscard]] constexpr char upperAscii(char value) noexcept {
  return value >= 'a' && value <= 'z' ? static_cast<char>(value - ('a' - 'A')) : value;
}

[[nodiscard]] constexpr bool startsWithIgnoreAsciiCase(
    std::string_view value,
    std::string_view prefix) noexcept {
  if (value.size() < prefix.size()) {
    return false;
  }
  for (std::size_t index = 0; index < prefix.size(); ++index) {
    if (upperAscii(value[index]) != upperAscii(prefix[index])) {
      return false;
    }
  }
  return true;
}

[[nodiscard]] constexpr bool containsIgnoreAsciiCase(
    std::string_view value,
    std::string_view needle) noexcept {
  if (needle.empty()) {
    return true;
  }
  if (needle.size() > value.size()) {
    return false;
  }
  for (std::size_t start = 0; start <= value.size() - needle.size(); ++start) {
    if (startsWithIgnoreAsciiCase(value.substr(start), needle)) {
      return true;
    }
  }
  return false;
}

}  // namespace detail

[[nodiscard]] constexpr bool isCompositeParentInstance(std::string_view instanceId) noexcept {
  return detail::startsWithIgnoreAsciiCase(instanceId, "USB\\VID_") &&
         detail::containsIgnoreAsciiCase(instanceId, "&PID_") &&
         !detail::containsIgnoreAsciiCase(instanceId, "&MI_");
}

}  // namespace etcap
