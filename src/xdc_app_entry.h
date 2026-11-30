#pragma once

#include <functional>

#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtCore/QStringList>

class QLocalServer;
class QLockFile;

namespace etcap {

struct XdcArgumentResult {
  QString path;
  QString error;

  [[nodiscard]] bool hasPath() const noexcept { return !path.isEmpty(); }
  [[nodiscard]] bool isValid() const noexcept { return error.isEmpty(); }
};

[[nodiscard]] XdcArgumentResult xdcPathFromArguments(const QStringList &arguments);
[[nodiscard]] QString xdcWindowsOpenCommand(const QString &executablePath);
[[nodiscard]] bool registerXdcFileAssociation(const QString &executablePath,
                                              QString *error = nullptr);

class XdcSingleInstanceEndpoint final : public QObject {
public:
  using OpenHandler = std::function<void(const QString &)>;

  explicit XdcSingleInstanceEndpoint(QString serverName, QObject *parent = nullptr);
  ~XdcSingleInstanceEndpoint() override;

  XdcSingleInstanceEndpoint(const XdcSingleInstanceEndpoint &) = delete;
  XdcSingleInstanceEndpoint &operator=(const XdcSingleInstanceEndpoint &) = delete;

  [[nodiscard]] bool forwardToPrimary(const QString &xdcPath, QString *error = nullptr) const;
  [[nodiscard]] bool forwardToPrimaryWithRetry(const QString &xdcPath,
                                               QString *error = nullptr) const;
  [[nodiscard]] bool listen(OpenHandler handler, QString *error = nullptr);
  void close();

private:
  QString serverName_;
  QLockFile *lock_ = nullptr;
  bool lockHeld_ = false;
  QLocalServer *server_ = nullptr;
  OpenHandler handler_;
};

} // namespace etcap
