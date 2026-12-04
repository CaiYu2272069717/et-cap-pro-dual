#include "application_license.h"

#include "license_public_key.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtCore/QSettings>
#include <QtCore/QStandardPaths>
#include <QtCore/QSysInfo>

#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <wincrypt.h>
#endif

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <utility>

namespace etcap {

namespace {

constexpr qint64 kSecondsPerDay = 24 * 60 * 60;
constexpr qint64 kMillisecondsPerSecond = 1000;
constexpr qint64 kMillisecondsPerDay =
    kSecondsPerDay * kMillisecondsPerSecond;
constexpr qint64 kClockStatePersistIntervalSeconds = 60;
constexpr qint64 kMaximumClockStateBytes = 16 * 1024;
constexpr auto kProductName = "XDCLAB Eye Tracking Lite";
constexpr auto kLicenseFileName = "license.json";
constexpr auto kClockStateFileName = "license-clock-prov1.dat";
constexpr auto kTrialStateFileName = "trial-state-prov1.dat";
constexpr auto kClockStateRegistryPath =
    "HKEY_CURRENT_USER\\Software\\XDCLAB\\EyeTrackingProV1Special";
constexpr auto kClockStateRegistryValue = "licenseClockStateProV1Special";
constexpr auto kTrialStateRegistryValue = "trialStateProV1Special";
constexpr auto kClockStateEntropy =
    "XDCLAB.EyeTrackingProV1Special.OfflineLicenseClock.V1";
constexpr auto kActivationCodePrefix = "XDCLAB-KEY-";

struct ParsedLicense {
  int schema = 0;
  QString product;
  QString licenseId;
  QString customer;
  QDateTime issuedAtUtc;
  QDateTime notBeforeUtc;
  QDateTime expiresAtUtc;
  QString machineCode;
  QByteArray signature;
  QByteArray canonicalPayload;
};

struct ClockStateReadResult {
  bool present = false;
  bool valid = false;
  QDateTime highWaterUtc;
  QString error;
};

QString normalizedMachineCode(QString code) {
  code.remove(QLatin1Char('-'));
  code.remove(QLatin1Char(' '));
  return code.trimmed().toUpper();
}

QString groupedMachineCode(const QByteArray &hex) {
  QString result;
  const QString raw = QString::fromLatin1(hex.left(24)).toUpper();
  for (qsizetype index = 0; index < raw.size(); index += 4) {
    if (!result.isEmpty()) {
      result += QLatin1Char('-');
    }
    result += raw.mid(index, 4);
  }
  return result;
}

QString normalizedUtcText(const QDateTime &value) {
  return value.toUTC().toString(QStringLiteral("yyyy-MM-dd'T'HH:mm:ss'Z'"));
}

QDateTime parseUtcText(const QString &text) {
  if (!text.endsWith(QLatin1Char('Z')) || text.size() != 20) {
    return {};
  }
  const QDateTime value = QDateTime::fromString(text, Qt::ISODate);
  if (!value.isValid()) {
    return {};
  }
  return value.toUTC();
}

QByteArray base64Url(const QString &value) {
  return value.toUtf8().toBase64(QByteArray::Base64UrlEncoding |
                                 QByteArray::OmitTrailingEquals);
}

QByteArray canonicalPayload(const ParsedLicense &license) {
  QByteArray payload("XDCLAB-OFFLINE-LICENSE-V1\n");
  payload += "schema=1\n";
  payload += "product_b64=" + base64Url(license.product) + '\n';
  payload += "license_id_b64=" + base64Url(license.licenseId) + '\n';
  payload += "customer_b64=" + base64Url(license.customer) + '\n';
  payload += "issued_at_utc=" +
             normalizedUtcText(license.issuedAtUtc).toLatin1() + '\n';
  payload += "not_before_utc=" +
             normalizedUtcText(license.notBeforeUtc).toLatin1() + '\n';
  payload += "expires_at_utc=" +
             normalizedUtcText(license.expiresAtUtc).toLatin1() + '\n';
  payload += "machine_code_b64=" + base64Url(license.machineCode) + '\n';
  return payload;
}

bool decodeStrictBase64(const QString &text, QByteArray *decoded) {
  if (decoded == nullptr || text.isEmpty() ||
      text.contains(QRegularExpression(QStringLiteral("\\s")))) {
    return false;
  }
  const QByteArray encoded = text.toLatin1();
  const QByteArray value = QByteArray::fromBase64(encoded);
  if (value.isEmpty() || value.toBase64() != encoded) {
    return false;
  }
  *decoded = value;
  return true;
}

bool parseLicenseDocument(const QByteArray &document, ParsedLicense *license,
                          QString *error) {
  const auto fail = [error](const QString &message) {
    if (error != nullptr) {
      *error = message;
    }
    return false;
  };
  if (license == nullptr || document.isEmpty()) {
    return fail(QStringLiteral("许可证内容为空"));
  }

  QJsonParseError parseError;
  const QJsonDocument json = QJsonDocument::fromJson(document, &parseError);
  if (parseError.error != QJsonParseError::NoError || !json.isObject()) {
    return fail(QStringLiteral("许可证不是有效的 JSON：%1")
                    .arg(parseError.errorString()));
  }
  const QJsonObject object = json.object();
  static const std::array<QString, 9> kAllowedFields = {
      QStringLiteral("schema"),       QStringLiteral("product"),
      QStringLiteral("license_id"),  QStringLiteral("customer"),
      QStringLiteral("issued_at_utc"),
      QStringLiteral("not_before_utc"),
      QStringLiteral("expires_at_utc"),
      QStringLiteral("machine_code"), QStringLiteral("signature")};
  for (auto iterator = object.constBegin(); iterator != object.constEnd();
       ++iterator) {
    if (std::find(kAllowedFields.cbegin(), kAllowedFields.cend(),
                  iterator.key()) == kAllowedFields.cend()) {
      return fail(QStringLiteral("许可证包含未知字段：%1").arg(iterator.key()));
    }
  }
  for (const QString &field : kAllowedFields) {
    if (!object.contains(field)) {
      return fail(QStringLiteral("许可证缺少字段：%1").arg(field));
    }
  }

  if (!object.value(QStringLiteral("schema")).isDouble() ||
      object.value(QStringLiteral("schema")).toInt(-1) != 1) {
    return fail(QStringLiteral("不支持的许可证格式版本"));
  }
  const auto requiredString = [&object, &fail](const QString &field,
                                                QString *destination) {
    const QJsonValue value = object.value(field);
    if (!value.isString() || destination == nullptr) {
      return fail(QStringLiteral("许可证字段类型错误：%1").arg(field));
    }
    *destination = value.toString();
    return true;
  };

  ParsedLicense parsed;
  parsed.schema = 1;
  QString issuedAtText;
  QString notBeforeText;
  QString expiresAtText;
  QString signatureText;
  if (!requiredString(QStringLiteral("product"), &parsed.product) ||
      !requiredString(QStringLiteral("license_id"), &parsed.licenseId) ||
      !requiredString(QStringLiteral("customer"), &parsed.customer) ||
      !requiredString(QStringLiteral("issued_at_utc"), &issuedAtText) ||
      !requiredString(QStringLiteral("not_before_utc"), &notBeforeText) ||
      !requiredString(QStringLiteral("expires_at_utc"), &expiresAtText) ||
      !requiredString(QStringLiteral("machine_code"), &parsed.machineCode) ||
      !requiredString(QStringLiteral("signature"), &signatureText)) {
    return false;
  }
  if (parsed.product != QString::fromLatin1(kProductName)) {
    return fail(QStringLiteral("许可证产品不匹配"));
  }
  static const QRegularExpression kLicenseIdPattern(
      QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._-]{0,127}$"));
  if (!kLicenseIdPattern.match(parsed.licenseId).hasMatch()) {
    return fail(QStringLiteral("许可证编号格式无效"));
  }
  if (parsed.customer.trimmed().isEmpty() || parsed.customer.size() > 256) {
    return fail(QStringLiteral("许可证客户字段无效"));
  }
  if (!parsed.machineCode.isEmpty() &&
      normalizedMachineCode(parsed.machineCode).size() != 24) {
    return fail(QStringLiteral("许可证机器码格式无效"));
  }

  parsed.issuedAtUtc = parseUtcText(issuedAtText);
  parsed.notBeforeUtc = parseUtcText(notBeforeText);
  parsed.expiresAtUtc = parseUtcText(expiresAtText);
  if (!parsed.issuedAtUtc.isValid() || !parsed.notBeforeUtc.isValid() ||
      !parsed.expiresAtUtc.isValid()) {
    return fail(QStringLiteral("许可证时间必须使用 UTC 秒级格式"));
  }
  if (parsed.issuedAtUtc > parsed.notBeforeUtc ||
      parsed.notBeforeUtc >= parsed.expiresAtUtc) {
    return fail(QStringLiteral("许可证时间范围无效"));
  }
  if (!decodeStrictBase64(signatureText, &parsed.signature)) {
    return fail(QStringLiteral("许可证签名编码无效"));
  }
  parsed.canonicalPayload = canonicalPayload(parsed);
  *license = std::move(parsed);
  return true;
}

QByteArray readLicenseDocument(const ApplicationLicenseConfiguration &config,
                               QString *error) {
  if (!config.licenseDocumentOverrideForTest.isEmpty()) {
    return config.licenseDocumentOverrideForTest;
  }
  QFile file(config.licenseFilePath);
  if (!file.open(QIODevice::ReadOnly)) {
    if (error != nullptr) {
      *error = file.errorString();
    }
    return {};
  }
  constexpr qint64 kMaximumLicenseBytes = 64 * 1024;
  if (file.size() <= 0 || file.size() > kMaximumLicenseBytes) {
    if (error != nullptr) {
      *error = QStringLiteral("许可证文件大小无效");
    }
    return {};
  }
  return file.readAll();
}

QByteArray clockStateJson(const QDateTime &highWaterUtc) {
  QJsonObject object;
  object.insert(QStringLiteral("schema"), 1);
  object.insert(QStringLiteral("highest_seen_utc"),
                normalizedUtcText(highWaterUtc));
  return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

ClockStateReadResult parseClockStateJson(const QByteArray &json) {
  ClockStateReadResult result;
  result.present = true;
  QJsonParseError parseError;
  const QJsonDocument document = QJsonDocument::fromJson(json, &parseError);
  if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
    result.error = QStringLiteral("授权时间状态格式损坏");
    return result;
  }
  const QJsonObject object = document.object();
  if (object.size() != 2 ||
      object.value(QStringLiteral("schema")).toInt(-1) != 1 ||
      !object.value(QStringLiteral("highest_seen_utc")).isString()) {
    result.error = QStringLiteral("授权时间状态字段无效");
    return result;
  }
  result.highWaterUtc = parseUtcText(
      object.value(QStringLiteral("highest_seen_utc")).toString());
  if (!result.highWaterUtc.isValid()) {
    result.error = QStringLiteral("授权时间状态时间无效");
    return result;
  }
  result.valid = true;
  return result;
}

#ifdef Q_OS_WIN
QByteArray protectClockState(const QByteArray &plain, QString *error) {
  DATA_BLOB input{};
  input.pbData = reinterpret_cast<BYTE *>(const_cast<char *>(plain.constData()));
  input.cbData = static_cast<DWORD>(plain.size());
  const QByteArray entropyBytes(kClockStateEntropy);
  DATA_BLOB entropy{};
  entropy.pbData = reinterpret_cast<BYTE *>(
      const_cast<char *>(entropyBytes.constData()));
  entropy.cbData = static_cast<DWORD>(entropyBytes.size());
  DATA_BLOB output{};
  if (!CryptProtectData(&input, L"XDCLAB EyeTracking Lite license clock",
                        &entropy, nullptr, nullptr,
                        CRYPTPROTECT_UI_FORBIDDEN, &output)) {
    if (error != nullptr) {
      *error = QStringLiteral("无法保护授权时间状态（Windows 错误 %1）")
                   .arg(GetLastError());
    }
    return {};
  }
  const QByteArray protectedBytes(
      reinterpret_cast<const char *>(output.pbData),
      static_cast<qsizetype>(output.cbData));
  LocalFree(output.pbData);
  return protectedBytes;
}

QByteArray unprotectClockState(const QByteArray &protectedBytes,
                               QString *error) {
  DATA_BLOB input{};
  input.pbData = reinterpret_cast<BYTE *>(
      const_cast<char *>(protectedBytes.constData()));
  input.cbData = static_cast<DWORD>(protectedBytes.size());
  const QByteArray entropyBytes(kClockStateEntropy);
  DATA_BLOB entropy{};
  entropy.pbData = reinterpret_cast<BYTE *>(
      const_cast<char *>(entropyBytes.constData()));
  entropy.cbData = static_cast<DWORD>(entropyBytes.size());
  DATA_BLOB output{};
  if (!CryptUnprotectData(&input, nullptr, &entropy, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &output)) {
    if (error != nullptr) {
      *error = QStringLiteral("授权时间状态无法解密或已被篡改（Windows 错误 %1）")
                   .arg(GetLastError());
    }
    return {};
  }
  const QByteArray plain(reinterpret_cast<const char *>(output.pbData),
                         static_cast<qsizetype>(output.cbData));
  LocalFree(output.pbData);
  return plain;
}
#endif

QByteArray encodeClockState(const QDateTime &highWaterUtc, bool protect,
                            QString *error) {
  const QByteArray plain = clockStateJson(highWaterUtc);
  if (!protect) {
    return plain;
  }
#ifdef Q_OS_WIN
  return protectClockState(plain, error);
#else
  if (error != nullptr) {
    *error = QStringLiteral("当前平台不支持安全的授权时间状态存储");
  }
  return {};
#endif
}

ClockStateReadResult decodeClockState(const QByteArray &encoded,
                                      bool protectedState) {
  ClockStateReadResult result;
  result.present = true;
  if (encoded.isEmpty() || encoded.size() > kMaximumClockStateBytes) {
    result.error = encoded.isEmpty()
                       ? QStringLiteral("授权时间状态为空")
                       : QStringLiteral("授权时间状态大小无效");
    return result;
  }
  QByteArray plain = encoded;
  if (protectedState) {
#ifdef Q_OS_WIN
    plain = unprotectClockState(encoded, &result.error);
    if (plain.isEmpty()) {
      return result;
    }
#else
    result.error = QStringLiteral("当前平台不支持安全的授权时间状态存储");
    return result;
#endif
  }
  return parseClockStateJson(plain);
}

ClockStateReadResult readClockStateFile(
    const ApplicationLicenseConfiguration &config) {
  ClockStateReadResult result;
  QFile file(config.clockStateFilePath);
  if (!file.exists()) {
    return result;
  }
  result.present = true;
  if (!file.open(QIODevice::ReadOnly)) {
    result.error = QStringLiteral("无法读取授权时间状态：%1")
                       .arg(file.errorString());
    return result;
  }
  if (file.size() <= 0 || file.size() > kMaximumClockStateBytes) {
    result.error = QStringLiteral("授权时间状态大小无效");
    return result;
  }
  return decodeClockState(file.readAll(), config.protectClockState);
}

ClockStateReadResult readClockStateRegistry(
    const ApplicationLicenseConfiguration &config) {
  ClockStateReadResult result;
  if (!config.mirrorClockStateInRegistry) {
    return result;
  }
  if (config.clockStateRegistryPath.isEmpty() ||
      config.clockStateRegistryValue.isEmpty()) {
    result.present = true;
    result.error = QStringLiteral("授权时间注册表位置无效");
    return result;
  }
  QSettings settings(config.clockStateRegistryPath, QSettings::NativeFormat);
  const bool containsValue = settings.contains(config.clockStateRegistryValue);
  if (settings.status() != QSettings::NoError) {
    result.present = true;
    result.error = QStringLiteral("无法读取授权时间注册表状态");
    return result;
  }
  if (!containsValue) {
    return result;
  }
  result.present = true;
  const QByteArray encoded =
      settings.value(config.clockStateRegistryValue).toByteArray();
  if (settings.status() != QSettings::NoError) {
    result.error = QStringLiteral("无法读取授权时间注册表状态");
    return result;
  }
  return decodeClockState(encoded, config.protectClockState);
}

bool writeClockState(const ApplicationLicenseConfiguration &config,
                     const QDateTime &highWaterUtc, QString *error) {
  const QByteArray encoded =
      encodeClockState(highWaterUtc, config.protectClockState, error);
  if (encoded.isEmpty()) {
    return false;
  }
  const QFileInfo stateInfo(config.clockStateFilePath);
  if (!QDir().mkpath(stateInfo.absolutePath())) {
    if (error != nullptr) {
      *error = QStringLiteral("无法创建授权状态目录");
    }
    return false;
  }
  QSaveFile file(config.clockStateFilePath);
  if (!file.open(QIODevice::WriteOnly) ||
      file.write(encoded) != encoded.size() || !file.commit()) {
    if (error != nullptr) {
      *error = QStringLiteral("无法保存授权时间状态：%1")
                   .arg(file.errorString());
    }
    return false;
  }
  if (config.mirrorClockStateInRegistry) {
    if (config.clockStateRegistryPath.isEmpty() ||
        config.clockStateRegistryValue.isEmpty()) {
      if (error != nullptr) {
        *error = QStringLiteral("授权时间注册表位置无效");
      }
      return false;
    }
    QSettings settings(config.clockStateRegistryPath,
                       QSettings::NativeFormat);
    settings.setValue(config.clockStateRegistryValue, encoded);
    settings.sync();
    if (settings.status() != QSettings::NoError) {
      if (error != nullptr) {
        *error = QStringLiteral("无法保存授权时间注册表镜像");
      }
      return false;
    }
  }
  return true;
}

struct TrialStateReadResult {
  bool present = false;
  bool valid = false;
  QDateTime activatedAtUtc;
  QDateTime expiresAtUtc;
  QString error;
};

QByteArray trialStateJson(const QDateTime &activatedAtUtc,
                          const QDateTime &expiresAtUtc) {
  QJsonObject object;
  object.insert(QStringLiteral("schema"), 1);
  object.insert(QStringLiteral("activated_at_utc"),
                normalizedUtcText(activatedAtUtc));
  object.insert(QStringLiteral("expires_at_utc"),
                normalizedUtcText(expiresAtUtc));
  return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

TrialStateReadResult parseTrialStateJson(const QByteArray &json) {
  TrialStateReadResult result;
  result.present = true;
  QJsonParseError parseError;
  const QJsonDocument document = QJsonDocument::fromJson(json, &parseError);
  if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
    result.error = QStringLiteral("试用状态格式损坏");
    return result;
  }
  const QJsonObject object = document.object();
  if (object.value(QStringLiteral("schema")).toInt(-1) != 1 ||
      !object.value(QStringLiteral("activated_at_utc")).isString() ||
      !object.value(QStringLiteral("expires_at_utc")).isString()) {
    result.error = QStringLiteral("试用状态字段无效");
    return result;
  }
  result.activatedAtUtc =
      parseUtcText(object.value(QStringLiteral("activated_at_utc")).toString());
  result.expiresAtUtc =
      parseUtcText(object.value(QStringLiteral("expires_at_utc")).toString());
  if (!result.activatedAtUtc.isValid() || !result.expiresAtUtc.isValid() ||
      result.activatedAtUtc >= result.expiresAtUtc) {
    result.error = QStringLiteral("试用状态时间范围无效");
    return result;
  }
  result.valid = true;
  return result;
}

QByteArray encodeProtectedPayload(const QByteArray &plain, bool protect,
                                  QString *error) {
  if (!protect) {
    return plain;
  }
#ifdef Q_OS_WIN
  return protectClockState(plain, error);
#else
  if (error != nullptr) {
    *error = QStringLiteral("当前平台不支持安全的状态加密存储");
  }
  return {};
#endif
}

QByteArray decodeProtectedPayload(const QByteArray &encoded, bool protect,
                                  QString *error) {
  if (encoded.isEmpty() || encoded.size() > kMaximumClockStateBytes) {
    if (error != nullptr) {
      *error = encoded.isEmpty() ? QStringLiteral("加密状态为空")
                                 : QStringLiteral("加密状态大小无效");
    }
    return {};
  }
  if (!protect) {
    return encoded;
  }
#ifdef Q_OS_WIN
  return unprotectClockState(encoded, error);
#else
  if (error != nullptr) {
    *error = QStringLiteral("当前平台不支持安全的状态解密");
  }
  return {};
#endif
}

TrialStateReadResult readTrialStateFile(
    const ApplicationLicenseConfiguration &config) {
  TrialStateReadResult result;
  if (config.trialStateFilePath.isEmpty()) {
    return result;
  }
  QFile file(config.trialStateFilePath);
  if (!file.exists()) {
    return result;
  }
  result.present = true;
  if (!file.open(QIODevice::ReadOnly)) {
    result.error = QStringLiteral("无法读取试用状态：%1").arg(file.errorString());
    return result;
  }
  const QByteArray plain =
      decodeProtectedPayload(file.readAll(), config.protectClockState, &result.error);
  if (plain.isEmpty()) {
    return result;
  }
  return parseTrialStateJson(plain);
}

TrialStateReadResult readTrialStateRegistry(
    const ApplicationLicenseConfiguration &config) {
  TrialStateReadResult result;
  if (!config.mirrorClockStateInRegistry ||
      config.trialStateRegistryPath.isEmpty() ||
      config.trialStateRegistryValue.isEmpty()) {
    return result;
  }
  QSettings settings(config.trialStateRegistryPath, QSettings::NativeFormat);
  if (!settings.contains(config.trialStateRegistryValue)) {
    return result;
  }
  result.present = true;
  const QByteArray encoded =
      settings.value(config.trialStateRegistryValue).toByteArray();
  const QByteArray plain =
      decodeProtectedPayload(encoded, config.protectClockState, &result.error);
  if (plain.isEmpty()) {
    return result;
  }
  return parseTrialStateJson(plain);
}

bool writeTrialState(const ApplicationLicenseConfiguration &config,
                     const QDateTime &activatedAtUtc,
                     const QDateTime &expiresAtUtc, QString *error) {
  const QByteArray encoded = encodeProtectedPayload(
      trialStateJson(activatedAtUtc, expiresAtUtc), config.protectClockState,
      error);
  if (encoded.isEmpty()) {
    return false;
  }
  if (!config.trialStateFilePath.isEmpty()) {
    const QFileInfo stateInfo(config.trialStateFilePath);
    if (!QDir().mkpath(stateInfo.absolutePath())) {
      if (error != nullptr) {
        *error = QStringLiteral("无法创建试用状态目录");
      }
      return false;
    }
    QSaveFile file(config.trialStateFilePath);
    if (!file.open(QIODevice::WriteOnly) ||
        file.write(encoded) != encoded.size() || !file.commit()) {
      if (error != nullptr) {
        *error = QStringLiteral("无法保存试用状态：%1").arg(file.errorString());
      }
      return false;
    }
  }
  if (config.mirrorClockStateInRegistry &&
      !config.trialStateRegistryPath.isEmpty() &&
      !config.trialStateRegistryValue.isEmpty()) {
    QSettings settings(config.trialStateRegistryPath, QSettings::NativeFormat);
    settings.setValue(config.trialStateRegistryValue, encoded);
    settings.sync();
    if (settings.status() != QSettings::NoError) {
      if (error != nullptr) {
        *error = QStringLiteral("无法保存试用状态注册表镜像");
      }
      return false;
    }
  }
  return true;
}

ApplicationLicenseStatus statusForParsedLicense(
    const ParsedLicense &license, const ApplicationLicenseConfiguration &config,
    const QString &localMachineCode) {
  ApplicationLicenseStatus status;
  status.reason = ApplicationLockReason::LicenseInvalid;
  status.issuedAtUtc = license.issuedAtUtc;
  status.notBeforeUtc = license.notBeforeUtc;
  status.expiresAtUtc = license.expiresAtUtc;
  status.licenseId = license.licenseId;
  status.customer = license.customer;
  status.licensedMachineCode = license.machineCode;
  status.localMachineCode = localMachineCode;
  status.licenseFilePath = config.licenseFilePath;
  return status;
}

} // namespace

ApplicationLicenseConfiguration defaultApplicationLicenseConfiguration() {
  ApplicationLicenseConfiguration config;
  const QString appDirectory = QCoreApplication::applicationDirPath();
  const QString localDataDir =
      QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
          .absolutePath();
  config.userLicenseFilePath =
      QDir(localDataDir).filePath(QString::fromLatin1(kLicenseFileName));
  const QString adjacentPath =
      QDir(appDirectory).filePath(QString::fromLatin1(kLicenseFileName));
  const QString assetsPath =
      QDir(appDirectory).filePath(QStringLiteral("assets/license.json"));
  const QString parentPath = QDir::cleanPath(
      QDir(appDirectory).filePath(QStringLiteral("../license.json")));
  const QString programDataPath =
      QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation))
          .filePath(QStringLiteral("XDCLAB/EyeTrackingProV1Special/license.json"));
  if (QFileInfo::exists(config.userLicenseFilePath)) {
    config.licenseFilePath = config.userLicenseFilePath;
  } else if (QFileInfo::exists(adjacentPath)) {
    config.licenseFilePath = adjacentPath;
  } else if (QFileInfo::exists(assetsPath)) {
    config.licenseFilePath = assetsPath;
  } else if (QFileInfo::exists(parentPath)) {
    config.licenseFilePath = parentPath;
  } else if (QFileInfo::exists(programDataPath)) {
    config.licenseFilePath = programDataPath;
  } else {
    config.licenseFilePath = adjacentPath;
  }
  config.clockStateFilePath =
      QDir(localDataDir).filePath(QString::fromLatin1(kClockStateFileName));
  config.clockStateRegistryPath =
      QString::fromLatin1(kClockStateRegistryPath);
  config.clockStateRegistryValue =
      QString::fromLatin1(kClockStateRegistryValue);
  config.trialStateFilePath =
      QDir(localDataDir).filePath(QString::fromLatin1(kTrialStateFileName));
  config.trialStateRegistryPath =
      QString::fromLatin1(kClockStateRegistryPath);
  config.trialStateRegistryValue =
      QString::fromLatin1(kTrialStateRegistryValue);
  config.publicKeyModulus = QByteArray::fromBase64(
      QByteArray(kApplicationLicensePublicModulusBase64));
  config.publicKeyExponent = QByteArray::fromBase64(
      QByteArray(kApplicationLicensePublicExponentBase64));
  return config;
}

