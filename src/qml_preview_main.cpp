#include <QtCore/QCommandLineOption>
#include <QtCore/QCommandLineParser>
#include <QtCore/QDebug>
#include <QtCore/QFileInfo>
#include <QtCore/QFileSystemWatcher>
#include <QtCore/QMetaObject>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtGui/QGuiApplication>
#include <QtQml/QQmlApplicationEngine>
#include <QtQml/QQmlContext>

namespace {

QString sourceFilePath(const QString &relativePath) {
  return QString::fromUtf8(ETCAP_SOURCE_DIR) + QLatin1Char('/') + relativePath;
}

QString defaultAnimationPath() {
  return sourceFilePath(QStringLiteral("qml/AnimationPreview.qml"));
}

bool reloadAnimation(QObject *root) {
  if (QMetaObject::invokeMethod(root, "reloadAnimation")) {
    return true;
  }
  qWarning() << "Preview host does not expose reloadAnimation().";
  return false;
}

}  // namespace

int main(int argc, char *argv[]) {
  QGuiApplication app(argc, argv);
  app.setApplicationName(QStringLiteral("XDCLAB QML Animation Preview"));

  QCommandLineParser parser;
  parser.setApplicationDescription(QStringLiteral("Preview a visual-root QML animation with hot reload."));
  parser.addHelpOption();
  const QCommandLineOption qmlOption(
      {QStringLiteral("q"), QStringLiteral("qml")},
      QStringLiteral("Visual-root QML file to preview."), QStringLiteral("path"));
  parser.addOption(qmlOption);
  parser.process(app);

  QString animationPath = parser.value(qmlOption);
  if (animationPath.isEmpty()) {
    animationPath = defaultAnimationPath();
  }
  animationPath = QFileInfo(animationPath).absoluteFilePath();
  if (!QFileInfo::exists(animationPath)) {
    qCritical().noquote() << "Animation QML file not found:" << animationPath;
    return 2;
  }

  const QString hostPath = sourceFilePath(QStringLiteral("qml/PreviewHost.qml"));
  QQmlApplicationEngine engine;
  engine.addImportPath(QFileInfo(animationPath).absolutePath());
  engine.rootContext()->setContextProperty(
      QStringLiteral("previewAnimationUrl"), QUrl::fromLocalFile(animationPath));
  engine.load(QUrl::fromLocalFile(hostPath));
  if (engine.rootObjects().isEmpty()) {
    qCritical().noquote() << "Preview host failed to load:" << hostPath;
    return 3;
  }

  QObject *root = engine.rootObjects().constFirst();
  if (!reloadAnimation(root)) {
    return 4;
  }

  QFileSystemWatcher watcher;
  if (!watcher.addPath(animationPath)) {
    qWarning().noquote() << "Unable to watch QML file for changes:" << animationPath;
  }
  QObject::connect(&watcher, &QFileSystemWatcher::fileChanged, &app,
                   [&watcher, root, animationPath](const QString &) {
                     QTimer::singleShot(120, root, [&watcher, root, animationPath]() {
                       if (QFileInfo::exists(animationPath) && !watcher.files().contains(animationPath)) {
                         watcher.addPath(animationPath);
                       }
                       reloadAnimation(root);
                     });
                   });

  return app.exec();
}
