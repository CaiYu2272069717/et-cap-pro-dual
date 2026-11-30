#include "camera_driver_policy.h"

int main() {
  using etcap::cameraDriverPackageFor;

  const auto sceneNew = cameraDriverPackageFor(0x0EDC, 0x2B10);
  const auto sceneOld = cameraDriverPackageFor(0x10BB, 0x2B08);
  const auto liteEye = cameraDriverPackageFor(0x0C45, 0x6366);
  const auto eye = cameraDriverPackageFor(0x0BDE, 0x8076);
  if (!sceneNew || sceneNew->directory != "scene_0edc_2b10") return 1;
  if (!sceneOld || sceneOld->directory != "scene_10bb_2b08") return 2;
  if (!eye || eye->directory != "eye_0bde_8076") return 3;
  if (!liteEye || liteEye->directory != "eye_0c45_6366") return 15;
  if (liteEye->role != etcap::CameraDriverRole::Eye ||
      liteEye->expectedDeviceName != "USB 2.0 Camera") return 18;
  if (sceneNew->hardwareId != "USB\\VID_0EDC&PID_2B10" ||
      sceneNew->infName != "usb_camera_(composite_parent).inf") return 12;
  if (sceneOld->hardwareId != "USB\\VID_10BB&PID_2B08" ||
      sceneOld->infName != "usb_hdr_camera_(composite_parent).inf") return 13;
  if (eye->hardwareId != "USB\\VID_0BDE&PID_8076" ||
      eye->infName != "usb_camera_(composite_parent).inf") return 14;
  if (liteEye->hardwareId != "USB\\VID_0C45&PID_6366" ||
      liteEye->infName != "usb_2.0_camera_(composite_parent).inf") return 16;
  if (sceneNew->driverVersion != "3.0.7.0") return 9;
  if (sceneOld->driverVersion != "3.1.0.0") return 10;
  if (eye->driverVersion != "3.1.0.0") return 11;
  if (liteEye->driverVersion != "3.1.0.0") return 17;
  if (cameraDriverPackageFor(0x046D, 0x082D)) return 4;
  if (!etcap::isCompositeParentInstance("USB\\VID_0BDE&PID_8076\\ABC")) return 5;
  if (etcap::isCompositeParentInstance("USB\\VID_0BDE&PID_8076&MI_00\\ABC")) return 6;
  if (etcap::isCompositeParentInstance("usb\\vid_0bde&pid_8076&mi_01\\abc")) return 7;
  if (etcap::kCameraDriverPackages.size() != 4) return 8;
  return 0;
}
