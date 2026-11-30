#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QDateTime>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <functional>

namespace etcap {

constexpr int kApplicationLicenseWarningDays = 30;
constexpr qint64 kClockRollbackToleranceSeconds = 5 * 60;

enum class ApplicationLockReason {
  None,
  LicenseMissing,
  LicenseInvalid,
  LicenseNotYetValid,
  LicenseExpired,
  MachineMismatch,
  ClockRollback,
  ClockStateUnavailable,
};

struct ApplicationLicenseStatus {
  ApplicationLockReason reason = ApplicationLockReason::LicenseMissing;
  QDateTime issuedAtUtc;
  QDateTime notBeforeUtc;
  QDateTime expiresAtUtc;
  qint64 secondsRemaining = 0;
  int daysRemaining = 0;
  bool warning = false;
  QString licenseId;
  QString customer;
  QString licensedMachineCode;
  QString localMachineCode;
  QString licenseFilePath;
  QString diagnostic;

  [[nodiscard]] bool locked() const noexcept {
    return reason != ApplicationLockReason::None;
  }
};

struct ApplicationLicenseConfiguration {
  QString licenseFilePath;
  QString clockStateFilePath;
  QString clockStateRegistryPath;
  QString clockStateRegistryValue;
  QByteArray publicKeyModulus;
  QByteArray publicKeyExponent;
  QString localMachineCodeOverride;
  bool protectClockState = true;
  bool mirrorClockStateInRegistry = true;
  bool bypassLicenseCheck = false;

  // Test seam only. Production leaves both fields empty and always uses the
  // embedded RSA public key plus Windows CNG verification.
  QByteArray licenseDocumentOverrideForTest;
  std::function<bool(const QByteArray &, const QByteArray &)>
      signatureVerifierForTest;
};

struct ApplicationLicensePathResult {
  QString path;
  QString error;

  [[nodiscard]] bool hasPath() const noexcept { return !path.isEmpty(); }
  [[nodiscard]] bool isValid() const noexcept { return error.isEmpty(); }
};

[[nodiscard]] ApplicationLicenseConfiguration
defaultApplicationLicenseConfiguration();
[[nodiscard]] ApplicationLicensePathResult
applicationLicensePathFromArguments(const QStringList &arguments);
[[nodiscard]] QString applicationMachineCode();

class ApplicationLicenseGuard final {
public:
  explicit ApplicationLicenseGuard(
      ApplicationLicenseConfiguration configuration =
          defaultApplicationLicenseConfiguration());

  [[nodiscard]] ApplicationLicenseStatus
  evaluate(const QDateTime &now = QDateTime());

private:
  ApplicationLicenseConfiguration configuration_;
  QDateTime sessionHighWaterUtc_;
  QDateTime persistedHighWaterUtc_;
  QDateTime lastPersistedUtc_;
  bool clockStateLoaded_ = false;
  QString clockStateError_;
};

[[nodiscard]] QString
applicationLicenseWarningText(const ApplicationLicenseStatus &status);
[[nodiscard]] QString
applicationLicenseExpiryText(const ApplicationLicenseStatus &status);
[[nodiscard]] QString
applicationLockErrorCode(const ApplicationLicenseStatus &status);
[[nodiscard]] QString
applicationLockTitleText(const ApplicationLicenseStatus &status);
[[nodiscard]] QString
applicationLockDescriptionText(const ApplicationLicenseStatus &status);
[[nodiscard]] QString
applicationLockDetailText(const ApplicationLicenseStatus &status);

// Narrow test hooks for deterministic signature vectors and state fixtures.
[[nodiscard]] QByteArray applicationLicenseCanonicalPayloadForTest(
    const QByteArray &licenseDocument, QString *error = nullptr);
[[nodiscard]] bool verifyApplicationLicenseSignatureForTest(
    const QByteArray &payload, const QByteArray &signature,
    const QByteArray &publicKeyModulus, const QByteArray &publicKeyExponent);

} // namespace etcap
