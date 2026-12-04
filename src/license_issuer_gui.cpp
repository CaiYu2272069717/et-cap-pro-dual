#include "application_license.h"
#include "dialog_theme.h"
#include "license_public_key.h"
#include "window_chrome.h"
#include "../keys/license_private_key_blob.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QStandardPaths>
#include <QtGui/QClipboard>
#include <QtGui/QFont>
#include <QtWidgets/QApplication>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QWidget>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#endif

#include <cstring>
#include <iostream>

namespace {

constexpr auto kProductName = "XDCLAB Eye Tracking Lite";

QByteArray b64UrlNoPad(const QString &value) {
  return value.toUtf8().toBase64(QByteArray::Base64UrlEncoding |
                                 QByteArray::OmitTrailingEquals);
}

QByteArray signRsaSha256Cng(const QByteArray &payload, QString *error) {
#ifdef Q_OS_WIN
  const QByteArray e = QByteArray::fromBase64(etcap::internal_issuer::kPrivExponentBase64);
  const QByteArray n = QByteArray::fromBase64(etcap::internal_issuer::kPrivModulusBase64);
  const QByteArray p = QByteArray::fromBase64(etcap::internal_issuer::kPrivPrime1Base64);
  const QByteArray q = QByteArray::fromBase64(etcap::internal_issuer::kPrivPrime2Base64);
  if (e.isEmpty() || n.size() != 256 || p.size() != 128 || q.size() != 128) {
    if (error) *error = QStringLiteral("内置 RSA 私钥参数无效");
    return {};
  }

  BCRYPT_ALG_HANDLE alg = nullptr;
  BCRYPT_KEY_HANDLE key = nullptr;
  auto cleanup = [&] {
    if (key) BCryptDestroyKey(key);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
  };
  if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_RSA_ALGORITHM, nullptr, 0) < 0) {
    cleanup();
    if (error) *error = QStringLiteral("无法打开 Windows CNG RSA 提供程序");
    return {};
  }

  BCRYPT_RSAKEY_BLOB hdr{};
  hdr.Magic = BCRYPT_RSAPRIVATE_MAGIC;
  hdr.BitLength = static_cast<ULONG>(n.size() * 8);
  hdr.cbPublicExp = static_cast<ULONG>(e.size());
  hdr.cbModulus = static_cast<ULONG>(n.size());
  hdr.cbPrime1 = static_cast<ULONG>(p.size());
  hdr.cbPrime2 = static_cast<ULONG>(q.size());

  QByteArray blob(static_cast<qsizetype>(sizeof(hdr)) + e.size() + n.size() + p.size() + q.size(),
                  Qt::Uninitialized);
  char *dst = blob.data();
  std::memcpy(dst, &hdr, sizeof(hdr)); dst += sizeof(hdr);
  std::memcpy(dst, e.constData(), static_cast<std::size_t>(e.size())); dst += e.size();
  std::memcpy(dst, n.constData(), static_cast<std::size_t>(n.size())); dst += n.size();
  std::memcpy(dst, p.constData(), static_cast<std::size_t>(p.size())); dst += p.size();
  std::memcpy(dst, q.constData(), static_cast<std::size_t>(q.size()));

  if (BCryptImportKeyPair(alg, nullptr, BCRYPT_RSAPRIVATE_BLOB, &key,
                          reinterpret_cast<PUCHAR>(blob.data()),
                          static_cast<ULONG>(blob.size()), 0) < 0) {
    cleanup();
    if (error) *error = QStringLiteral("无法导入 RSA 私钥");
    return {};
  }

  const QByteArray digest = QCryptographicHash::hash(payload, QCryptographicHash::Sha256);
  BCRYPT_PKCS1_PADDING_INFO pad{};
  pad.pszAlgId = BCRYPT_SHA256_ALGORITHM;
  ULONG sigLen = 0;
  if (BCryptSignHash(key, &pad,
                     reinterpret_cast<PUCHAR>(const_cast<char *>(digest.constData())),
                     static_cast<ULONG>(digest.size()), nullptr, 0, &sigLen,
                     BCRYPT_PAD_PKCS1) < 0 || sigLen == 0) {
    cleanup();
    if (error) *error = QStringLiteral("无法计算 RSA 签名长度");
    return {};
  }
  QByteArray sig(static_cast<qsizetype>(sigLen), Qt::Uninitialized);
  if (BCryptSignHash(key, &pad,
                     reinterpret_cast<PUCHAR>(const_cast<char *>(digest.constData())),
                     static_cast<ULONG>(digest.size()),
                     reinterpret_cast<PUCHAR>(sig.data()), sigLen, &sigLen,
                     BCRYPT_PAD_PKCS1) < 0) {
    cleanup();
    if (error) *error = QStringLiteral("RSA 签名失败");
    return {};
  }
  sig.resize(static_cast<qsizetype>(sigLen));
  cleanup();
  return sig;
