#include "xdc_app_entry.h"

#include <QtCore/QDataStream>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFileInfo>
#include <QtCore/QLockFile>
#include <QtCore/QSettings>
#include <QtCore/QThread>
#include <QtNetwork/QLocalServer>
#include <QtNetwork/QLocalSocket>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <ShlObj.h>
#endif

namespace etcap {
namespace {

constexpr quint32 kMaximumMessageBytes = 32U * 1024U;
constexpr int kConnectTimeoutMs = 250;
constexpr int kWriteTimeoutMs = 1500;

void setError(QString *error, const QString &message) {
  if (error != nullptr) {
    *error = message;
  }
}

QString canonicalXdcPath(const QString &candidate, QString *error) {
  const QFileInfo info(candidate);
  if (!info.exists() || !info.isFile()) {
    setError(error, QStringLiteral("XDC 文件不存在：%1").arg(QDir::toNativeSeparators(candidate)));
    return {};
  }
  if (info.suffix().compare(QStringLiteral("xdc"), Qt::CaseInsensitive) != 0) {
    setError(error, QStringLiteral("仅支持 .xdc 录像文件：%1").arg(info.fileName()));
    return {};
  }
  const QString canonical = info.canonicalFilePath();
  if (canonical.isEmpty()) {
    setError(error, QStringLiteral("无法读取该录像文件，请检查文件位置和权限"));
    return {};
  }
  return QDir::toNativeSeparators(canonical);
}

QByteArray framedPath(const QString &path) {
  const QByteArray utf8 = path.toUtf8();
  QByteArray message;
  QDataStream stream(&message, QIODevice::WriteOnly);
  stream.setVersion(QDataStream::Qt_6_0);
  stream << static_cast<quint32>(utf8.size());
  if (!utf8.isEmpty()) {
    stream.writeRawData(utf8.constData(), utf8.size());
  }
  return message;
}

bool setRegistryDefault(QSettings &settings, const QString &value) {
  if (settings.value(QStringLiteral(".")).toString() == value) {
    return false;
  }
  settings.setValue(QStringLiteral("."), value);
  return true;
}

} // namespace

XdcArgumentResult xdcPathFromArguments(const QStringList &arguments) {
  XdcArgumentResult result;
  QStringList candidates;
  bool licenseOptionSeen = false;
  for (int index = arguments.isEmpty() ? 0 : 1; index < arguments.size(); ++index) {
    const QString argument = arguments.at(index);
    if (argument == QStringLiteral("--demo") ||
        argument == QStringLiteral("--support-machine-code") ||
        argument == QStringLiteral("--require-license") ||
        argument == QStringLiteral("--lite-120fps") ||
        argument == QStringLiteral("--allow-raw-record")) {
      continue;
    }
    if (argument.startsWith(QStringLiteral("--kit=")) ||
        argument.startsWith(QStringLiteral("--auto-exit-ms=")) ||
        argument.startsWith(QStringLiteral("--runtime-summary-file="))) {
      continue;
    }
    if (argument == QStringLiteral("--kit") ||
        argument == QStringLiteral("--auto-exit-ms") ||
        argument == QStringLiteral("--runtime-summary-file")) {
      if (index + 1 < arguments.size()) {
        ++index;
      }
      continue;
    }
    if (argument.startsWith(QStringLiteral("--license-file="))) {
      if (licenseOptionSeen ||
          argument.mid(QStringLiteral("--license-file=").size())
              .trimmed()
              .isEmpty()) {
        result.error = licenseOptionSeen
                           ? QStringLiteral("--license-file 不能重复指定")
                           : QStringLiteral("--license-file 缺少许可证路径");
        return result;
      }
      licenseOptionSeen = true;
      continue;
    }
    if (argument == QStringLiteral("--license-file")) {
      if (licenseOptionSeen) {
        result.error = QStringLiteral("--license-file 不能重复指定");
        return result;
      }
      if (index + 1 >= arguments.size() ||
          arguments.at(index + 1).trimmed().isEmpty() ||
          arguments.at(index + 1).trimmed().startsWith(QLatin1Char('-'))) {
        result.error = QStringLiteral("--license-file 缺少有效的许可证路径");
        return result;
      }
      licenseOptionSeen = true;
      ++index;
      continue;
    }
    if (argument.startsWith(QLatin1Char('-'))) {
      result.error = QStringLiteral("未知启动参数：%1").arg(argument);
      return result;
    }
    candidates.push_back(argument);
  }
  if (candidates.isEmpty()) {
    return result;
  }
  if (candidates.size() != 1) {
    result.error = QStringLiteral("一次只能打开一个 XDC 录像文件");
    return result;
  }
  result.path = canonicalXdcPath(candidates.front(), &result.error);
  return result;
}

QString xdcWindowsOpenCommand(const QString &executablePath) {
  return QStringLiteral("\"%1\" \"%2\"")
      .arg(QDir::toNativeSeparators(QFileInfo(executablePath).absoluteFilePath()), QStringLiteral("%1"));
}

bool registerXdcFileAssociation(const QString &executablePath, QString *error) {
#ifdef Q_OS_WIN
  const QString executable = QDir::toNativeSeparators(QFileInfo(executablePath).absoluteFilePath());
  bool changed = false;
  QSettings extension(QStringLiteral("HKEY_CURRENT_USER\\Software\\Classes\\.xdc"),
                      QSettings::NativeFormat);
  QSettings fileType(QStringLiteral("HKEY_CURRENT_USER\\Software\\Classes\\XDCLAB.CAP.xdc"),
                     QSettings::NativeFormat);
  QSettings icon(QStringLiteral("HKEY_CURRENT_USER\\Software\\Classes\\XDCLAB.CAP.xdc\\DefaultIcon"),
                 QSettings::NativeFormat);
  QSettings command(
      QStringLiteral("HKEY_CURRENT_USER\\Software\\Classes\\XDCLAB.CAP.xdc\\shell\\open\\command"),
      QSettings::NativeFormat);

  changed |= setRegistryDefault(extension, QStringLiteral("XDCLAB.CAP.xdc"));
  changed |= setRegistryDefault(fileType, QStringLiteral("XDCLAB Eye Tracking Recording"));
  changed |= setRegistryDefault(icon, QStringLiteral("\"%1\",0").arg(executable));
  changed |= setRegistryDefault(command, xdcWindowsOpenCommand(executable));

  extension.sync();
  fileType.sync();
  icon.sync();
  command.sync();
  if (extension.status() != QSettings::NoError || fileType.status() != QSettings::NoError ||
      icon.status() != QSettings::NoError || command.status() != QSettings::NoError) {
    setError(error, QStringLiteral("无法注册当前用户的 .xdc 文件关联"));
    return false;
  }
  if (changed) {
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
  }
#else
  Q_UNUSED(executablePath);
#endif
  if (error != nullptr) {
    error->clear();
  }
  return true;
}

XdcSingleInstanceEndpoint::XdcSingleInstanceEndpoint(QString serverName, QObject *parent)
    : QObject(parent), serverName_(std::move(serverName)) {}

XdcSingleInstanceEndpoint::~XdcSingleInstanceEndpoint() {
  close();
}

bool XdcSingleInstanceEndpoint::forwardToPrimary(const QString &xdcPath, QString *error) const {
  QString pathError;
  const QString canonical = canonicalXdcPath(xdcPath, &pathError);
  if (canonical.isEmpty()) {
    setError(error, pathError);
    return false;
  }
  const QByteArray utf8 = canonical.toUtf8();
  if (utf8.size() > static_cast<int>(kMaximumMessageBytes)) {
    setError(error, QStringLiteral("XDC 文件路径过长"));
    return false;
  }

  QLocalSocket socket;
  socket.connectToServer(serverName_, QIODevice::WriteOnly);
  if (!socket.waitForConnected(kConnectTimeoutMs)) {
    if (error != nullptr) {
      error->clear();
    }
    return false;
  }
  const QByteArray message = framedPath(canonical);
  const qint64 written = socket.write(message);
  if (socket.bytesToWrite() > 0) {
    (void)socket.waitForBytesWritten(kWriteTimeoutMs);
  }
  if (written != message.size() || socket.bytesToWrite() > 0) {
    setError(error, QStringLiteral("无法在已运行的软件中打开这段录像"));
    return false;
  }
  socket.disconnectFromServer();
  if (error != nullptr) {
    error->clear();
  }
  return true;
}

bool XdcSingleInstanceEndpoint::forwardToPrimaryWithRetry(const QString &xdcPath,
                                                          QString *error) const {
  QElapsedTimer elapsed;
  elapsed.start();
  do {
    QString attemptError;
    if (forwardToPrimary(xdcPath, &attemptError)) {
      if (error != nullptr) {
        error->clear();
      }
      return true;
    }
    if (!attemptError.isEmpty()) {
      setError(error, attemptError);
      return false;
    }
    QThread::msleep(25);
  } while (elapsed.elapsed() < kWriteTimeoutMs);
  setError(error, QStringLiteral("软件正在启动，请稍后重试打开录像"));
  return false;
}

bool XdcSingleInstanceEndpoint::listen(OpenHandler handler, QString *error) {
  close();
  handler_ = std::move(handler);
  const QString lockPath = QDir(QDir::tempPath()).filePath(serverName_ + QStringLiteral(".lock"));
  lock_ = new QLockFile(lockPath);
  lock_->setStaleLockTime(0);
  if (!lock_->tryLock(0)) {
    setError(error, QStringLiteral("XDCLAB Eye Tracking 已在运行，请在已打开的软件中导入录像"));
    close();
    return false;
  }
  lockHeld_ = true;
  server_ = new QLocalServer(this);
  if (!server_->listen(serverName_)) {
    QLocalSocket probe;
    probe.connectToServer(serverName_, QIODevice::WriteOnly);
    if (probe.waitForConnected(kConnectTimeoutMs)) {
      probe.disconnectFromServer();
      setError(error, QStringLiteral("XDCLAB Eye Tracking 已在运行，请在已打开的软件中导入录像"));
      close();
      return false;
    }
#ifdef Q_OS_WIN
    // Windows named pipes disappear with their owning process. Removing after a failed probe can
    // steal the name from a just-started primary whose event loop has not accepted connections yet.
    setError(error, QStringLiteral("XDCLAB Eye Tracking 正在启动，请稍后重试打开录像"));
    close();
    return false;
#else
    QLocalServer::removeServer(serverName_);
    if (!server_->listen(serverName_)) {
      setError(error, QStringLiteral("软件启动失败，请关闭其他 XDCLAB Eye Tracking 窗口后重试"));
      close();
      return false;
    }
#endif
  }

  connect(server_, &QLocalServer::newConnection, this, [this] {
    while (server_ != nullptr && server_->hasPendingConnections()) {
      QLocalSocket *socket = server_->nextPendingConnection();
      if (socket == nullptr) {
        continue;
      }
      auto *buffer = new QByteArray();
      connect(socket, &QLocalSocket::readyRead, socket, [this, socket, buffer] {
        buffer->append(socket->readAll());
        if (buffer->size() < static_cast<int>(sizeof(quint32))) {
          return;
        }
        QDataStream stream(*buffer);
        stream.setVersion(QDataStream::Qt_6_0);
        quint32 length = 0;
        stream >> length;
        if (length > kMaximumMessageBytes) {
          socket->disconnectFromServer();
          return;
        }
        if (buffer->size() < static_cast<int>(sizeof(quint32) + length)) {
          return;
        }
        QByteArray utf8(static_cast<qsizetype>(length), Qt::Uninitialized);
        if (length > 0 && stream.readRawData(utf8.data(), static_cast<int>(length)) != static_cast<int>(length)) {
          socket->disconnectFromServer();
          return;
        }
        QString pathError;
        const QString canonical = canonicalXdcPath(QString::fromUtf8(utf8), &pathError);
        if (!canonical.isEmpty() && handler_) {
          handler_(canonical);
        }
        socket->disconnectFromServer();
      });
      connect(socket, &QObject::destroyed, this, [buffer] { delete buffer; });
      connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
    }
  });
  if (error != nullptr) {
    error->clear();
  }
  return true;
}

void XdcSingleInstanceEndpoint::close() {
  if (server_ != nullptr) {
    server_->close();
    server_->deleteLater();
    server_ = nullptr;
  }
  if (lock_ != nullptr) {
    if (lockHeld_) {
      lock_->unlock();
    }
    delete lock_;
    lock_ = nullptr;
    lockHeld_ = false;
  }
  handler_ = {};
}

} // namespace etcap
