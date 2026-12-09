#include "native_camera_recovery_windows.h"
#include <newdev.h>
#include <algorithm>
#include <iostream>

using namespace etcap::native_recovery;
namespace {
bool administrator() {
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
  TOKEN_ELEVATION elevation{}; DWORD bytes = 0;
  const bool elevated = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &bytes) && elevation.TokenIsElevated;
  CloseHandle(token); return elevated;
}
std::wstring inboxInf(NodeKind kind) {
  wchar_t windows[MAX_PATH]{};
  const auto length = GetSystemWindowsDirectoryW(windows, MAX_PATH);
  if (!length || length >= MAX_PATH) return {};
  return std::wstring(windows) + L"\\INF\\" + (kind == NodeKind::Composite ? L"usb.inf" : L"usbvideo.inf");
}
// Validate the actual decorated DDInstall.Services association, not a display label.
// Unknown Include/Needs service chains fail closed rather than guessing a service.
bool expectedService(HINF inf, const wchar_t *section, const wchar_t *expected) {
  wchar_t actual[256]{};
  if (!SetupDiGetActualSectionToInstallW(inf, section, actual, 256, nullptr, nullptr)) return false;
  const auto services = std::wstring(actual) + L".Services";
  INFCONTEXT context{};
  if (SetupFindFirstLineW(inf, services.c_str(), L"Include", &context) ||
      SetupFindFirstLineW(inf, services.c_str(), L"Needs", &context)) return false;
  if (!SetupFindFirstLineW(inf, services.c_str(), L"AddService", &context)) return false;
  unsigned associations = 0;
  do {
    wchar_t service[256]{}; int flags = 0;
    if (!SetupGetStringFieldW(&context, 1, service, 256, nullptr) || !SetupGetIntField(&context, 2, &flags)) return false;
    if (flags & 2) {
      if (upper(service) != upper(expected)) return false;
      ++associations;
    }
  } while (SetupFindNextMatchLineW(&context, L"AddService", &context));
  return associations == 1;
}
Outcome restore(const std::wstring &instance) {
  DeviceSet set; SP_DEVINFO_DATA data{}; Device device; std::wstring error;
  if (!openPresent(set, instance, data, device, error)) return Outcome::DeviceChanged;
  if (device.kind == NodeKind::Unsupported) return Outcome::NoCompatibleDriver;
  const auto expected = device.kind == NodeKind::Composite ? L"usbccgp" : L"usbvideo";
  if (upper(device.service) == upper(expected)) return Outcome::AlreadyNative;
  if (!legacyService(device.service)) return Outcome::DeviceChanged;
  const auto path = inboxInf(device.kind);
  if (path.empty() || path.size() >= MAX_PATH) return Outcome::NoCompatibleDriver;
  SP_DEVINSTALL_PARAMS_W params{}; params.cbSize = sizeof(params);
  if (!SetupDiGetDeviceInstallParamsW(set.handle, &data, &params)) return Outcome::Failed;
  // Compatible search must not be filtered to the existing legacy setup class.
  params.Flags &= ~DI_COMPAT_FROM_CLASS;
  params.Flags |= DI_ENUMSINGLEINF | DI_QUIETINSTALL;
  params.FlagsEx &= ~(DI_FLAGSEX_USECLASSFORCOMPAT | DI_FLAGSEX_INSTALLEDDRIVER);
  params.FlagsEx |= DI_FLAGSEX_ALLOWEXCLUDEDDRVS;
  wcscpy_s(params.DriverPath, path.c_str());
  if (!SetupDiSetDeviceInstallParamsW(set.handle, &data, &params) ||
      !SetupDiBuildDriverInfoList(set.handle, &data, SPDIT_COMPATDRIVER)) return Outcome::NoCompatibleDriver;
  Outcome outcome = Outcome::NoCompatibleDriver;
  for (DWORD n = 0;; ++n) {
    SP_DRVINFO_DATA_W driver{}; driver.cbSize = sizeof(driver);
    if (!SetupDiEnumDriverInfoW(set.handle, &data, SPDIT_COMPATDRIVER, n, &driver)) break;
    if (upper(driver.ProviderName) != L"MICROSOFT") continue;
    DWORD bytes = 0;
    SetupDiGetDriverInfoDetailW(set.handle, &data, &driver, nullptr, 0, &bytes);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || bytes < sizeof(SP_DRVINFO_DETAIL_DATA_W) || bytes > 65536) continue;
    std::vector<unsigned char> buffer(bytes, 0);
    auto *detail = reinterpret_cast<SP_DRVINFO_DETAIL_DATA_W *>(buffer.data()); detail->cbSize = sizeof(*detail);
    if (!SetupDiGetDriverInfoDetailW(set.handle, &data, &driver, detail, bytes, nullptr) || upper(detail->InfFileName) != upper(path)) continue;
    const auto inf = SetupOpenInfFileW(path.c_str(), nullptr, INF_STYLE_WIN4, nullptr);
    if (inf == INVALID_HANDLE_VALUE) continue;
    INFCONTEXT version{}; wchar_t provider[256]{};
    const bool trusted = SetupFindFirstLineW(inf, L"Version", L"Provider", &version) &&
        SetupGetStringFieldW(&version, 1, provider, 256, nullptr) && upper(provider) == L"MICROSOFT" &&
        expectedService(inf, detail->SectionName, expected);
    SetupCloseInfFile(inf);
    if (!trusted) continue;
    Device fresh;
    if (!readDevice(set.handle, data, fresh, error) || upper(fresh.instanceId) != upper(instance) ||
        fresh.kind != device.kind || fresh.hardwareIds != device.hardwareIds || fresh.compatibleIds != device.compatibleIds ||
        !legacyService(fresh.service)) { outcome = Outcome::DeviceChanged; break; }
    BOOL reboot = FALSE;
    // The explicit candidate is from SPDIT_COMPATDRIVER; flags=0 never forces an incompatible driver.
    if (!DiInstallDevice(nullptr, set.handle, &data, &driver, 0, &reboot)) {
      outcome = GetLastError() == ERROR_NO_SUCH_DEVINST ? Outcome::DeviceChanged : Outcome::Failed;
    } else if (reboot) {
      outcome = Outcome::NeedsRestart;
    } else {
      DeviceSet after; SP_DEVINFO_DATA afterData{}; Device actual;
      outcome = openPresent(after, instance, afterData, actual, error) && upper(actual.service) == upper(expected)
          ? Outcome::Rebound : Outcome::Failed;
    }
    break;
  }
  SetupDiDestroyDriverInfoList(set.handle, &data, SPDIT_COMPATDRIVER);
  return outcome;
}
}
int wmain(int argc, wchar_t **argv) {
  if (!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32)) return 6;
  std::vector<std::wstring> args, targets;
  for (int n = 1; n < argc; ++n) args.emplace_back(argv[n]);
  if (!parseRequest(args, targets)) { std::wcerr << L"Invalid request: --restore requires 1..8 distinct exact supported USB instance IDs.\n"; return 2; }
  if (!administrator()) { std::wcerr << L"Explicit administrator authorization is required; no changes made.\n"; return 5; }
  // Also serialize direct authorized invocations; the client lock has a distinct name to avoid deadlock.
  const auto mutex = CreateMutexW(nullptr, FALSE, L"Global\\XDCLAB.NativeCameraRecovery.Install.v1");
  if (!mutex) return 6;
  const auto acquired = WaitForSingleObject(mutex, 5000);
  if (acquired != WAIT_OBJECT_0 && acquired != WAIT_ABANDONED) { CloseHandle(mutex); return 6; }
  std::vector<Outcome> outcomes(targets.size(), Outcome::NotAttempted);
  std::vector<std::size_t> order;
  for (std::size_t n = 0; n < targets.size(); ++n) order.push_back(n);
  std::stable_sort(order.begin(), order.end(), [&](auto a, auto b) {
    Identity first, second; parseIdentity(targets[a], first); parseIdentity(targets[b], second);
    return !first.interfaceNode && second.interfaceNode;
  });
  for (const auto index : order) {
    try { outcomes[index] = restore(targets[index]); }
    catch (...) { outcomes[index] = Outcome::Failed; }
  }
  // No arbitrary result path/file: one marked DWORD carries ordered per-target summaries.
  ReleaseMutex(mutex); CloseHandle(mutex);
  ExitProcess(encode(outcomes));
}
