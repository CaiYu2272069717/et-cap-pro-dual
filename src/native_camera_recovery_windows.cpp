#include "native_camera_recovery_windows.h"
#include <cfgmgr32.h>

namespace etcap::native_recovery {
namespace {
bool property(HDEVINFO set, SP_DEVINFO_DATA &data, DWORD key, DWORD expectedType,
              std::vector<std::wstring> &strings, bool optional, std::wstring &error) {
  strings.clear();
  DWORD bytes = 0, type = 0;
  SetupDiGetDeviceRegistryPropertyW(set, &data, key, &type, nullptr, 0, &bytes);
  const auto code = GetLastError();
  if (code == ERROR_INVALID_DATA && optional) return true;
  if (code != ERROR_INSUFFICIENT_BUFFER || !bytes || bytes > 65536 || bytes % sizeof(wchar_t)) {
    error = L"Cannot read live USB property (" + std::to_wstring(code) + L")"; return false;
  }
  std::vector<wchar_t> buffer(bytes / sizeof(wchar_t) + 2, 0);
  if (!SetupDiGetDeviceRegistryPropertyW(set, &data, key, &type, reinterpret_cast<PBYTE>(buffer.data()), bytes, nullptr) || type != expectedType) {
    error = L"Live USB property changed or has an invalid type"; return false;
  }
  const auto limit = bytes / sizeof(wchar_t);
  if (!limit || buffer[limit - 1] != 0) { error = L"Malformed live USB property"; return false; }
  for (std::size_t n = 0; n < limit && buffer[n];) {
    std::wstring s(buffer.data() + n); strings.push_back(s); n += s.size() + 1;
    if (expectedType == REG_SZ) break;
  }
  return true;
}
bool scalar(HDEVINFO set, SP_DEVINFO_DATA &data, DWORD key, std::wstring &value, bool optional, std::wstring &error) {
  std::vector<std::wstring> strings;
  if (!property(set, data, key, REG_SZ, strings, optional, error)) return false;
  value = strings.empty() ? L"" : strings.front(); return true;
}
}
DeviceSet::DeviceSet() : handle(SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT)) {}
DeviceSet::~DeviceSet() { if (handle != INVALID_HANDLE_VALUE) SetupDiDestroyDeviceInfoList(handle); }

bool readDevice(HDEVINFO set, SP_DEVINFO_DATA &data, Device &device, std::wstring &error) {
  device = {}; error.clear();
  wchar_t instance[256]{};
  if (!SetupDiGetDeviceInstanceIdW(set, &data, instance, 256, nullptr) || !parseIdentity(instance, device.identity)) {
    error = L"Not an exact supported USB instance"; return false;
  }
  ULONG status = 0, problem = 0;
  DEVINST live = 0;
  if (CM_Locate_DevNodeW(&live, instance, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS || live != data.DevInst ||
      CM_Get_DevNode_Status(&status, &problem, live, 0) != CR_SUCCESS) {
    error = L"USB device is no longer present"; return false;
  }
  device.instanceId = instance;
  if (!scalar(set, data, SPDRP_SERVICE, device.service, true, error) ||
      !property(set, data, SPDRP_HARDWAREID, REG_MULTI_SZ, device.hardwareIds, false, error) ||
      !property(set, data, SPDRP_COMPATIBLEIDS, REG_MULTI_SZ, device.compatibleIds, true, error)) return false;
  // A USB-looking name alone is not sufficient: the live hardware IDs must agree.
  bool hardwareMatches = false;
  for (const auto &s : device.hardwareIds) {
    Identity hardware;
    if (parseIdentity(s + L"\\CHECK", hardware) && hardware.vid == device.identity.vid &&
        hardware.pid == device.identity.pid && hardware.interfaceNode == device.identity.interfaceNode) hardwareMatches = true;
  }
  if (!hardwareMatches) { error = L"Live USB hardware identity does not match instance"; return false; }
  device.kind = nodeKind(device.identity, device.compatibleIds);
  std::wstring ignored;
  scalar(set, data, SPDRP_DEVICEDESC, device.description, true, ignored);
  scalar(set, data, SPDRP_CLASS, device.className, true, ignored);
  // Re-read identity/status after property reads to fail closed on unplug/replug.
  wchar_t finalInstance[256]{};
  if (!SetupDiGetDeviceInstanceIdW(set, &data, finalInstance, 256, nullptr) || upper(finalInstance) != upper(device.instanceId) ||
      CM_Locate_DevNodeW(&live, finalInstance, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS || live != data.DevInst ||
      CM_Get_DevNode_Status(&status, &problem, live, 0) != CR_SUCCESS) {
    error = L"USB device changed during inspection"; return false;
  }
  return true;
}
bool openPresent(DeviceSet &set, const std::wstring &instance, SP_DEVINFO_DATA &data, Device &device, std::wstring &error) {
  Identity identity;
  if (!parseIdentity(instance, identity) || set.handle == INVALID_HANDLE_VALUE) { error = L"Invalid supported USB request or enumeration failed"; return false; }
  // Enumerate the DIGCF_PRESENT set instead of opening an arbitrary phantom instance.
  for (DWORD n = 0;; ++n) {
    data = {}; data.cbSize = sizeof(data);
    if (!SetupDiEnumDeviceInfo(set.handle, n, &data)) {
      error = GetLastError() == ERROR_NO_MORE_ITEMS ? L"Requested USB instance is not present" : L"Present USB enumeration failed";
      return false;
    }
    wchar_t candidate[256]{};
    if (!SetupDiGetDeviceInstanceIdW(set.handle, &data, candidate, 256, nullptr)) continue;
    if (upper(candidate) == upper(instance)) return readDevice(set.handle, data, device, error);
  }
}
Enumeration enumerate() {
  Enumeration result;
  DeviceSet set;
  if (set.handle == INVALID_HANDLE_VALUE) { result.error = L"Cannot enumerate present USB devices"; return result; }
  for (DWORD n = 0;; ++n) {
    SP_DEVINFO_DATA data{}; data.cbSize = sizeof(data);
    if (!SetupDiEnumDeviceInfo(set.handle, n, &data)) {
      result.complete = GetLastError() == ERROR_NO_MORE_ITEMS;
      if (!result.complete) result.error = L"Present USB enumeration incomplete";
      return result;
    }
    wchar_t instance[256]{}; Identity identity;
    if (!SetupDiGetDeviceInstanceIdW(set.handle, &data, instance, 256, nullptr)) { result.error = L"Cannot read USB instance identity"; return result; }
    if (!parseIdentity(instance, identity)) continue;
    Device device; std::wstring error;
    if (!readDevice(set.handle, data, device, error)) { result.error = error; return result; }
    if (legacyService(device.service)) {
      // Retain blocked but unsupported nodes for an explainable NoCompatibleDriver result.
      result.devices.push_back(std::move(device));
    }
  }
}
}