ApplicationLicensePathResult
applicationLicensePathFromArguments(const QStringList &arguments) {
  ApplicationLicensePathResult result;
  bool optionSeen = false;
  for (qsizetype index = 1; index < arguments.size(); ++index) {
    const QString argument = arguments.at(index);
    if (argument.startsWith(QStringLiteral("--license-file="))) {
      if (optionSeen) {
        result.error = QStringLiteral("--license-file 不能重复指定");
        return result;
      }
      const QString path =
          argument.mid(QStringLiteral("--license-file=").size()).trimmed();
      if (path.isEmpty()) {
        result.error = QStringLiteral("--license-file 缺少许可证路径");
        return result;
      }
      result.path = path;
      optionSeen = true;
      continue;
    }
    if (argument == QStringLiteral("--license-file")) {
      if (optionSeen) {
        result.error = QStringLiteral("--license-file 不能重复指定");
        return result;
      }
      if (index + 1 >= arguments.size()) {
        result.error = QStringLiteral("--license-file 缺少许可证路径");
        return result;
      }
      const QString path = arguments.at(index + 1).trimmed();
      if (path.isEmpty() || path.startsWith(QLatin1Char('-'))) {
        result.error = QStringLiteral("--license-file 缺少有效的许可证路径");
        return result;
      }
      result.path = path;
      optionSeen = true;
      ++index;
    }
  }
  return result;
}

