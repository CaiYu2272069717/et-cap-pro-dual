#include "xdc_app_entry.h"

#include <cstdlib>
#include <iostream>
#include <thread>

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QEventLoop>
#include <QtCore/QFile>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimer>

namespace {

void require(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

QString createXdc(QTemporaryDir &directory, const QString &name = QStringLiteral("recording.xdc")) {
  const QString path = directory.filePath(name);
  QFile file(path);
  require(file.open(QIODevice::WriteOnly), "temporary XDC must open");
  require(file.write("XDC1") == 4, "temporary XDC must write");
  file.close();
  return QDir::toNativeSeparators(QFileInfo(path).canonicalFilePath());
}

void testArgumentParsing() {
  QTemporaryDir directory;
  require(directory.isValid(), "temporary directory must be valid");
  const QString lower = createXdc(directory);
  const QString upper = createXdc(directory, QStringLiteral("UPPER.XDC"));

  const auto none = etcap::xdcPathFromArguments({QStringLiteral("cap.exe"), QStringLiteral("--demo")});
  require(none.isValid() && !none.hasPath(), "demo switch alone must not claim a path");
  const auto supportCode = etcap::xdcPathFromArguments(
      {QStringLiteral("cap.exe"), QStringLiteral("--support-machine-code")});
  require(supportCode.isValid() && !supportCode.hasPath(),
          "support machine-code switch must not claim an XDC path");
  const auto licenseOnly = etcap::xdcPathFromArguments(
      {QStringLiteral("cap.exe"), QStringLiteral("--license-file"),
       QStringLiteral("C:/licenses/customer.json")});
  require(licenseOnly.isValid() && !licenseOnly.hasPath(),
          "license path must not be treated as an XDC path");
  const auto inlineLicense = etcap::xdcPathFromArguments(
      {QStringLiteral("cap.exe"),
       QStringLiteral("--license-file=C:/licenses/customer.json"), lower});
  require(inlineLicense.isValid() && inlineLicense.path == lower,
          "inline license option must coexist with one XDC path");
  const auto missingLicensePath = etcap::xdcPathFromArguments(
      {QStringLiteral("cap.exe"), QStringLiteral("--license-file")});
  require(!missingLicensePath.isValid(),
          "license option without a path must be rejected");
  require(!etcap::xdcPathFromArguments(
               {QStringLiteral("cap.exe"), QStringLiteral("--license-file=")})
               .isValid(),
          "empty inline license path must be rejected");
  require(!etcap::xdcPathFromArguments(
               {QStringLiteral("cap.exe"), QStringLiteral("--license-file"),
                QStringLiteral("   ")})
               .isValid(),
          "whitespace license path must be rejected");
  require(!etcap::xdcPathFromArguments(
               {QStringLiteral("cap.exe"),
                QStringLiteral("--license-file=first.json"),
                QStringLiteral("--license-file"),
                QStringLiteral("second.json")})
               .isValid(),
          "duplicate license options must be rejected");
  require(!etcap::xdcPathFromArguments(
               {QStringLiteral("cap.exe"), QStringLiteral("--license-file"),
                QStringLiteral("--demo")})
               .isValid(),
          "an option must not be consumed as a license path");
  const auto one = etcap::xdcPathFromArguments({QStringLiteral("cap.exe"), lower});
  require(one.isValid() && one.path == lower, "one local XDC path must parse");
  const auto upperResult = etcap::xdcPathFromArguments({QStringLiteral("cap.exe"), upper});
  require(upperResult.isValid() && upperResult.path == upper, "uppercase XDC suffix must parse");
  const auto two = etcap::xdcPathFromArguments({QStringLiteral("cap.exe"), lower, upper});
  require(!two.isValid(), "two paths must be rejected");
  const auto folder = etcap::xdcPathFromArguments({QStringLiteral("cap.exe"), directory.path()});
  require(!folder.isValid(), "directory must be rejected");
  const auto wrong = etcap::xdcPathFromArguments({QStringLiteral("cap.exe"), directory.filePath("bad.mp4")});
  require(!wrong.isValid(), "wrong suffix must be rejected");
}

void testOpenCommand() {
  const QString command = etcap::xdcWindowsOpenCommand(QStringLiteral("C:/XDCLAB CAP/et_cap.exe"));
  require(command == QStringLiteral("\"C:\\XDCLAB CAP\\et_cap.exe\" \"%1\""),
          "Windows open command must quote executable and file placeholder");
}

void testLocalForwarding() {
  QTemporaryDir directory;
  require(directory.isValid(), "temporary directory must be valid");
  const QString path = createXdc(directory);
  const QString serverName = QStringLiteral("XDCLAB-CAP-XDC-test-%1").arg(QCoreApplication::applicationPid());
  etcap::XdcSingleInstanceEndpoint primary(serverName);
  QString received;
  QEventLoop receivedLoop;
  QString error;
  require(primary.listen([&received, &receivedLoop](const QString &value) {
            received = value;
            receivedLoop.quit();
          }, &error),
          "test primary endpoint must listen");

  bool forwarded = false;
  QString forwardError;
  std::thread sender([&] {
    etcap::XdcSingleInstanceEndpoint secondary(serverName);
    forwarded = secondary.forwardToPrimary(path, &forwardError);
  });
  if (received.isEmpty()) {
    QTimer::singleShot(1500, &receivedLoop, &QEventLoop::quit);
    receivedLoop.exec();
  }
  sender.join();
  if (!forwarded) {
    std::cerr << "forward error: " << forwardError.toStdString() << '\n';
  }
  require(forwarded, "secondary must forward to primary");
  require(received == path, "primary callback must receive exact canonical path once");
  primary.close();
}

void testRacingSecondaryRetriesAfterListenLoss() {
  QTemporaryDir directory;
  require(directory.isValid(), "temporary directory must be valid");
  const QString path = createXdc(directory);
  const QString serverName =
      QStringLiteral("XDCLAB-CAP-XDC-race-test-%1").arg(QCoreApplication::applicationPid());
  etcap::XdcSingleInstanceEndpoint contender(serverName);
  QString error;
  require(!contender.forwardToPrimary(path, &error) && error.isEmpty(),
          "both racing starters may initially observe no primary");

  etcap::XdcSingleInstanceEndpoint winner(serverName);
  QString received;
  QEventLoop receivedLoop;
  require(winner.listen([&](const QString &value) {
            received = value;
            receivedLoop.quit();
          }, &error),
          "one racing starter must atomically win the listener");
  require(!contender.listen({}, &error),
          "the other racing starter must lose the listener without stealing it");

  bool forwarded = false;
  QString forwardError;
  std::thread sender([&] { forwarded = contender.forwardToPrimaryWithRetry(path, &forwardError); });
  QTimer::singleShot(1500, &receivedLoop, &QEventLoop::quit);
  receivedLoop.exec();
  sender.join();
  require(forwarded, "the listen loser must succeed when it retries forwarding");
  require(forwardError.isEmpty(), "successful racing retry must not report an error");
  require(received == path, "the listener winner must receive the racing XDC path once");
  winner.close();
}

void testRetryWaitsForAPreemptedWinnerToStartListening() {
  QTemporaryDir directory;
  require(directory.isValid(), "temporary directory must be valid");
  const QString path = createXdc(directory);
  const QString serverName =
      QStringLiteral("XDCLAB-CAP-XDC-delayed-test-%1").arg(QCoreApplication::applicationPid());
  etcap::XdcSingleInstanceEndpoint winner(serverName);
  etcap::XdcSingleInstanceEndpoint secondary(serverName);
  QString received;
  QEventLoop receivedLoop;
  bool forwarded = false;
  QString forwardError;
  std::thread sender([&] {
    forwarded = secondary.forwardToPrimaryWithRetry(path, &forwardError);
  });
  QTimer::singleShot(350, [&] {
    QString listenError;
    require(winner.listen([&](const QString &value) {
              received = value;
              receivedLoop.quit();
            }, &listenError),
            "the preempted winner must eventually start its listener");
  });
  QTimer::singleShot(2500, &receivedLoop, &QEventLoop::quit);
  receivedLoop.exec();
  sender.join();
  require(forwarded, "the secondary must retry until the delayed listener is ready");
  require(forwardError.isEmpty(), "a successful delayed retry must not report an error");
  require(received == path, "the delayed listener must receive the XDC path once");
  winner.close();
}

} // namespace

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  testArgumentParsing();
  testOpenCommand();
  testLocalForwarding();
  testRacingSecondaryRetriesAfterListenLoss();
  testRetryWaitsForAPreemptedWinnerToStartListening();
  std::cout << "xdc app entry tests passed\n";
  return 0;
}