#else
  Q_UNUSED(payload)
  if (error) *error = QStringLiteral("仅支持 Windows 平台");
  return {};
#endif
}

struct IssuedLicenseBundle {
  bool ok = false;
  QString licenseId;
  QDateTime startUtc;
  QDateTime expiresUtc;
  QByteArray jsonBytes;
  QString activationCode;
  QString error;
};

IssuedLicenseBundle issueLicense(const QString &customerRaw, int durationValue,
                                 bool unitIsMinutes,
                                 const QString &machineCodeRaw) {
  IssuedLicenseBundle out;
  const QString customer = customerRaw.trimmed().isEmpty()
                               ? QStringLiteral("ProV1-Client")
                               : customerRaw.trimmed();
  const int safeVal = std::clamp(durationValue, 1, 3650);
  QString machineCode = machineCodeRaw.trimmed().toUpper();

  const QDateTime nowUtc = QDateTime::currentDateTimeUtc();
  const QDateTime startUtc = nowUtc;
  const QDateTime expiresUtc =
      unitIsMinutes ? startUtc.addSecs(static_cast<qint64>(safeVal) * 60)
                    : startUtc.addDays(safeVal);
  const auto fmtUtc = [](const QDateTime &dt) {
    return dt.toUTC().toString(QStringLiteral("yyyy-MM-dd'T'HH:mm:ss'Z'"));
  };
  const QString licenseId = QStringLiteral("PROV1-%1-%2%3")
                                .arg(nowUtc.toString(QStringLiteral("yyyyMMdd-HHmmss")))
                                .arg(safeVal)
                                .arg(unitIsMinutes ? QStringLiteral("M") : QStringLiteral("D"));

  QByteArray payload("XDCLAB-OFFLINE-LICENSE-V1\n");
  payload += "schema=1\n";
  payload += "product_b64=" + b64UrlNoPad(QString::fromLatin1(kProductName)) + '\n';
  payload += "license_id_b64=" + b64UrlNoPad(licenseId) + '\n';
  payload += "customer_b64=" + b64UrlNoPad(customer) + '\n';
  payload += "issued_at_utc=" + fmtUtc(startUtc).toLatin1() + '\n';
  payload += "not_before_utc=" + fmtUtc(startUtc).toLatin1() + '\n';
  payload += "expires_at_utc=" + fmtUtc(expiresUtc).toLatin1() + '\n';
  payload += "machine_code_b64=" + b64UrlNoPad(machineCode) + '\n';

  QString signErr;
  const QByteArray sig = signRsaSha256Cng(payload, &signErr);
  if (sig.isEmpty()) {
    out.error = signErr;
    return out;
  }

  // Self-verify against the embedded public key to guarantee 100% client acceptance.
  const QByteArray pubN = QByteArray::fromBase64(etcap::kApplicationLicensePublicModulusBase64);
  const QByteArray pubE = QByteArray::fromBase64(etcap::kApplicationLicensePublicExponentBase64);
  if (!etcap::verifyApplicationLicenseSignatureForTest(payload, sig, pubN, pubE)) {
    out.error = QStringLiteral("自检失败：生成的签名与公钥不匹配");
    return out;
  }

  QJsonObject obj;
  obj.insert(QStringLiteral("schema"), 1);
  obj.insert(QStringLiteral("product"), QString::fromLatin1(kProductName));
  obj.insert(QStringLiteral("license_id"), licenseId);
  obj.insert(QStringLiteral("customer"), customer);
  obj.insert(QStringLiteral("issued_at_utc"), fmtUtc(startUtc));
  obj.insert(QStringLiteral("not_before_utc"), fmtUtc(startUtc));
  obj.insert(QStringLiteral("expires_at_utc"), fmtUtc(expiresUtc));
  obj.insert(QStringLiteral("machine_code"), machineCode);
  obj.insert(QStringLiteral("signature"), QString::fromLatin1(sig.toBase64()));

  const QByteArray compactJson = QJsonDocument(obj).toJson(QJsonDocument::Compact);
  const QByteArray prettyJson = QJsonDocument(obj).toJson(QJsonDocument::Indented);

  out.ok = true;
  out.licenseId = licenseId;
  out.startUtc = startUtc;
  out.expiresUtc = expiresUtc;
  out.jsonBytes = prettyJson;
  out.activationCode = QStringLiteral("XDCLAB-KEY-") +
                       QString::fromLatin1(compactJson.toBase64(
                           QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
  return out;
}

} // namespace

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  app.setApplicationName(QStringLiteral("XDCLAB 授权签发工具"));
  QFont f(QStringLiteral("Microsoft YaHei UI"));
  f.setPixelSize(14);
  app.setFont(f);
  installApplicationDialogTheme(app);

  if (app.arguments().contains(QStringLiteral("--self-test"))) {
    const IssuedLicenseBundle b = issueLicense(QStringLiteral("SelfTest"), 7, false, {});
    if (!b.ok) {
      std::cerr << "Self-test issue failed: " << b.error.toStdString() << '\n';
      return 1;
    }
    QString decErr;
    const QByteArray decoded = etcap::decodeActivationCodeToJson(b.activationCode, &decErr);
    if (decoded.isEmpty()) {
      std::cerr << "Self-test decode failed: " << decErr.toStdString() << '\n';
      return 2;
    }
    etcap::ApplicationLicenseConfiguration cfg = etcap::defaultApplicationLicenseConfiguration();
    cfg.bypassLicenseCheck = false;
    cfg.autoTrialEnabled = false;
    cfg.protectClockState = false;
    cfg.mirrorClockStateInRegistry = false;
    cfg.clockStateFilePath = QDir::temp().filePath(QStringLiteral("xdclab_issuer_selftest_clk.json"));
    QFile::remove(cfg.clockStateFilePath);
    cfg.licenseDocumentOverrideForTest = decoded;
    etcap::ApplicationLicenseGuard guard(cfg);
    const etcap::ApplicationLicenseStatus st = guard.evaluate();
    QFile::remove(cfg.clockStateFilePath);
    if (st.locked() || st.daysRemaining != 7) {
      std::cerr << "Self-test verify failed: locked=" << st.locked()
                << " days=" << st.daysRemaining
                << " diag=" << st.diagnostic.toStdString() << '\n';
      return 3;
    }
    std::cout << "license_issuer_gui self-test PASSED: " << b.licenseId.toStdString()
              << " code_len=" << b.activationCode.size() << '\n';
    return 0;
  }

  QWidget win;
  win.setWindowTitle(QStringLiteral("XDCLAB Pro V1 特供版 · 内部授权签发工具"));
  win.setMinimumSize(720, 650);
  win.resize(740, 660);
  win.setStyleSheet(QStringLiteral(
      "QWidget{background:#111114;color:#ededee;font-family:'Microsoft YaHei UI','Noto Sans CJK SC';font-size:14px;}"
      "QLabel#head{font-size:18px;font-weight:700;color:#ffffff;}"
      "QLabel#warn{font-size:12px;color:#f2a93b;}"
      "QLabel#summary{font-size:13px;color:#22c997;}"
      "QLineEdit,QSpinBox,QComboBox,QPlainTextEdit{background:#1b1b20;color:#f4f4f5;border:1px solid #3c3c46;padding:6px 10px;font-size:14px;}"
      "QComboBox QAbstractItemView{background:#1b1b20;color:#f4f4f5;selection-background-color:#d52b31;}"
      "QPushButton{background:#27272e;color:#f4f4f5;border:1px solid #494954;padding:6px 14px;font-size:13px;min-height:30px;}"
      "QPushButton:hover{background:#353540;}"
      "QPushButton#primary{background:#d52b31;border:none;font-size:14px;font-weight:600;padding:9px 22px;min-height:36px;}"
      "QPushButton#primary:hover{background:#e23a40;}"));

  auto *layout = new QVBoxLayout(&win);
  layout->setContentsMargins(24, 20, 24, 20);
  layout->setSpacing(12);

  auto *head = new QLabel(QStringLiteral("XDCLAB Pro V1 授权签发工具（内部专用）"), &win);
  head->setObjectName(QStringLiteral("head"));
  layout->addWidget(head);

  auto *warn = new QLabel(
      QStringLiteral("提示：本工具内置 RSA 签发私钥，仅限内部管理员持有，请勿随采集软件外发给客户。"), &win);
  warn->setObjectName(QStringLiteral("warn"));
  warn->setWordWrap(true);
  layout->addWidget(warn);

  auto *form = new QFormLayout();
  form->setSpacing(10);
  form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
  auto *customerEdit = new QLineEdit(QStringLiteral("ProV1-Client"), &win);
  auto *daysSpin = new QSpinBox(&win);
  daysSpin->setRange(1, 3650);
  daysSpin->setValue(7);
  daysSpin->setMinimumWidth(110);

  auto *unitCombo = new QComboBox(&win);
  unitCombo->addItem(QStringLiteral("天"));
  unitCombo->addItem(QStringLiteral("分钟"));
  unitCombo->setMinimumWidth(86);

  auto *durationContainer = new QWidget(&win);
  auto *durationVBox = new QVBoxLayout(durationContainer);
  durationVBox->setContentsMargins(0, 0, 0, 0);
  durationVBox->setSpacing(8);

  auto *inputRow = new QHBoxLayout();
  inputRow->setSpacing(10);
  inputRow->addWidget(daysSpin);
  inputRow->addWidget(unitCombo);
  inputRow->addStretch(1);
  durationVBox->addLayout(inputRow);

  auto *presetRow = new QHBoxLayout();
  presetRow->setSpacing(8);
  for (int preset : {7, 14, 30, 90}) {
    auto *pBtn = new QPushButton(QStringLiteral("%1 天").arg(preset), &win);
    pBtn->setMinimumWidth(72);
    QObject::connect(pBtn, &QPushButton::clicked, &win, [daysSpin, unitCombo, preset] {
      unitCombo->setCurrentIndex(0);
      daysSpin->setValue(preset);
    });
    presetRow->addWidget(pBtn);
  }
  auto *testMinBtn = new QPushButton(QStringLiteral("1 分钟（测试）"), &win);
  testMinBtn->setMinimumWidth(120);
  QObject::connect(testMinBtn, &QPushButton::clicked, &win, [daysSpin, unitCombo] {
    unitCombo->setCurrentIndex(1);
    daysSpin->setValue(1);
  });
  presetRow->addWidget(testMinBtn);
  presetRow->addStretch(1);
  durationVBox->addLayout(presetRow);

  auto *machineEdit = new QLineEdit(&win);
  machineEdit->setPlaceholderText(QStringLiteral("留空 = 任意电脑可用；粘贴客户设备码 = 仅限该电脑使用"));

  form->addRow(QStringLiteral("客户名称："), customerEdit);
  form->addRow(QStringLiteral("有效时长："), durationContainer);
  form->addRow(QStringLiteral("绑定设备码："), machineEdit);
  layout->addLayout(form);

  auto *genBtn = new QPushButton(QStringLiteral("生成授权码"), &win);
  genBtn->setObjectName(QStringLiteral("primary"));
  layout->addWidget(genBtn);

  auto *summaryLbl = new QLabel(QStringLiteral("点击上方按钮生成离线 RSA-2048 授权码。"), &win);
  summaryLbl->setObjectName(QStringLiteral("summary"));
  summaryLbl->setWordWrap(true);
  layout->addWidget(summaryLbl);

  auto *codeOut = new QPlainTextEdit(&win);
  codeOut->setReadOnly(true);
  codeOut->setLineWrapMode(QPlainTextEdit::WidgetWidth);
  codeOut->setPlaceholderText(QStringLiteral("生成的激活码（XDCLAB-KEY-...）将显示在此，可直接复制发给客户"));
  codeOut->setMinimumHeight(175);
  codeOut->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  layout->addWidget(codeOut, 1);

  auto *bottomRow = new QHBoxLayout();
  bottomRow->setSpacing(10);
  auto *copyBtn = new QPushButton(QStringLiteral("复制授权码"), &win);
  auto *saveJsonBtn = new QPushButton(QStringLiteral("导出 license.json"), &win);
  copyBtn->setMinimumWidth(116);
  saveJsonBtn->setMinimumWidth(148);
  copyBtn->setEnabled(false);
  saveJsonBtn->setEnabled(false);
  bottomRow->addWidget(copyBtn);
  bottomRow->addWidget(saveJsonBtn);
  bottomRow->addStretch(1);
  layout->addLayout(bottomRow);

  IssuedLicenseBundle lastBundle;
  QObject::connect(genBtn, &QPushButton::clicked, &win, [&] {
    const bool isMinutes = unitCombo->currentIndex() == 1;
    lastBundle = issueLicense(customerEdit->text(), daysSpin->value(), isMinutes, machineEdit->text());
    if (!lastBundle.ok) {
      QMessageBox::critical(&win, QStringLiteral("签发失败"), lastBundle.error);
      return;
    }
    codeOut->setPlainText(lastBundle.activationCode);
    copyBtn->setEnabled(true);
    saveJsonBtn->setEnabled(true);
    summaryLbl->setText(
        QStringLiteral("签发成功 [%1] · 生效：%2 → 过期：%3（%4）")
            .arg(lastBundle.licenseId,
                 lastBundle.startUtc.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm")),
                 lastBundle.expiresUtc.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm")),
                 machineEdit->text().trimmed().isEmpty() ? QStringLiteral("通用不绑机")
                                                         : QStringLiteral("已绑定设备码")));
  });
  QObject::connect(copyBtn, &QPushButton::clicked, &win, [&] {
    if (!lastBundle.ok) return;
    QGuiApplication::clipboard()->setText(lastBundle.activationCode);
    summaryLbl->setText(QStringLiteral("已复制到剪贴板！直接发给客户粘贴到过期提示框激活即可。"));
  });
  QObject::connect(saveJsonBtn, &QPushButton::clicked, &win, [&] {
    if (!lastBundle.ok) return;
    const QString dir = chooseApplicationDirectory(
        &win, QStringLiteral("选择导出 license.json 的目录"),
        QStandardPaths::writableLocation(QStandardPaths::DesktopLocation));
    if (dir.isEmpty()) return;
    const QString outFile = QDir(dir).filePath(QStringLiteral("license.json"));
    QFile f(outFile);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
      QMessageBox::critical(&win, QStringLiteral("导出失败"), f.errorString());
      return;
    }
    f.write(lastBundle.jsonBytes);
    f.close();
    QMessageBox::information(&win, QStringLiteral("导出成功"),
                             QStringLiteral("已导出至：\n%1").arg(QDir::toNativeSeparators(outFile)));
  });

  win.show();
  applyDarkRedWindowChrome(&win);
  const int shotIdx = app.arguments().indexOf(QStringLiteral("--dump-screenshot"));
  if (shotIdx >= 0 && shotIdx + 1 < app.arguments().size()) {
    genBtn->click();
    app.processEvents();
    win.grab().save(app.arguments().at(shotIdx + 1));
    return 0;
  }
  return app.exec();
}