QString applicationMachineCode() {
  const QByteArray machineId = QSysInfo::machineUniqueId();
  if (machineId.isEmpty()) {
    return {};
  }
  const QByteArray digest = QCryptographicHash::hash(
      QByteArray("XDCLAB Eye Tracking Lite\n") + machineId,
      QCryptographicHash::Sha256);
  return groupedMachineCode(digest.toHex());
}

bool verifyApplicationLicenseSignatureForTest(
    const QByteArray &payload, const QByteArray &signature,
    const QByteArray &publicKeyModulus, const QByteArray &publicKeyExponent) {
#ifdef Q_OS_WIN
  if (payload.isEmpty() || signature.isEmpty() ||
      publicKeyModulus.size() < 256 || publicKeyExponent.isEmpty() ||
      publicKeyExponent.size() > 8) {
    return false;
  }
  BCRYPT_ALG_HANDLE algorithm = nullptr;
  BCRYPT_KEY_HANDLE key = nullptr;
  const auto closeHandles = [&] {
    if (key != nullptr) {
      BCryptDestroyKey(key);
    }
    if (algorithm != nullptr) {
      BCryptCloseAlgorithmProvider(algorithm, 0);
    }
  };
  if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_RSA_ALGORITHM, nullptr,
                                  0) < 0) {
    closeHandles();
    return false;
  }
  BCRYPT_RSAKEY_BLOB header{};
  header.Magic = BCRYPT_RSAPUBLIC_MAGIC;
  header.BitLength = static_cast<ULONG>(publicKeyModulus.size() * 8);
  header.cbPublicExp = static_cast<ULONG>(publicKeyExponent.size());
  header.cbModulus = static_cast<ULONG>(publicKeyModulus.size());
  QByteArray blob(static_cast<qsizetype>(sizeof(header)) +
                      publicKeyExponent.size() + publicKeyModulus.size(),
                  Qt::Uninitialized);
  std::memcpy(blob.data(), &header, sizeof(header));
  std::memcpy(blob.data() + sizeof(header), publicKeyExponent.constData(),
              static_cast<std::size_t>(publicKeyExponent.size()));
  std::memcpy(blob.data() + sizeof(header) + publicKeyExponent.size(),
              publicKeyModulus.constData(),
              static_cast<std::size_t>(publicKeyModulus.size()));
  if (BCryptImportKeyPair(
          algorithm, nullptr, BCRYPT_RSAPUBLIC_BLOB, &key,
          reinterpret_cast<PUCHAR>(blob.data()), static_cast<ULONG>(blob.size()),
          0) < 0) {
    closeHandles();
    return false;
  }
  const QByteArray digest =
      QCryptographicHash::hash(payload, QCryptographicHash::Sha256);
  BCRYPT_PKCS1_PADDING_INFO padding{};
  padding.pszAlgId = BCRYPT_SHA256_ALGORITHM;
  const NTSTATUS verifyStatus = BCryptVerifySignature(
      key, &padding,
      reinterpret_cast<PUCHAR>(const_cast<char *>(digest.constData())),
      static_cast<ULONG>(digest.size()),
      reinterpret_cast<PUCHAR>(const_cast<char *>(signature.constData())),
      static_cast<ULONG>(signature.size()), BCRYPT_PAD_PKCS1);
  closeHandles();
  return verifyStatus >= 0;
