#include "native_camera_recovery_client.h"
#include <QtCore/QCoreApplication>
#include <QtCore/QFile>
#include <QtCore/QProcess>
#include <QtCore/QTemporaryDir>
#include <QtCore/QElapsedTimer>
#include <windows.h>
#include <iostream>

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  const QString id = QStringLiteral("USB\\VID_10BB&PID_2B08\\TEST");
  if (app.arguments().contains(QStringLiteral("--guard-child"))) {
    // A worker waits on the named client lock: destroying its future must not wait for it.
    HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\XDCLAB.NativeCameraRecovery.Client.v1");
    if (!mutex || WaitForSingleObject(mutex, 1000) != WAIT_OBJECT_0) return 1;
    QElapsedTimer elapsed; elapsed.start();
    { auto abandonedFuture = etcap::startNativeCameraRecovery({id}); }
    const bool nonblocking = elapsed.elapsed() < 250;
    ReleaseMutex(mutex); CloseHandle(mutex);
    std::cout << "future destruction nonblocking=" << nonblocking << '\n';
    const auto result = etcap::startNativeCameraRecovery({id}).get();
    std::cout << result.error.toStdString() << '\n';
    const QString expectedError = app.arguments().value(2);
    return nonblocking && !expectedError.isEmpty() && result.error.contains(expectedError) &&
        !result.canceled && result.outcomes.size() == 1 &&
        result.outcomes[0] == etcap::NativeCameraRecoveryOutcome::NotAttempted ? 0 : 1;
  }
  int failures = 0;
  auto check = [&](bool pass, const char *name) { std::cout << (pass ? "PASS: " : "FAIL: ") << name << '\n'; if (!pass) ++failures; };
  for (const auto &ids : std::vector<QStringList>{{}, {id, id.toLower()}, {QStringLiteral("--force")}}) {
    auto future = etcap::startNativeCameraRecovery(ids);
    check(future.wait_for(std::chrono::seconds(0)) == std::future_status::ready && !future.get().error.isEmpty(), "invalid client request never launches");
  }
  const auto helper = app.applicationDirPath() + QStringLiteral("/camera_driver_restore.exe");
  auto invoke = [&](const QStringList &arguments, int expected) {
    QProcess process; process.start(helper, arguments);
    const bool finished = process.waitForFinished(10000);
    std::cout << process.readAllStandardError().constData();
    return finished && process.exitStatus() == QProcess::NormalExit && process.exitCode() == expected;
  };
  check(invoke({}, 2), "helper empty CLI rejected");
  check(invoke({QStringLiteral("--restore"), id, id.toLower()}, 2), "helper duplicate IDs rejected");
  check(invoke({QStringLiteral("--restore"), id, QStringLiteral("--force")}, 2), "helper unknown flag rejected");
  check(invoke({QStringLiteral("--restore"), QStringLiteral("USB\\VID_0BDE&PID_B740\\TEST")}, 2), "helper unsupported pair rejected");
  HANDLE token = nullptr; TOKEN_ELEVATION elevation{}; DWORD bytes = 0;
  const bool known = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) &&
      GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &bytes);
  if (token) CloseHandle(token);
  if (known && !elevation.TokenIsElevated) check(invoke({QStringLiteral("--restore"), id}, 5), "nonadmin valid request cannot mutate");
  else std::cout << "SKIP: nonadmin valid request (test token elevated/unknown); no valid elevated CLI invoked\n";
  QTemporaryDir sandbox;
  const auto copy = sandbox.filePath(QStringLiteral("safety.exe"));
  check(sandbox.isValid() && QFile::copy(app.applicationFilePath(), copy), "isolated client executable copied");
  auto child = [&](const QString &expectedError) {
    QProcess process; process.start(copy, {QStringLiteral("--guard-child"), expectedError});
    const bool finished = process.waitForFinished(10000);
    std::cout << process.readAllStandardOutput().constData() << process.readAllStandardError().constData();
    return finished && process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
  };
  check(child(QStringLiteral("Cannot securely open camera_driver_restore.exe")),
        "fixed app path missing helper fails without UAC");
  QFile fake(sandbox.filePath(QStringLiteral("camera_driver_restore.exe")));
  check(fake.open(QIODevice::WriteOnly) && fake.write("untrusted-helper") == 16, "tampered helper fixture"); fake.close();
  check(child(QStringLiteral("Recovery helper SHA256 mismatch")),
        "pinned digest mismatch fails without UAC");
  // Read-only live diagnostic; never an install success claim.
  const auto devices = etcap::enumerateNativeCameraRecoveryDevices();
  std::cout << "READ-ONLY enumeration complete=" << devices.complete << " targets=" << devices.devices.size()
            << " error=" << devices.error.toStdString() << '\n';
  for (const auto &device : devices.devices) check(device.blocksNativeDirectShow && !device.instanceId.isEmpty() && !device.serviceName.isEmpty(), "read-only target diagnostic filled");
  return failures ? 1 : 0;
}
