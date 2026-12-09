#pragma once
#include "native_camera_recovery_policy.h"
#include <windows.h>
#include <setupapi.h>

namespace etcap::native_recovery {
struct Device {
  std::wstring instanceId, service, description, className;
  Identity identity;
  std::vector<std::wstring> hardwareIds, compatibleIds;
  NodeKind kind = NodeKind::Unsupported;
};
struct Enumeration { bool complete = false; std::wstring error; std::vector<Device> devices; };
struct DeviceSet {
  HDEVINFO handle = INVALID_HANDLE_VALUE;
  DeviceSet();
  ~DeviceSet();
  DeviceSet(const DeviceSet &) = delete;
  DeviceSet &operator=(const DeviceSet &) = delete;
};
// Both discovery and the elevated write boundary use this present-only reader.
bool readDevice(HDEVINFO set, SP_DEVINFO_DATA &data, Device &device, std::wstring &error);
bool openPresent(DeviceSet &set, const std::wstring &instance, SP_DEVINFO_DATA &data, Device &device, std::wstring &error);
Enumeration enumerate();
}