#else
  Q_UNUSED(payload)
  Q_UNUSED(signature)
  Q_UNUSED(publicKeyModulus)
  Q_UNUSED(publicKeyExponent)
  return false;
#endif
}

ApplicationLicenseGuard::ApplicationLicenseGuard(
    ApplicationLicenseConfiguration configuration)
    : configuration_(std::move(configuration)) {}

void ApplicationLicenseGuard::setLicenseFilePath(const QString &path) {
  configuration_.licenseFilePath = path;
}

bool ApplicationLicenseGuard::checkAndPersistClockHighWater(
    const QDateTime &effectiveTime, ApplicationLicenseStatus *status) {
  if (!clockStateLoaded_) {
    const ClockStateReadResult fileState = readClockStateFile(configuration_);
    const ClockStateReadResult registryState =
        readClockStateRegistry(configuration_);
    if ((fileState.present && !fileState.valid) ||
        (registryState.present && !registryState.valid)) {
      clockStateError_ = !fileState.valid && fileState.present
                             ? fileState.error
                             : registryState.error;
    } else {
      if (fileState.valid) {
        persistedHighWaterUtc_ = fileState.highWaterUtc;
      }
      if (registryState.valid &&
          (!persistedHighWaterUtc_.isValid() ||
           registryState.highWaterUtc > persistedHighWaterUtc_)) {
        persistedHighWaterUtc_ = registryState.highWaterUtc;
      }
    }
    clockStateLoaded_ = true;
  }
  if (!clockStateError_.isEmpty()) {
    status->reason = ApplicationLockReason::ClockStateUnavailable;
    status->diagnostic = clockStateError_;
    return false;
  }

  QDateTime trustedHighWaterUtc = persistedHighWaterUtc_;
  if (sessionHighWaterUtc_.isValid() &&
      (!trustedHighWaterUtc.isValid() ||
       sessionHighWaterUtc_ > trustedHighWaterUtc)) {
    trustedHighWaterUtc = sessionHighWaterUtc_;
  }
  if (trustedHighWaterUtc.isValid() &&
      effectiveTime.addSecs(kClockRollbackToleranceSeconds) <
          trustedHighWaterUtc) {
    status->reason = ApplicationLockReason::ClockRollback;
    status->diagnostic = QStringLiteral("系统时间早于本机已记录的可信时间 %1")
                             .arg(normalizedUtcText(trustedHighWaterUtc));
    return false;
  }

  if (!sessionHighWaterUtc_.isValid() || effectiveTime > sessionHighWaterUtc_) {
    sessionHighWaterUtc_ = effectiveTime;
  }
  const bool persistenceDue =
      !lastPersistedUtc_.isValid() ||
      lastPersistedUtc_.secsTo(sessionHighWaterUtc_) >=
          kClockStatePersistIntervalSeconds ||
      !persistedHighWaterUtc_.isValid();
  if (persistenceDue) {
    QString persistError;
    if (!writeClockState(configuration_, sessionHighWaterUtc_, &persistError)) {
      status->reason = ApplicationLockReason::ClockStateUnavailable;
      status->diagnostic = persistError;
      return false;
    }
    persistedHighWaterUtc_ = sessionHighWaterUtc_;
    lastPersistedUtc_ = sessionHighWaterUtc_;
  }
  return true;
}

