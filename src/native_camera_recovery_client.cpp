#include "native_camera_recovery_client.h"
#include "native_camera_recovery_policy.h"
#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <algorithm>
#include <thread>
#ifdef _WIN32
#include "native_camera_recovery_windows.h"
#include "native_camera_recovery_hash.h"
#include <shellapi.h>
#include <objbase.h>
#endif

namespace etcap {
CameraDriverEnumerationResult enumerateNativeCameraRecoveryDevices() {
  CameraDriverEnumerationResult result;
#ifdef _WIN32
  const auto native = native_recovery::enumerate();
  result.complete = native.complete; result.error = QString::fromStdWString(native.error);
  for (const auto &item : native.devices) {
    CameraDriverDeviceInfo device;
    device.instanceId = QString::fromStdWString(item.instanceId);
    device.vid = item.identity.vid; device.pid = item.identity.pid;
    device.serviceName = QString::fromStdWString(item.service);
    device.className = QString::fromStdWString(item.className);
    device.description = QString::fromStdWString(item.description);
    if (item.kind == native_recovery::NodeKind::Unsupported) device.description += QStringLiteral(" (no supported inbox-compatible USB node)");
    device.libusbKActive = native_recovery::upper(item.service) == L"LIBUSBK";
    device.blocksNativeDirectShow = true;
    result.devices.push_back(std::move(device));
  }
#else
  result.error = QStringLiteral("Native camera recovery is supported only on Windows x64.");
#endif
  return result;
}
namespace {
#ifdef _WIN32
struct Handle {
  HANDLE value = INVALID_HANDLE_VALUE;
  ~Handle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
};

// A read-locked executable alone does not pin the path of its containing
// directories. Reject aliases/reparse points and hold ancestors against rename
// until runas has opened the pinned executable.
struct DirectoryLocks {
  std::vector<HANDLE> handles;
  ~DirectoryLocks() {
    for (HANDLE handle : handles) {
      if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
    }
  }
  bool acquire(const std::wstring &file) {
    if (file.size() < 4 || file[1] != L':' || file[2] != L'\\' ||
        GetDriveTypeW(file.substr(0, 3).c_str()) != DRIVE_FIXED) {
      return false;
    }
    handles.reserve(static_cast<std::size_t>(std::count(file.begin(), file.end(), L'\\')));
    for (auto end = file.find(L'\\', 3); end != std::wstring::npos; end = file.find(L'\\', end + 1)) {
      const auto directory = file.substr(0, end);
      const HANDLE handle = CreateFileW(directory.c_str(), FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES,
                                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                                        nullptr, OPEN_EXISTING,
                                        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
      handles.push_back(handle);
      BY_HANDLE_FILE_INFORMATION info{};
      if (handle == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(handle, &info) ||
          !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
          (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
        return false;
      }
    }
    return true;
  }
};

NativeCameraRecoveryResult run(std::wstring helper, const std::vector<std::wstring> &ids) {
  NativeCameraRecoveryResult result;
  result.outcomes.assign(ids.size(), NativeCameraRecoveryOutcome::NotAttempted);
  Handle mutex{CreateMutexW(nullptr, FALSE, L"Local\\XDCLAB.NativeCameraRecovery.Client.v1")};
  if (!mutex.value) { result.error = QStringLiteral("Cannot serialize recovery requests."); return result; }
  const auto acquired = WaitForSingleObject(mutex.value, 5000);
  if (acquired != WAIT_OBJECT_0 && acquired != WAIT_ABANDONED) { result.error = QStringLiteral("Cannot serialize recovery requests."); return result; }
  struct Unlock { HANDLE mutex; ~Unlock() { ReleaseMutex(mutex); } } unlock{mutex.value};
  std::replace(helper.begin(), helper.end(), L'/', L'\\');
  DirectoryLocks parents;
  if (!parents.acquire(helper)) {
    result.error = QStringLiteral("请从本机固定磁盘的普通安装目录运行相机驱动恢复工具。");
    return result;
  }
  // Read sharing only denies replacement/write/delete from digest inspection through process exit.
  Handle file{CreateFileW(helper.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                         FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
  if (file.value == INVALID_HANDLE_VALUE) { result.error = QStringLiteral("Cannot securely open camera_driver_restore.exe (%1).").arg(GetLastError()); return result; }
  BY_HANDLE_FILE_INFORMATION info{};
  if (!GetFileInformationByHandle(file.value, &info) || (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))) {
    result.error = QStringLiteral("Recovery helper must be a regular application-owned file."); return result;
  }
  QCryptographicHash hash(QCryptographicHash::Sha256); char bytes[65536]; DWORD read = 0;
  for (;;) {
    if (!ReadFile(file.value, bytes, sizeof(bytes), &read, nullptr)) { result.error = QStringLiteral("Cannot read recovery helper."); return result; }
    if (!read) break;
    hash.addData(QByteArrayView(bytes, read));
  }
  if (hash.result().toHex() != QByteArray(ETCAP_NATIVE_RECOVERY_SHA256)) {
    result.error = QStringLiteral("Recovery helper SHA256 mismatch; reinstall this test build."); return result;
  }
  const auto initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
  if (FAILED(initialized)) { result.error = QStringLiteral("Cannot initialize recovery launch supervision."); return result; }
  struct ComScope { ~ComScope() { CoUninitialize(); } } com;
  std::wstring parameters = L"--restore";
  // Strict parseRequest excludes quotes, whitespace and backslashes in the suffix; literal IDs are safe to quote.
  for (const auto &id : ids) parameters += L" \"" + id + L"\"";
  wchar_t directory[MAX_PATH]{};
  const auto length = GetSystemDirectoryW(directory, MAX_PATH);
  if (!length || length >= MAX_PATH) {
    result.error = QStringLiteral("无法定位 Windows 系统目录，未启动恢复工具。");
    return result;
  }
  SHELLEXECUTEINFOW launch{}; launch.cbSize = sizeof(launch);
  launch.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
  launch.lpVerb = L"runas"; launch.lpFile = helper.c_str(); launch.lpParameters = parameters.c_str();
  launch.lpDirectory = directory; launch.nShow = SW_HIDE;
  if (!ShellExecuteExW(&launch)) {
    const auto code = GetLastError(); result.canceled = code == ERROR_CANCELLED;
    if (!result.canceled) result.error = QStringLiteral("Cannot launch authorized recovery helper (%1).").arg(code);
    return result;
  }
  Handle process{launch.hProcess};
  if (!process.value || process.value == INVALID_HANDLE_VALUE || WaitForSingleObject(process.value, INFINITE) != WAIT_OBJECT_0) {
    result.error = QStringLiteral("Cannot supervise recovery helper."); return result;
  }
  DWORD status = 0; std::vector<native_recovery::Outcome> outcomes;
  if (!GetExitCodeProcess(process.value, &status) || !native_recovery::decode(status, ids.size(), outcomes)) {
    result.error = QStringLiteral("Recovery helper returned an invalid status (%1).").arg(status); return result;
  }
  for (std::size_t n = 0; n < outcomes.size(); ++n) result.outcomes[n] = static_cast<NativeCameraRecoveryOutcome>(outcomes[n]);
  return result;
}
#endif
}
std::future<NativeCameraRecoveryResult> startNativeCameraRecovery(const QStringList &instanceIds) {
  std::promise<NativeCameraRecoveryResult> promise;
  auto future = promise.get_future();
  std::vector<std::wstring> args{L"--restore"}, ids;
  for (const auto &id : instanceIds) args.push_back(id.toStdWString());
  if (!native_recovery::parseRequest(args, ids)) {
    NativeCameraRecoveryResult result; result.error = QStringLiteral("Select 1..8 distinct exact supported USB instances.");
    promise.set_value(std::move(result)); return future;
  }
#ifdef _WIN32
  // Capture the fixed app path on the caller thread; never consult cwd or PATH in the worker.
  const auto helper = (QCoreApplication::applicationDirPath() + QStringLiteral("/camera_driver_restore.exe")).toStdWString();
  try {
    // A promise-backed detached worker (not std::async) makes future destruction nonblocking.
    auto state = std::make_shared<std::promise<NativeCameraRecoveryResult>>(std::move(promise));
    try {
      std::thread([state, helper, ids] {
        try { state->set_value(run(helper, ids)); }
        catch (...) { NativeCameraRecoveryResult result; result.error = QStringLiteral("Recovery supervision failed."); state->set_value(std::move(result)); }
      }).detach();
    } catch (...) { NativeCameraRecoveryResult result; result.error = QStringLiteral("Cannot start recovery supervision."); state->set_value(std::move(result)); }
  } catch (...) { NativeCameraRecoveryResult result; result.error = QStringLiteral("Cannot allocate recovery supervision."); promise.set_value(std::move(result)); }
#else
  NativeCameraRecoveryResult result; result.error = QStringLiteral("Native camera recovery is supported only on Windows x64."); promise.set_value(std::move(result));
#endif
  return future;
}
}
