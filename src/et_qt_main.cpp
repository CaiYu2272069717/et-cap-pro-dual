#include "experience_window.h"
#include "app_logger.h"
#include "application_license.h"
#include "camera_capture.h"
#include "dialog_theme.h"
#include "dshow_native_backend.hpp"
#include "xdc_app_entry.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDebug>
#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QStandardPaths>
#include <QtCore/QStringList>
#include <QtCore/QTimer>
#include <QtGui/QFont>
#include <QtGui/QFontDatabase>
#include <QtGui/QClipboard>
#include <QtGui/QIcon>
#include <QtWidgets/QApplication>
#include <QtWidgets/QDialog>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <memory>
#include <system_error>
#include <utility>
#include <vector>

namespace {

void directShowToAppLogger(const char *level, const char *message) {
  QtMsgType type = QtInfoMsg;
  if (level != nullptr) {
    if (std::strcmp(level, "WARN") == 0) {
      type = QtWarningMsg;
    } else if (std::strcmp(level, "ERROR") == 0) {
      type = QtCriticalMsg;
    } else if (std::strcmp(level, "DEBUG") == 0) {
      type = QtDebugMsg;
    }
  }
  etcap::AppLogger::instance().writeLine(
      type, QStringLiteral("dshow"),
      message != nullptr ? QString::fromUtf8(message) : QString());
}

struct AppLoggerShutdownGuard {
  ~AppLoggerShutdownGuard() {
    etcap::setDirectShowLogCallback(nullptr);
    etcap::AppLogger::instance().shutdown();
  }
};

QIcon loadApplicationIcon() {
  QIcon icon;
  static constexpr std::array<int, 7> kIconSizes = {16, 24, 32, 48, 64, 128, 256};
  for (const int size : kIconSizes) {
    icon.addFile(QStringLiteral(":/icons/app_icon_%1.png").arg(size), QSize(size, size));
  }
  return icon;
}

std::filesystem::path findRuntimeAsset(const std::string &fileName) {
  std::vector<std::filesystem::path> candidates;
  const std::filesystem::path cwd = std::filesystem::current_path();
  candidates.push_back(cwd / fileName);
  candidates.push_back(cwd / "assets" / fileName);
  candidates.push_back(cwd / "resources" / "fonts" / fileName);

  const std::filesystem::path appDirectory =
      QCoreApplication::applicationDirPath().toStdWString();
  candidates.push_back(appDirectory / fileName);
  candidates.push_back(appDirectory / "assets" / fileName);
  candidates.push_back(appDirectory / "resources" / "fonts" / fileName);
  candidates.push_back(appDirectory.parent_path() / fileName);
  candidates.push_back(appDirectory.parent_path() / "resources" / "fonts" / fileName);
  candidates.push_back(appDirectory.parent_path().parent_path() / fileName);
  candidates.push_back(appDirectory.parent_path().parent_path() / "resources" / "fonts" / fileName);

  for (const std::filesystem::path &candidate : candidates) {
    std::error_code error;
    if (std::filesystem::exists(candidate, error)) {
      return candidate;
    }
  }
  return {};
}

QStringList demoRecordingCandidates() {
  QString movies = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
  if (movies.isEmpty()) {
    movies = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
  }
  const QStringList roots = {
      QDir(movies).filePath(QStringLiteral("XDCLAB Eye Tracking")),
      QDir(movies).filePath(QStringLiteral("XDCLAB-CAP")),
      QDir(movies).filePath(QStringLiteral("XDCLAB CAP"))};

  QFileInfoList found;
  for (const QString &root : roots) {
    if (!QFileInfo(root).isDir()) {
      continue;
    }
    QDirIterator iterator(root, {QStringLiteral("*.xdc")}, QDir::Files,
                          QDirIterator::Subdirectories);
    while (iterator.hasNext()) {
      found.push_back(QFileInfo(iterator.next()));
    }
  }
  std::sort(found.begin(), found.end(),
            [](const QFileInfo &left, const QFileInfo &right) {
              return left.lastModified() > right.lastModified();
            });
  QStringList paths;
  for (const QFileInfo &candidate : std::as_const(found)) {
    const QString canonical = candidate.canonicalFilePath();
    const QString path = QDir::toNativeSeparators(
        canonical.isEmpty() ? candidate.absoluteFilePath() : canonical);
    if (!paths.contains(path, Qt::CaseInsensitive)) {
      paths.push_back(path);
    }
  }
  return paths;
}

QString applicationStyleSheet() {
  return QStringLiteral(R"(
    QWidget {
      background-color: #434343;
      color: #f0f0f0;
      font-family: "Noto Sans CJK SC";
      font-size: 24px;
      letter-spacing: 0px;
    }
    QLabel {
      background: transparent;
    }
    QLineEdit, QPushButton, QComboBox {
      min-width: 0px;
      min-height: 0px;
    }
    QLineEdit {
      background-color: #262626;
      color: #f0f0f0;
      border: 1px solid #f0f0f0;
      border-radius: 0px;
      padding: 0 20px;
      selection-background-color: #5f8dd3;
    }
    QPushButton {
      background-color: #595959;
      color: #f0f0f0;
      border: 1px solid #f0f0f0;
      border-radius: 0px;
      padding: 0 18px;
      font-weight: 400;
    }
    QPushButton:hover {
      background-color: #666666;
    }
    QPushButton#saveDirButton {
      background-color: #262626;
      color: #f0f0f0;
      border: 1px solid #f0f0f0;
      border-radius: 0px;
      padding: 0 20px;
      text-align: left;
    }
    QPushButton#saveDirButton:hover {
      background-color: #262626;
    }
    QPushButton:disabled {
      background-color: #3b3b3b;
      color: #8d8d8d;
      border-color: #4a4a4a;
    }
    QStatusBar {
      background-color: #383838;
      color: #f5f5f5;
    }
  )");
}

} // namespace

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  app.setApplicationName(QStringLiteral("XDCLAB Eye Tracking"));
  app.setApplicationDisplayName(QStringLiteral("XDCLAB Eye Tracking"));
  app.setOrganizationName(QStringLiteral("XDCLAB"));
  app.setOrganizationDomain(QStringLiteral("xdclab.com"));
  app.setWindowIcon(loadApplicationIcon());

  const QString appVersionText = QStringLiteral("XDCLAB Eye Tracking Pro (Special Edition)");
  etcap::AppLoggerOptions loggerOptions;
  loggerOptions.appVersion = appVersionText;
  loggerOptions.installQtMessageHandler = true;
  loggerOptions.installCrashHandler = true;
  (void)etcap::AppLogger::instance().initialize(loggerOptions);
  AppLoggerShutdownGuard loggerShutdownGuard;
  etcap::setDirectShowLogCallback(&directShowToAppLogger);
  {
    const QString captureBackend =
        etcap::preferNativeDirectShowCapture() ? QStringLiteral("DirectShowNative")
                                               : QStringLiteral("LibUvc");
#ifdef ETCAP_HAS_DIRECTML
    const QString inferenceBackend = QStringLiteral("DirectML/ONNXRuntime");
#else
    const QString inferenceBackend = QStringLiteral("CPU/OpenCV");
#endif
    const etcap::SystemEnvironmentSnapshot envSnapshot =
        etcap::collectSystemEnvironment(appVersionText, captureBackend,
                                        inferenceBackend, app.arguments());
    etcap::AppLogger::instance().logStartupEnvironment(envSnapshot);
  }

  QString appFontFamily = QStringLiteral("Microsoft YaHei UI");
  const std::filesystem::path fontPath = findRuntimeAsset("NotoSansCJKsc-Regular.otf");
  if (!fontPath.empty()) {
    const int fontId =
        QFontDatabase::addApplicationFont(QString::fromStdWString(fontPath.wstring()));
    if (fontId >= 0) {
      const QStringList fontFamilies = QFontDatabase::applicationFontFamilies(fontId);
      if (!fontFamilies.isEmpty()) {
        appFontFamily = fontFamilies.front();
      }
    }
  }
  QFont appFont(appFontFamily);
  appFont.setPixelSize(24);
  app.setFont(appFont);
  app.setStyleSheet(applicationStyleSheet());
  installApplicationDialogTheme(app);

  if (app.arguments().contains(QStringLiteral("--support-machine-code"))) {
    const QString machineCode = etcap::applicationMachineCode();
    if (machineCode.isEmpty()) {
      QMessageBox::critical(nullptr, QStringLiteral("XDCLAB 支持信息"),
                            QStringLiteral("无法读取设备支持代码。"));
      return 1;
    }
    QGuiApplication::clipboard()->setText(machineCode);
    QMessageBox::information(
        nullptr, QStringLiteral("XDCLAB 支持信息"),
        QStringLiteral("设备支持代码：%1\n\n该代码已复制到剪贴板。")
            .arg(machineCode));
    return 0;
  }

  const etcap::ApplicationLicensePathResult licenseArgument =
      etcap::applicationLicensePathFromArguments(app.arguments());
  if (!licenseArgument.isValid()) {
    QMessageBox::critical(nullptr, QStringLiteral("启动参数错误"),
                          licenseArgument.error);
    return 1;
  }
  etcap::ApplicationLicenseConfiguration licenseConfiguration =
      etcap::defaultApplicationLicenseConfiguration();
  licenseConfiguration.bypassLicenseCheck = false;
  // Direct RSA key activation mode (no automatic 7-day trial).
  licenseConfiguration.autoTrialEnabled = false;
  if (licenseArgument.hasPath()) {
    licenseConfiguration.licenseFilePath =
        QFileInfo(licenseArgument.path).absoluteFilePath();
  }
  auto licenseGuard = std::make_shared<etcap::ApplicationLicenseGuard>(
      std::move(licenseConfiguration));
  etcap::ApplicationLicenseStatus startupLicenseStatus =
      licenseGuard->evaluate();
  if (startupLicenseStatus.locked()) {
    QDialog lockDialog;
    const bool expired =
        startupLicenseStatus.reason == etcap::ApplicationLockReason::LicenseExpired;
    const bool missing =
        startupLicenseStatus.reason == etcap::ApplicationLockReason::LicenseMissing;
    lockDialog.setWindowTitle(expired ? QStringLiteral("软件授权已过期")
                                      : (missing ? QStringLiteral("软件激活")
                                                 : QStringLiteral("软件授权提示")));
    lockDialog.setModal(true);
    lockDialog.setFixedWidth(540);
    lockDialog.setStyleSheet(QStringLiteral(
        "QDialog{background:#121214;color:#f2f2f3;font-family:'Noto Sans CJK SC','Microsoft YaHei UI';}"
        "QLabel{color:#dcdce0;font-size:14px;background:transparent;}"
        "QLabel#titleLbl{color:#ffffff;font-size:17px;font-weight:700;}"
        "QLabel#metaLbl{color:#a8a8b2;font-size:13px;}"
        "QLabel#feedbackLbl{color:#ff7b82;font-size:13px;}"
        "QLineEdit{background:#1b1b20;color:#f4f4f5;border:1px solid #3f3f48;padding:7px 10px;font-size:13px;}"
        "QPushButton{background:#2a2a30;color:#f4f4f5;border:1px solid #4d4d55;padding:7px 16px;font-size:13px;}"
        "QPushButton:hover{background:#383842;}"
        "QPushButton#activatePrimaryBtn{background:#d52b31;border:none;font-weight:600;min-width:96px;}"
        "QPushButton#activatePrimaryBtn:hover{background:#e23a40;}"));

    auto *rootLayout = new QVBoxLayout(&lockDialog);
    rootLayout->setContentsMargins(24, 20, 24, 20);
    rootLayout->setSpacing(12);

    auto *titleLbl = new QLabel(
        expired ? QStringLiteral("当前软件授权已过期，无法继续使用")
                : (missing ? QStringLiteral("软件尚未激活，请输入授权码")
                           : QStringLiteral("软件授权验证未通过")),
        &lockDialog);
    titleLbl->setObjectName(QStringLiteral("titleLbl"));
    titleLbl->setWordWrap(true);
    rootLayout->addWidget(titleLbl);

    QString infoLines =
        expired ? QStringLiteral("您的软件授权已到期。请联系管理员获取新的授权码并在下方激活，或点击“退出”关闭程序。")
                : (missing ? QStringLiteral("请在下方粘贴管理员签发的授权码（XDCLAB-KEY-...）或导入 license.json 文件完成激活。")
                           : etcap::applicationLockDescriptionText(startupLicenseStatus));
    if (startupLicenseStatus.notBeforeUtc.isValid() &&
        startupLicenseStatus.expiresAtUtc.isValid()) {
      infoLines += QStringLiteral("\n激活时间：%1\n过期时间：%2")
                       .arg(startupLicenseStatus.notBeforeUtc.toLocalTime().toString(
                                QStringLiteral("yyyy-MM-dd HH:mm")),
                            startupLicenseStatus.expiresAtUtc.toLocalTime().toString(
                                QStringLiteral("yyyy-MM-dd HH:mm")));
    }
    auto *metaLbl = new QLabel(infoLines, &lockDialog);
    metaLbl->setObjectName(QStringLiteral("metaLbl"));
    metaLbl->setWordWrap(true);
    rootLayout->addWidget(metaLbl);

    const QString machineCode = startupLicenseStatus.localMachineCode.isEmpty()
                                    ? etcap::applicationMachineCode()
                                    : startupLicenseStatus.localMachineCode;
    if (!machineCode.isEmpty()) {
      auto *mcRow = new QHBoxLayout();
      auto *mcLbl = new QLabel(QStringLiteral("本机设备码：%1").arg(machineCode), &lockDialog);
      mcLbl->setObjectName(QStringLiteral("metaLbl"));
      mcLbl->setTextInteractionFlags(Qt::TextSelectableByMouse);
      auto *copyBtn = new QPushButton(QStringLiteral("复制设备码"), &lockDialog);
      QObject::connect(copyBtn, &QPushButton::clicked, &lockDialog, [machineCode, copyBtn] {
        QGuiApplication::clipboard()->setText(machineCode);
        copyBtn->setText(QStringLiteral("已复制"));
      });
      mcRow->addWidget(mcLbl, 1);
      mcRow->addWidget(copyBtn);
      rootLayout->addLayout(mcRow);
    }

    auto *codeEdit = new QLineEdit(&lockDialog);
    codeEdit->setPlaceholderText(QStringLiteral("在此粘贴授权码（XDCLAB-KEY-...）"));
    rootLayout->addWidget(codeEdit);

    auto *feedbackLbl = new QLabel(&lockDialog);
    feedbackLbl->setObjectName(QStringLiteral("feedbackLbl"));
    feedbackLbl->setWordWrap(true);
    feedbackLbl->setVisible(false);
    rootLayout->addWidget(feedbackLbl);

    bool activatedByRenewal = false;
    auto *btnRow = new QHBoxLayout();
    auto *importBtn = new QPushButton(QStringLiteral("导入授权文件"), &lockDialog);
    auto *exitBtn = new QPushButton(QStringLiteral("退出"), &lockDialog);
    auto *activateBtn = new QPushButton(
        missing ? QStringLiteral("立即激活") : QStringLiteral("激活续期"), &lockDialog);
    activateBtn->setObjectName(QStringLiteral("activatePrimaryBtn"));
    activateBtn->setDefault(true);
    btnRow->addWidget(importBtn);
    btnRow->addStretch(1);
    btnRow->addWidget(exitBtn);
    btnRow->addWidget(activateBtn);
    rootLayout->addLayout(btnRow);

    const auto tryInstall = [&](const QString &rawText) {
      etcap::ApplicationLicenseStatus newStatus;
      QString installErr;
      if (!etcap::installSignedLicenseFromInput(
              rawText, licenseGuard->configuration(), &newStatus, &installErr)) {
        feedbackLbl->setText(QStringLiteral("激活失败：%1").arg(installErr));
        feedbackLbl->setVisible(true);
        return;
      }
      const QString savedPath = !licenseGuard->configuration().userLicenseFilePath.isEmpty()
                                    ? licenseGuard->configuration().userLicenseFilePath
                                    : licenseGuard->configuration().licenseFilePath;
      licenseGuard->setLicenseFilePath(savedPath);
      startupLicenseStatus = licenseGuard->evaluate();
      if (!startupLicenseStatus.locked()) {
        activatedByRenewal = true;
        lockDialog.accept();
      } else {
        feedbackLbl->setText(QStringLiteral("授权已写入但验证未通过，请检查系统时间。"));
        feedbackLbl->setVisible(true);
      }
    };

    QObject::connect(activateBtn, &QPushButton::clicked, &lockDialog, [&] {
      tryInstall(codeEdit->text());
    });
    QObject::connect(codeEdit, &QLineEdit::returnPressed, &lockDialog, [&] {
      tryInstall(codeEdit->text());
    });
    QObject::connect(importBtn, &QPushButton::clicked, &lockDialog, [&] {
      const QString filePath = chooseApplicationOpenFile(
          &lockDialog, QStringLiteral("选择授权文件 (license.json)"),
          QStandardPaths::writableLocation(QStandardPaths::DesktopLocation),
          QStringLiteral("授权文件 (*.json *.txt);;所有文件 (*.*)"));
      if (filePath.isEmpty()) return;
      QFile f(filePath);
      if (!f.open(QIODevice::ReadOnly)) {
        feedbackLbl->setText(QStringLiteral("无法读取文件：%1").arg(f.errorString()));
        feedbackLbl->setVisible(true);
        return;
      }
      tryInstall(QString::fromUtf8(f.readAll()));
    });
    QObject::connect(exitBtn, &QPushButton::clicked, &lockDialog, &QDialog::reject);

    lockDialog.exec();
    if (!activatedByRenewal) {
      return 0;
    }
  }

  const etcap::XdcArgumentResult xdcArgument = etcap::xdcPathFromArguments(app.arguments());
  etcap::XdcSingleInstanceEndpoint instanceEndpoint(QStringLiteral("XDCLAB-CAP-XDC-v1"));
  if (xdcArgument.isValid() && xdcArgument.hasPath()) {
    QString forwardError;
    if (instanceEndpoint.forwardToPrimary(xdcArgument.path, &forwardError)) {
      return 0;
    }
    if (!forwardError.isEmpty()) {
      QMessageBox::critical(nullptr, QStringLiteral("无法打开 XDC 录像"), forwardError);
      return 1;
    }
  }

  ExperienceWindow *windowForEndpoint = nullptr;
  QStringList pendingForwardedPaths;
  QString endpointError;
  const bool ownsEndpoint = instanceEndpoint.listen(
      [&windowForEndpoint, &pendingForwardedPaths](const QString &path) {
        if (windowForEndpoint != nullptr) {
          (void)windowForEndpoint->openRecording(path);
        } else {
          pendingForwardedPaths.push_back(path);
        }
      },
      &endpointError);
  if (!ownsEndpoint && xdcArgument.isValid() && xdcArgument.hasPath()) {
    QString retryError;
    if (instanceEndpoint.forwardToPrimaryWithRetry(xdcArgument.path, &retryError)) {
      return 0;
    }
    QMessageBox::critical(nullptr, QStringLiteral("无法打开 XDC 录像"),
                          retryError.isEmpty() ? endpointError : retryError);
    return 1;
  }
  if (!ownsEndpoint) {
    qWarning().noquote() << endpointError;
  }

  const bool demoMode = app.arguments().contains(QStringLiteral("--demo"));
  const QStringList demoRecordings =
      demoMode ? demoRecordingCandidates() : QStringList();
  if (demoMode && demoRecordings.isEmpty()) {
    qWarning("Demo mode could not find an existing XDC recording.");
  }
  ExperienceWindow window(demoMode, nullptr, QString(), demoRecordings, {},
                          std::move(licenseGuard));
  windowForEndpoint = &window;

  // Support auto-detection of Pro V1 and 3-USB Lite; optional --kit override & smoke-test timer.
  const QStringList args = app.arguments();
  int autoExitMs = 0;
  QString summaryFile;
  QString kitArg;
  for (int i = 1; i < args.size(); ++i) {
    const QString &a = args.at(i);
    if (a.startsWith(QStringLiteral("--auto-exit-ms="))) {
      autoExitMs = a.mid(QStringLiteral("--auto-exit-ms=").size()).toInt();
    } else if (a == QStringLiteral("--auto-exit-ms") && i + 1 < args.size()) {
      autoExitMs = args.at(++i).toInt();
    } else if (a.startsWith(QStringLiteral("--runtime-summary-file="))) {
      summaryFile = a.mid(QStringLiteral("--runtime-summary-file=").size()).trimmed();
    } else if (a == QStringLiteral("--runtime-summary-file") && i + 1 < args.size()) {
      summaryFile = args.at(++i).trimmed();
    } else if (a.startsWith(QStringLiteral("--kit="))) {
      kitArg = a.mid(QStringLiteral("--kit=").size()).trimmed().toLower();
    } else if (a == QStringLiteral("--kit") && i + 1 < args.size()) {
      kitArg = args.at(++i).trimmed().toLower();
    }
  }
  if (kitArg == QStringLiteral("prov1") || kitArg == QStringLiteral("pro")) {
    window.selectHardwareKit(etcap::HardwareKit::ProV1, false);
  } else if (kitArg == QStringLiteral("lite") || kitArg == QStringLiteral("lite30")) {
    window.selectHardwareKit(etcap::HardwareKit::ThreeUsbLite, false);
  } else if (kitArg == QStringLiteral("lite120")) {
    window.selectHardwareKit(etcap::HardwareKit::ThreeUsbLite, true);
  }

  if (args.contains(QStringLiteral("--allow-raw-record"))) {
    window.setRawRecordingAllowed(true);
  }
  window.show();
  window.raise();
  window.activateWindow();
  if (!demoMode && autoExitMs <= 0 &&
      etcap::AppLogger::instance().previousUncleanExit().detected) {
    QTimer::singleShot(350, &window, [&window] {
      window.promptPreviousCrashFeedback();
    });
  }
  if (autoExitMs > 0) {
    QTimer::singleShot(autoExitMs, &window, [&window, summaryFile] {
      const QString summary = window.liveRuntimeSummary();
      if (!summaryFile.isEmpty()) {
        QFile out(summaryFile);
        if (out.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
          out.write(summary.toUtf8());
          out.close();
        }
      }
      qInfo().noquote() << summary;
      window.close();
    });
  }
  for (const QString &path : std::as_const(pendingForwardedPaths)) {
    (void)window.openRecording(path);
  }

  QString associationError;
  if (!etcap::registerXdcFileAssociation(QCoreApplication::applicationFilePath(),
                                         &associationError)) {
    qWarning().noquote() << associationError;
  }
  if (!xdcArgument.isValid()) {
    QTimer::singleShot(0, &window, [&window, message = xdcArgument.error] {
      QMessageBox::warning(&window, QStringLiteral("无法打开 XDC 录像"), message);
    });
  } else if (xdcArgument.hasPath()) {
    QTimer::singleShot(0, &window, [&window, path = xdcArgument.path] {
      (void)window.openRecording(path);
    });
  }
  return app.exec();
}