ApplicationLicenseStatus ApplicationLicenseGuard::evaluateAutoTrial(
    const QDateTime &effectiveTime, const QString &localMachineCode) {
  ApplicationLicenseStatus status;
  status.localMachineCode = localMachineCode;
  status.licenseId = QStringLiteral("TRIAL-%1D").arg(std::max(1, configuration_.autoTrialDays));
  status.customer = QStringLiteral("首次启动自动试用");

  const TrialStateReadResult fileState = readTrialStateFile(configuration_);
  const TrialStateReadResult regState = readTrialStateRegistry(configuration_);
  if ((fileState.present && !fileState.valid) ||
      (regState.present && !regState.valid)) {
    status.reason = ApplicationLockReason::ClockStateUnavailable;
    status.diagnostic = (fileState.present && !fileState.valid)
                            ? fileState.error
                            : regState.error;
    return status;
  }

  QDateTime activatedAtUtc;
  QDateTime expiresAtUtc;
  bool needsPersist = false;
  if (!fileState.present && !regState.present) {
    // First launch on this machine: auto-activate for N days from now.
    activatedAtUtc = effectiveTime;
    expiresAtUtc = effectiveTime.addDays(std::max(1, configuration_.autoTrialDays));
    needsPersist = true;
  } else if (fileState.valid && regState.valid) {
    // Take earliest activation & earliest expiry so tampering one copy cannot extend trial.
    activatedAtUtc = std::min(fileState.activatedAtUtc, regState.activatedAtUtc);
    expiresAtUtc = std::min(fileState.expiresAtUtc, regState.expiresAtUtc);
    if (fileState.activatedAtUtc != regState.activatedAtUtc ||
        fileState.expiresAtUtc != regState.expiresAtUtc) {
      needsPersist = true;
    }
  } else {
    // One copy was deleted; trust and restore from the intact surviving copy.
    const TrialStateReadResult &surviving = fileState.valid ? fileState : regState;
    activatedAtUtc = surviving.activatedAtUtc;
    expiresAtUtc = surviving.expiresAtUtc;
    needsPersist = true;
  }

  if (needsPersist) {
    QString writeErr;
    if (!writeTrialState(configuration_, activatedAtUtc, expiresAtUtc, &writeErr)) {
      status.reason = ApplicationLockReason::ClockStateUnavailable;
      status.diagnostic = writeErr;
      return status;
    }
  }

  status.issuedAtUtc = activatedAtUtc;
  status.notBeforeUtc = activatedAtUtc;
  status.expiresAtUtc = expiresAtUtc;

  if (effectiveTime.addSecs(kClockRollbackToleranceSeconds) < activatedAtUtc) {
    status.reason = ApplicationLockReason::ClockRollback;
    status.diagnostic = QStringLiteral("系统时间早于首次激活时间 %1")
                            .arg(normalizedUtcText(activatedAtUtc));
    return status;
  }
  if (!checkAndPersistClockHighWater(effectiveTime, &status)) {
    return status;
  }
  if (effectiveTime >= expiresAtUtc) {
    status.reason = ApplicationLockReason::LicenseExpired;
    return status;
  }

  status.reason = ApplicationLockReason::None;
  const qint64 millisecondsRemaining = effectiveTime.msecsTo(expiresAtUtc);
  status.secondsRemaining =
      (millisecondsRemaining + kMillisecondsPerSecond - 1) /
      kMillisecondsPerSecond;
  const qint64 roundedDays =
      (status.secondsRemaining + kSecondsPerDay - 1) / kSecondsPerDay;
  status.daysRemaining = static_cast<int>(std::min<qint64>(
      roundedDays, std::numeric_limits<int>::max()));
  status.warning = false;
  return status;
}

