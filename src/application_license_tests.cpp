#include "application_license.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QDebug>
#include <QtCore/QRegularExpression>
#include <QtCore/QSettings>
#include <QtCore/QTemporaryDir>
#include <QtCore/QUuid>

namespace {

const QByteArray kTestSignature(384, 'S');
const QByteArray kRsaVectorPayload = QByteArray::fromBase64(
    "WERDTEFCIEV5ZVRyYWNraW5nIExpdGUgQkNyeXB0IHRlc3QgdmVjdG9yCg==");
const QByteArray kRsaVectorModulus = QByteArray::fromBase64(
    "0Z/ErfrQeqENj2bgpnn+QZqAVwTa/S1e47pagXL2i86mZ9mZNxYSfVRNn6ms2TWp"
    "F6h0sqBWrA0KAZA/3jPcfWcDMQ8AjHrCjXKOsdBjoGghumpFOez0INTwG5D7A4NxA"
    "uVEOYo+Cqsb6bBHathhxF0c7cwNOmsgHNuUUYGRGspyN1bSXuCA9IIbcN65YEggqY"
    "2QPmoWvDqaPh1ajk3G7V4/uPa/H2Jp6iA21bAPVKrhEcCTsOnF9yZ4vRHyIgqN5B"
    "wipfitAAHDFU/1o/UHD8OsMPMJjdawzwkZAQOy07WioY4Q6xDU6yXjsmIH4BYmvL2"
    "T1kZ+cg3m4yo0ZCWpgTznDBtMuOaCgHl/WElZChNQg7UnHLwNwQhQuVDtbOJwnGiS"
    "z9mMW8vZdcJRi9DNeGsz+vYgHXlnbH8MKnzq1vIQTuCF5UHy+t0f+ER2ucC2o1dB"
    "21RXcSxCTFmThu8C/mLuG7MDY8OA+5b26q7fpZWUAQSClCnuzgF1LaHEMxPl");
const QByteArray kRsaVectorSignature = QByteArray::fromBase64(
    "MtGnD4Ysp7pQiqx9TYshEki8UeFE4TxVV+6oEewe4LvhSq8+8Yd0wVgBn/KlIjP1"
    "TkAU/8ldRvZsyY2pgN5PYv73w0CWxHLBTzFVXKWItgLwQkKTCWNtyjg0kWXbGwSwv"
    "Tr8dTkz8M1JMVp/Gj/9+tjI5V9i+YsKjc6WIVkIN/r7+Gapie6DIx2XguPoahIFy7"
    "3UFRMDAdm2QxgoSqodUHnE4SKz8964n3/uknXQmbL//8PdQixU5BDphGnKwdIf/te"
    "hcyv6pwGPmx8L+/hDNzyh7D/+wSueO2ygzytaQ9r2FXe9PeA6b2oGoto3pmRz+tu5"
    "xJJKrQJQGskEcQbdHWJaXh+YBltORaKebwDvscqech2I73G7R0Hw2dNyUUtH1EjzD"
    "XcVbNLMTiQCdkcILI+q1sB3O8gxXtIe+Y/fDhAQf/+GZXoSHKiYvbqjNM6h3e04ih"
    "03bvCm73cf10jcB9b2lQvyHYIRyw5GfdvMKnKOuwNVnGIDOHxewXASAku/");

QByteArray licenseDocument(const QString &issuedAt,
                           const QString &notBefore,
                           const QString &expiresAt,
                           const QString &machineCode = {}) {
  QJsonObject object;
  object.insert(QStringLiteral("schema"), 1);
  object.insert(QStringLiteral("product"),
                QStringLiteral("XDCLAB Eye Tracking Lite"));
  object.insert(QStringLiteral("license_id"), QStringLiteral("TEST-001"));
  object.insert(QStringLiteral("customer"), QStringLiteral("测试客户"));
  object.insert(QStringLiteral("issued_at_utc"), issuedAt);
  object.insert(QStringLiteral("not_before_utc"), notBefore);
  object.insert(QStringLiteral("expires_at_utc"), expiresAt);
  object.insert(QStringLiteral("machine_code"), machineCode);
  object.insert(QStringLiteral("signature"),
                QString::fromLatin1(kTestSignature.toBase64()));
  return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

etcap::ApplicationLicenseConfiguration testConfiguration(
    const QString &statePath, const QByteArray &document,
    const QString &machineCode = QStringLiteral("AAAA-BBBB-CCCC-DDDD-EEEE-FFFF")) {
  etcap::ApplicationLicenseConfiguration config;
  config.licenseFilePath = QStringLiteral("test-license.json");
  config.clockStateFilePath = statePath;
  config.localMachineCodeOverride = machineCode;
  config.protectClockState = false;
  config.mirrorClockStateInRegistry = false;
  config.licenseDocumentOverrideForTest = document;
  config.signatureVerifierForTest =
      [](const QByteArray &payload, const QByteArray &signature) {
        return payload.startsWith("XDCLAB-OFFLINE-LICENSE-V1\n") &&
               signature == kTestSignature;
      };
  return config;
}

QDateTime utc(const QString &text) {
  return QDateTime::fromString(text, Qt::ISODate).toUTC();
}

QByteArray clockStateDocument(const QDateTime &highWaterUtc) {
  QJsonObject object;
  object.insert(QStringLiteral("schema"), 1);
  object.insert(QStringLiteral("highest_seen_utc"),
                highWaterUtc.toUTC().toString(
                    QStringLiteral("yyyy-MM-dd'T'HH:mm:ss'Z'")));
  return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

} // namespace

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  app.setOrganizationName(QStringLiteral("XDCLAB"));
  app.setApplicationName(QStringLiteral("EyeTrackingLiteLicenseTests"));

  const auto separateLicense = etcap::applicationLicensePathFromArguments(
      {QStringLiteral("app"), QStringLiteral("--license-file"),
       QStringLiteral("C:/licenses/customer.json")});
  const auto inlineLicense = etcap::applicationLicensePathFromArguments(
      {QStringLiteral("app"),
       QStringLiteral("--license-file=D:/license.json")});
  const auto noLicense = etcap::applicationLicensePathFromArguments(
      {QStringLiteral("app")});
  const auto emptyInline = etcap::applicationLicensePathFromArguments(
      {QStringLiteral("app"), QStringLiteral("--license-file=")});
  const auto whitespacePath = etcap::applicationLicensePathFromArguments(
      {QStringLiteral("app"), QStringLiteral("--license-file"),
       QStringLiteral("   ")});
  const auto duplicateLicense = etcap::applicationLicensePathFromArguments(
      {QStringLiteral("app"), QStringLiteral("--license-file=first.json"),
       QStringLiteral("--license-file"), QStringLiteral("second.json")});
  const auto optionAsPath = etcap::applicationLicensePathFromArguments(
      {QStringLiteral("app"), QStringLiteral("--license-file"),
       QStringLiteral("--demo")});
  if (!separateLicense.isValid() ||
      separateLicense.path != QStringLiteral("C:/licenses/customer.json") ||
      !inlineLicense.isValid() ||
      inlineLicense.path != QStringLiteral("D:/license.json") ||
      !noLicense.isValid() || noLicense.hasPath() || emptyInline.isValid() ||
      whitespacePath.isValid() || duplicateLicense.isValid() ||
      optionAsPath.isValid()) {
    return 1;
  }

  const QString machineCode = etcap::applicationMachineCode();
  if (!machineCode.isEmpty() &&
      !QRegularExpression(QStringLiteral(
                              "^[0-9A-F]{4}(?:-[0-9A-F]{4}){5}$"))
           .match(machineCode)
           .hasMatch()) {
    return 2;
  }
  QByteArray tamperedRsaPayload = kRsaVectorPayload;
  tamperedRsaPayload[0] = 'Y';
  if (!etcap::verifyApplicationLicenseSignatureForTest(
          kRsaVectorPayload, kRsaVectorSignature, kRsaVectorModulus,
          QByteArray::fromBase64("AQAB")) ||
      etcap::verifyApplicationLicenseSignatureForTest(
          tamperedRsaPayload, kRsaVectorSignature, kRsaVectorModulus,
          QByteArray::fromBase64("AQAB"))) {
    return 26;
  }

  const QByteArray validDocument = licenseDocument(
      QStringLiteral("2026-01-01T00:00:00Z"),
      QStringLiteral("2026-01-01T00:00:00Z"),
      QStringLiteral("2027-01-01T00:00:00Z"));
  QString canonicalError;
  const QByteArray canonical =
      etcap::applicationLicenseCanonicalPayloadForTest(validDocument,
                                                       &canonicalError);
  if (canonical.isEmpty() || !canonicalError.isEmpty() ||
      !canonical.contains("customer_b64=5rWL6K-V5a6i5oi3\n") ||
      !canonical.endsWith("machine_code_b64=\n")) {
    return 3;
  }

  QTemporaryDir temporaryDirectory;
  if (!temporaryDirectory.isValid()) {
    return 4;
  }
  const QString statePath =
      temporaryDirectory.filePath(QStringLiteral("clock-state.json"));
  etcap::ApplicationLicenseGuard guard(
      testConfiguration(statePath, validDocument));
  const QDateTime normalTime = utc(QStringLiteral("2026-06-01T00:00:00Z"));
  const etcap::ApplicationLicenseStatus valid = guard.evaluate(normalTime);
  if (valid.locked() || valid.reason != etcap::ApplicationLockReason::None ||
      valid.licenseId != QStringLiteral("TEST-001") ||
      valid.customer != QStringLiteral("测试客户") || valid.warning ||
      valid.daysRemaining != 214 || !QFile::exists(statePath) ||
      !etcap::applicationLicenseWarningText(valid).isEmpty()) {
    return 5;
  }

  const etcap::ApplicationLicenseStatus warning =
      guard.evaluate(utc(QStringLiteral("2026-12-02T00:00:00Z")));
  if (warning.locked() || !warning.warning || warning.daysRemaining != 30 ||
      !etcap::applicationLicenseWarningText(warning).isEmpty() ||
      etcap::applicationLicenseExpiryText(warning) !=
          QStringLiteral("2027年1月1日 08:00（北京时间）")) {
    return 6;
  }

  const etcap::ApplicationLicenseStatus oneMillisecondRemaining =
      guard.evaluate(utc(QStringLiteral("2027-01-01T00:00:00Z")).addMSecs(-1));
  if (oneMillisecondRemaining.locked() ||
      oneMillisecondRemaining.secondsRemaining != 1 ||
      oneMillisecondRemaining.daysRemaining != 1) {
    return 7;
  }

  const etcap::ApplicationLicenseStatus expired =
      guard.evaluate(utc(QStringLiteral("2027-01-01T00:00:00Z")));
  if (!expired.locked() ||
      expired.reason != etcap::ApplicationLockReason::LicenseExpired ||
      etcap::applicationLockTitleText(expired) !=
          QStringLiteral("软件出现错误") ||
      etcap::applicationLockDetailText(expired) !=
          QStringLiteral("错误代码：XD-1004")) {
    return 8;
  }

  const QByteArray futureDocument = licenseDocument(
      QStringLiteral("2026-01-01T00:00:00Z"),
      QStringLiteral("2026-02-01T00:00:00Z"),
      QStringLiteral("2027-01-01T00:00:00Z"));
  etcap::ApplicationLicenseGuard futureGuard(testConfiguration(
      temporaryDirectory.filePath(QStringLiteral("future-state.json")),
      futureDocument));
  const etcap::ApplicationLicenseStatus future =
      futureGuard.evaluate(utc(QStringLiteral("2026-01-15T00:00:00Z")));
  if (future.reason != etcap::ApplicationLockReason::LicenseNotYetValid ||
      etcap::applicationLockDetailText(future) !=
          QStringLiteral("错误代码：XD-1003")) {
    return 9;
  }

  const QByteArray boundDocument = licenseDocument(
      QStringLiteral("2026-01-01T00:00:00Z"),
      QStringLiteral("2026-01-01T00:00:00Z"),
      QStringLiteral("2027-01-01T00:00:00Z"),
      QStringLiteral("1111-2222-3333-4444-5555-6666"));
  etcap::ApplicationLicenseGuard mismatchGuard(testConfiguration(
      temporaryDirectory.filePath(QStringLiteral("machine-state.json")),
      boundDocument));
  const etcap::ApplicationLicenseStatus mismatch =
      mismatchGuard.evaluate(normalTime);
  if (mismatch.reason != etcap::ApplicationLockReason::MachineMismatch ||
      etcap::applicationLockDetailText(mismatch) !=
          QStringLiteral("错误代码：XD-1005")) {
    return 10;
  }

  etcap::ApplicationLicenseGuard matchingMachineGuard(testConfiguration(
      temporaryDirectory.filePath(QStringLiteral("matching-machine-state.json")),
      boundDocument,
      QStringLiteral("1111-2222-3333-4444-5555-6666")));
  if (matchingMachineGuard.evaluate(normalTime).locked()) {
    return 25;
  }

  etcap::ApplicationLicenseGuard rollbackGuard(testConfiguration(
      temporaryDirectory.filePath(QStringLiteral("rollback-state.json")),
      validDocument));
  const QDateTime highWater = utc(QStringLiteral("2026-10-10T10:00:00Z"));
  if (rollbackGuard.evaluate(highWater).locked() ||
      rollbackGuard.evaluate(highWater.addSecs(-4 * 60)).locked()) {
    return 11;
  }
  const etcap::ApplicationLicenseStatus rollback =
      rollbackGuard.evaluate(highWater.addSecs(-6 * 60));
  if (rollback.reason != etcap::ApplicationLockReason::ClockRollback ||
      etcap::applicationLockTitleText(rollback) !=
          QStringLiteral("软件出现错误") ||
      etcap::applicationLockDetailText(rollback) !=
          QStringLiteral("错误代码：XD-1006")) {
    return 12;
  }

  const QString persistentStatePath =
      temporaryDirectory.filePath(QStringLiteral("persistent-state.json"));
  {
    etcap::ApplicationLicenseGuard firstRun(
        testConfiguration(persistentStatePath, validDocument));
    if (firstRun.evaluate(highWater).locked()) {
      return 13;
    }
  }
  etcap::ApplicationLicenseGuard laterRun(
      testConfiguration(persistentStatePath, validDocument));
  if (laterRun.evaluate(highWater.addDays(-1)).reason !=
      etcap::ApplicationLockReason::ClockRollback) {
    return 14;
  }

  const QString postExpiryStatePath =
      temporaryDirectory.filePath(QStringLiteral("post-expiry-state.json"));
  {
    etcap::ApplicationLicenseGuard validRun(
        testConfiguration(postExpiryStatePath, validDocument));
    if (validRun.evaluate(normalTime).locked()) {
      return 22;
    }
  }
  {
    etcap::ApplicationLicenseGuard expiredRun(
        testConfiguration(postExpiryStatePath, validDocument));
    if (expiredRun.evaluate(utc(QStringLiteral("2027-01-02T00:00:00Z")))
            .reason != etcap::ApplicationLockReason::LicenseExpired) {
      return 23;
    }
  }
  etcap::ApplicationLicenseGuard rolledBackAfterExpiry(
      testConfiguration(postExpiryStatePath, validDocument));
  if (rolledBackAfterExpiry
          .evaluate(utc(QStringLiteral("2026-12-15T00:00:00Z")))
          .reason != etcap::ApplicationLockReason::ClockRollback) {
    return 24;
  }

  const QString mirrorStatePath =
      temporaryDirectory.filePath(QStringLiteral("mirror-state.json"));
  const QString mirrorRegistryPath =
      QStringLiteral("HKEY_CURRENT_USER\\Software\\XDCLAB\\"
                     "EyeTrackingLite\\Tests\\%1")
          .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
  const QString mirrorRegistryValue = QStringLiteral("clockState");
  auto mirrorConfiguration = testConfiguration(mirrorStatePath, validDocument);
  mirrorConfiguration.mirrorClockStateInRegistry = true;
  mirrorConfiguration.clockStateRegistryPath = mirrorRegistryPath;
  mirrorConfiguration.clockStateRegistryValue = mirrorRegistryValue;
  {
    etcap::ApplicationLicenseGuard mirrorWriter(mirrorConfiguration);
    if (mirrorWriter.evaluate(normalTime).locked()) {
      return 27;
    }
  }
  QSettings mirrorSettings(mirrorRegistryPath, QSettings::NativeFormat);
  if (!mirrorSettings.contains(mirrorRegistryValue) ||
      !QFile::remove(mirrorStatePath)) {
    mirrorSettings.clear();
    return 28;
  }
  {
    etcap::ApplicationLicenseGuard mirrorRecovery(mirrorConfiguration);
    if (mirrorRecovery.evaluate(normalTime.addSecs(120)).locked() ||
        !QFile::exists(mirrorStatePath)) {
      mirrorSettings.clear();
      return 29;
    }
  }
  mirrorSettings.remove(mirrorRegistryValue);
  mirrorSettings.sync();
  {
    etcap::ApplicationLicenseGuard registryRecovery(mirrorConfiguration);
    if (registryRecovery.evaluate(normalTime.addSecs(240)).locked()) {
      mirrorSettings.clear();
      return 30;
    }
  }
  mirrorSettings.sync();
  if (!mirrorSettings.contains(mirrorRegistryValue)) {
    mirrorSettings.clear();
    return 31;
  }
  mirrorSettings.setValue(mirrorRegistryValue, QByteArray("tampered"));
  mirrorSettings.sync();
  {
    etcap::ApplicationLicenseGuard corruptMirror(mirrorConfiguration);
    if (corruptMirror.evaluate(normalTime.addSecs(300)).reason !=
        etcap::ApplicationLockReason::ClockStateUnavailable) {
      mirrorSettings.clear();
      return 32;
    }
  }
  mirrorSettings.setValue(
      mirrorRegistryValue,
      clockStateDocument(normalTime.addDays(1)));
  mirrorSettings.sync();
  {
    etcap::ApplicationLicenseGuard divergentMirror(mirrorConfiguration);
    if (divergentMirror.evaluate(normalTime.addSecs(600)).reason !=
        etcap::ApplicationLockReason::ClockRollback) {
      mirrorSettings.clear();
      return 33;
    }
  }
  mirrorSettings.clear();
  mirrorSettings.sync();

  auto invalidRegistryConfiguration = testConfiguration(
      temporaryDirectory.filePath(QStringLiteral("invalid-registry-state.json")),
      validDocument);
  invalidRegistryConfiguration.mirrorClockStateInRegistry = true;
  etcap::ApplicationLicenseGuard invalidRegistry(
      std::move(invalidRegistryConfiguration));
  if (invalidRegistry.evaluate(normalTime).reason !=
      etcap::ApplicationLockReason::ClockStateUnavailable) {
    return 34;
  }

  const QString corruptStatePath =
      temporaryDirectory.filePath(QStringLiteral("corrupt-state.json"));
  QFile corruptState(corruptStatePath);
  if (!corruptState.open(QIODevice::WriteOnly) ||
      corruptState.write("tampered") < 0) {
    return 15;
  }
  corruptState.close();
  etcap::ApplicationLicenseGuard corruptGuard(
      testConfiguration(corruptStatePath, validDocument));
  if (corruptGuard.evaluate(normalTime).reason !=
      etcap::ApplicationLockReason::ClockStateUnavailable) {
    return 16;
  }

  auto invalidSignatureConfig = testConfiguration(
      temporaryDirectory.filePath(QStringLiteral("invalid-signature.json")),
      validDocument);
  invalidSignatureConfig.signatureVerifierForTest =
      [](const QByteArray &, const QByteArray &) { return false; };
  etcap::ApplicationLicenseGuard invalidSignatureGuard(
      std::move(invalidSignatureConfig));
  if (invalidSignatureGuard.evaluate(normalTime).reason !=
      etcap::ApplicationLockReason::LicenseInvalid) {
    return 17;
  }

  auto missingConfig = testConfiguration(
      temporaryDirectory.filePath(QStringLiteral("missing-state.json")), {});
  missingConfig.licenseFilePath =
      temporaryDirectory.filePath(QStringLiteral("missing-license.json"));
  missingConfig.licenseDocumentOverrideForTest.clear();
  etcap::ApplicationLicenseGuard missingGuard(std::move(missingConfig));
  const etcap::ApplicationLicenseStatus missing =
      missingGuard.evaluate(normalTime);
  if (missing.reason != etcap::ApplicationLockReason::LicenseMissing ||
      etcap::applicationLockTitleText(missing) !=
          QStringLiteral("软件出现错误") ||
      !etcap::applicationLockDescriptionText(missing).contains(
          QStringLiteral("联系 XDCLAB")) ||
      etcap::applicationLockDetailText(missing) !=
          QStringLiteral("错误代码：XD-1001")) {
    return 18;
  }

  const QString publicErrorText =
      etcap::applicationLockTitleText(expired) +
      etcap::applicationLockDescriptionText(expired) +
      etcap::applicationLockDetailText(expired) +
      etcap::applicationLockTitleText(future) +
      etcap::applicationLockDescriptionText(future) +
      etcap::applicationLockDetailText(future) +
      etcap::applicationLockTitleText(mismatch) +
      etcap::applicationLockDescriptionText(mismatch) +
      etcap::applicationLockDetailText(mismatch) +
      etcap::applicationLockTitleText(rollback) +
      etcap::applicationLockDescriptionText(rollback) +
      etcap::applicationLockDetailText(rollback) +
      etcap::applicationLockTitleText(missing) +
      etcap::applicationLockDescriptionText(missing) +
      etcap::applicationLockDetailText(missing);
  for (const QString &forbidden :
       {QStringLiteral("授权"), QStringLiteral("许可证"),
        QStringLiteral("到期"), QStringLiteral("过期"),
        QStringLiteral("机器码"), QStringLiteral("系统时间")}) {
    if (publicErrorText.contains(forbidden)) {
      return 20;
    }
  }

  QJsonObject unknownFieldObject = QJsonDocument::fromJson(validDocument).object();
  unknownFieldObject.insert(QStringLiteral("unsigned_extension"), true);
  QString unknownFieldError;
  if (!etcap::applicationLicenseCanonicalPayloadForTest(
           QJsonDocument(unknownFieldObject).toJson(QJsonDocument::Compact),
           &unknownFieldError)
           .isEmpty() ||
      !unknownFieldError.contains(QStringLiteral("未知字段"))) {
    return 19;
  }

  const QString productionLicensePath =
      qEnvironmentVariable("ETCAP_PRODUCTION_LICENSE_PATH").trimmed();
  if (!productionLicensePath.isEmpty()) {
    etcap::ApplicationLicenseConfiguration productionConfig =
        etcap::defaultApplicationLicenseConfiguration();
    productionConfig.licenseFilePath = productionLicensePath;
    const QString productionClockStatePath = temporaryDirectory.filePath(
        QStringLiteral("production-clock-state.dat"));
    productionConfig.clockStateFilePath = productionClockStatePath;
    productionConfig.protectClockState = true;
    productionConfig.mirrorClockStateInRegistry = false;
    productionConfig.localMachineCodeOverride =
        QStringLiteral("AAAA-BBBB-CCCC-DDDD-EEEE-FFFF");
    etcap::ApplicationLicenseGuard productionGuard(
        std::move(productionConfig));
    const etcap::ApplicationLicenseStatus productionStatus =
        productionGuard.evaluate(QDateTime::currentDateTimeUtc());
    if (productionStatus.locked() ||
        productionStatus.licenseId !=
            QStringLiteral("XDCLAB-LITE-GENERAL-2027-1230") ||
        productionStatus.expiresAtUtc !=
            utc(QStringLiteral("2027-12-30T16:00:00Z")) ||
        !productionStatus.licensedMachineCode.isEmpty() ||
        !QFile::exists(productionClockStatePath)) {
      qWarning() << "production license verification failed"
                 << static_cast<int>(productionStatus.reason)
                 << productionStatus.diagnostic;
      return 21;
    }
  }

  // Scheme B test: First-launch auto 7-day trial + rollback detection + expiry + renewal override.
  {
    etcap::ApplicationLicenseConfiguration trialConfig =
        etcap::defaultApplicationLicenseConfiguration();
    trialConfig.protectClockState = false;
    trialConfig.mirrorClockStateInRegistry = false;
    trialConfig.licenseFilePath = temporaryDirectory.filePath(QStringLiteral("absent-license.json"));
    trialConfig.userLicenseFilePath = temporaryDirectory.filePath(QStringLiteral("installed-renewal.json"));
    trialConfig.clockStateFilePath = temporaryDirectory.filePath(QStringLiteral("trial-clock.json"));
    trialConfig.trialStateFilePath = temporaryDirectory.filePath(QStringLiteral("trial-state.json"));
    trialConfig.autoTrialEnabled = true;
    trialConfig.autoTrialDays = 7;

    etcap::ApplicationLicenseGuard trialGuard(trialConfig);
    const QDateTime day0 = utc(QStringLiteral("2026-12-03T10:00:00Z"));
    const etcap::ApplicationLicenseStatus s0 = trialGuard.evaluate(day0);
    if (s0.locked() || s0.daysRemaining != 7 || s0.notBeforeUtc != day0 ||
        s0.expiresAtUtc != day0.addDays(7) || !QFile::exists(trialConfig.trialStateFilePath)) {
      return 22;
    }
    // Day 3: still valid, 4 days remaining.
    const etcap::ApplicationLicenseStatus s3 = trialGuard.evaluate(day0.addDays(3));
    if (s3.locked() || s3.daysRemaining != 4) {
      return 23;
    }
    // Clock rollback to day 1 (before day 3 high-water): must lock with ClockRollback!
    const etcap::ApplicationLicenseStatus sRollback = trialGuard.evaluate(day0.addDays(1));
    if (!sRollback.locked() || sRollback.reason != etcap::ApplicationLockReason::ClockRollback) {
      return 24;
    }
    // Day 8: expired!
    const etcap::ApplicationLicenseStatus sExpired = trialGuard.evaluate(day0.addDays(8));
    if (!sExpired.locked() || sExpired.reason != etcap::ApplicationLockReason::LicenseExpired) {
      return 25;
    }
    // Renewal activation code format decode check.
    const QByteArray sampleJson = R"({"schema":1,"product":"XDCLAB Eye Tracking Lite"})";
    const QString sampleCode =
        QStringLiteral("XDCLAB-KEY-") +
        QString::fromLatin1(sampleJson.toBase64(QByteArray::Base64UrlEncoding |
                                                QByteArray::OmitTrailingEquals));
    QString decErr;
    if (etcap::decodeActivationCodeToJson(sampleCode, &decErr) != sampleJson) {
      return 26;
    }
  }

  return 0;
}