ApplicationLicenseStatus
ApplicationLicenseGuard::evaluate(const QDateTime &now) {
  const QDateTime effectiveTime =
      (now.isValid() ? now : QDateTime::currentDateTimeUtc()).toUTC();
  ApplicationLicenseStatus status;
  status.licenseFilePath = configuration_.licenseFilePath;
  status.localMachineCode = configuration_.localMachineCodeOverride.isEmpty()
                                ? applicationMachineCode()
                                : configuration_.localMachineCodeOverride;
  if (configuration_.bypassLicenseCheck) {
    status.reason = ApplicationLockReason::None;
    status.warning = false;
    status.diagnostic = QStringLiteral("开发/内测免授权模式");
    return status;
  }
  if (!effectiveTime.isValid()) {
    status.reason = ApplicationLockReason::ClockStateUnavailable;
    status.diagnostic = QStringLiteral("系统 UTC 时间无效");
    return status;
  }

  // If no explicit file exists at licenseFilePath, check userLicenseFilePath (for installed renewal keys).
  if (configuration_.licenseDocumentOverrideForTest.isEmpty() &&
      !QFileInfo::exists(configuration_.licenseFilePath) &&
      !configuration_.userLicenseFilePath.isEmpty() &&
      QFileInfo::exists(configuration_.userLicenseFilePath)) {
    configuration_.licenseFilePath = configuration_.userLicenseFilePath;
    status.licenseFilePath = configuration_.licenseFilePath;
  }

  QString readError;
  const QByteArray document = readLicenseDocument(configuration_, &readError);
  if (document.isEmpty()) {
    const bool filePresent = QFileInfo::exists(configuration_.licenseFilePath);
    if (!filePresent && configuration_.autoTrialEnabled) {
      return evaluateAutoTrial(effectiveTime, status.localMachineCode);
    }
    status.reason = filePresent
                        ? ApplicationLockReason::LicenseInvalid
                        : ApplicationLockReason::LicenseMissing;
    status.diagnostic = readError;
    return status;
  }

  ParsedLicense license;
  QString parseError;
  if (!parseLicenseDocument(document, &license, &parseError)) {
    status.reason = ApplicationLockReason::LicenseInvalid;
    status.diagnostic = parseError;
    return status;
  }
  status = statusForParsedLicense(license, configuration_,
                                  status.localMachineCode);
  const bool signatureValid = configuration_.signatureVerifierForTest
                                  ? configuration_.signatureVerifierForTest(
                                        license.canonicalPayload,
                                        license.signature)
                                  : verifyApplicationLicenseSignatureForTest(
                                        license.canonicalPayload,
                                        license.signature,
                                        configuration_.publicKeyModulus,
                                        configuration_.publicKeyExponent);
  if (!signatureValid) {
    status.reason = ApplicationLockReason::LicenseInvalid;
    status.diagnostic = QStringLiteral("RSA-SHA256 签名验证失败");
    return status;
  }

  if (!license.machineCode.isEmpty() &&
      (status.localMachineCode.isEmpty() ||
       normalizedMachineCode(license.machineCode) !=
           normalizedMachineCode(status.localMachineCode))) {
    status.reason = ApplicationLockReason::MachineMismatch;
    status.diagnostic = status.localMachineCode.isEmpty()
                            ? QStringLiteral("无法获取本机机器码")
                            : QStringLiteral("许可证机器码与本机不一致");
    return status;
  }

  if (effectiveTime.addSecs(kClockRollbackToleranceSeconds) <
      license.issuedAtUtc) {
    status.reason = ApplicationLockReason::ClockRollback;
    status.diagnostic = QStringLiteral("系统时间早于许可证签发时间");
    return status;
  }
  if (effectiveTime < license.notBeforeUtc) {
    status.reason = ApplicationLockReason::LicenseNotYetValid;
    return status;
  }

  if (!checkAndPersistClockHighWater(effectiveTime, &status)) {
    return status;
  }

  if (effectiveTime >= license.expiresAtUtc) {
    status.reason = ApplicationLockReason::LicenseExpired;
    return status;
  }

  status.reason = ApplicationLockReason::None;
  const qint64 millisecondsRemaining =
      effectiveTime.msecsTo(license.expiresAtUtc);
  status.secondsRemaining =
      (millisecondsRemaining + kMillisecondsPerSecond - 1) /
      kMillisecondsPerSecond;
  const qint64 roundedDays =
      (status.secondsRemaining + kSecondsPerDay - 1) / kSecondsPerDay;
  status.daysRemaining = static_cast<int>(std::min<qint64>(
      roundedDays, std::numeric_limits<int>::max()));
  status.warning =
      millisecondsRemaining <=
      static_cast<qint64>(kApplicationLicenseWarningDays) *
          kMillisecondsPerDay;
  return status;
}

QByteArray decodeActivationCodeToJson(const QString &codeOrJson, QString *error) {
  const QString trimmed = codeOrJson.trimmed();
  if (trimmed.isEmpty()) {
    if (error != nullptr) *error = QStringLiteral("授权码为空");
    return {};
  }
  if (trimmed.startsWith(QLatin1Char('{'))) {
    return trimmed.toUtf8();
  }
  QString compact = trimmed;
  compact.remove(QRegularExpression(QStringLiteral("\\s+")));
  const QString prefix = QString::fromLatin1(kActivationCodePrefix);
  if (compact.startsWith(prefix, Qt::CaseInsensitive)) {
    compact = compact.mid(prefix.size());
  }
  QByteArray decoded = QByteArray::fromBase64(
      compact.toLatin1(), QByteArray::Base64UrlEncoding);
  if (!decoded.trimmed().startsWith('{')) {
    decoded = QByteArray::fromBase64(compact.toLatin1());
  }
  if (!decoded.trimmed().startsWith('{')) {
    if (error != nullptr) *error = QStringLiteral("无法识别的授权码格式，请检查是否复制完整");
    return {};
  }
  return decoded;
}

bool installSignedLicenseFromInput(const QString &codeOrJson,
                                   const ApplicationLicenseConfiguration &config,
                                   ApplicationLicenseStatus *outStatus,
                                   QString *error) {
  QString decodeErr;
  const QByteArray jsonDoc = decodeActivationCodeToJson(codeOrJson, &decodeErr);
  if (jsonDoc.isEmpty()) {
    if (error != nullptr) *error = decodeErr;
    return false;
  }
  ApplicationLicenseConfiguration verifyConfig = config;
  verifyConfig.bypassLicenseCheck = false;
  verifyConfig.autoTrialEnabled = false;
  verifyConfig.licenseDocumentOverrideForTest = jsonDoc;
  ApplicationLicenseGuard verifier(verifyConfig);
  const ApplicationLicenseStatus status = verifier.evaluate();
  if (outStatus != nullptr) {
    *outStatus = status;
  }
  if (status.locked()) {
    if (error != nullptr) {
      *error = status.diagnostic.isEmpty()
                   ? applicationLockDescriptionText(status)
                   : status.diagnostic;
    }
    return false;
  }
  const QString targetPath = !config.userLicenseFilePath.isEmpty()
                                 ? config.userLicenseFilePath
                                 : config.licenseFilePath;
  const QFileInfo info(targetPath);
  if (!QDir().mkpath(info.absolutePath())) {
    if (error != nullptr) *error = QStringLiteral("无法创建授权保存目录");
    return false;
  }
  QSaveFile out(targetPath);
  if (!out.open(QIODevice::WriteOnly) || out.write(jsonDoc) != jsonDoc.size() ||
      !out.commit()) {
    if (error != nullptr) {
      *error = QStringLiteral("无法写入授权文件：%1").arg(out.errorString());
    }
    return false;
  }
  return true;
}

QString applicationLicenseWarningText(const ApplicationLicenseStatus &status) {
  Q_UNUSED(status)
  // Do not expose license lifetime or expiration state in customer-facing UI.
  return {};
}

QString applicationLicenseExpiryText(const ApplicationLicenseStatus &status) {
  if (!status.expiresAtUtc.isValid()) {
    return {};
  }
  return status.expiresAtUtc.toOffsetFromUtc(8 * 60 * 60).toString(
      QStringLiteral("yyyy年M月d日 HH:mm（北京时间）"));
}

QString applicationLockErrorCode(const ApplicationLicenseStatus &status) {
  switch (status.reason) {
  case ApplicationLockReason::LicenseMissing:
    return QStringLiteral("XD-1001");
  case ApplicationLockReason::LicenseInvalid:
    return QStringLiteral("XD-1002");
  case ApplicationLockReason::LicenseNotYetValid:
    return QStringLiteral("XD-1003");
  case ApplicationLockReason::LicenseExpired:
    return QStringLiteral("XD-1004");
  case ApplicationLockReason::MachineMismatch:
    return QStringLiteral("XD-1005");
  case ApplicationLockReason::ClockRollback:
    return QStringLiteral("XD-1006");
  case ApplicationLockReason::ClockStateUnavailable:
    return QStringLiteral("XD-1007");
  case ApplicationLockReason::None:
    return {};
  }
  return QStringLiteral("XD-1099");
}

QString applicationLockTitleText(const ApplicationLicenseStatus &status) {
  return status.locked() ? QStringLiteral("软件出现错误") : QString();
}

QString applicationLockDescriptionText(const ApplicationLicenseStatus &status) {
  return status.locked()
             ? QStringLiteral("软件暂时无法继续运行。\n"
                              "请联系 XDCLAB 技术支持。")
             : QString();
}

QString applicationLockDetailText(const ApplicationLicenseStatus &status) {
  const QString errorCode = applicationLockErrorCode(status);
  return errorCode.isEmpty()
             ? QString()
             : QStringLiteral("错误代码：%1").arg(errorCode);
}

QByteArray applicationLicenseCanonicalPayloadForTest(
    const QByteArray &licenseDocument, QString *error) {
  ParsedLicense license;
  if (!parseLicenseDocument(licenseDocument, &license, error)) {
    return {};
  }
  return license.canonicalPayload;
}

} // namespace etcap
