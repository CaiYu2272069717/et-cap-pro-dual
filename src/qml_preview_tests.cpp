#include <QtCore/QDebug>
#include <QtCore/QFile>
#include <QtCore/QIODevice>
#include <QtCore/QTemporaryDir>
#include <QtCore/QUrl>
#include <QtGui/QGuiApplication>
#include <QtQml/QQmlApplicationEngine>
#include <QtQml/QQmlComponent>
#include <QtQml/QQmlContext>
#include <QtQml/QQmlEngine>
#include <QtQuick/QQuickItem>

#include <memory>

namespace {

QString sourceFilePath(const QString &relativePath) {
  return QString::fromUtf8(ETCAP_SOURCE_DIR) + QLatin1Char('/') + relativePath;
}

}  // namespace

int main(int argc, char *argv[]) {
  QGuiApplication app(argc, argv);
  const QUrl animationUrl = QUrl::fromLocalFile(sourceFilePath(QStringLiteral("qml/AnimationPreview.qml")));

  QQmlEngine componentEngine;
  QQmlComponent animationComponent(&componentEngine, animationUrl);
  if (animationComponent.isError()) {
    qCritical().noquote() << animationComponent.errors();
    return 1;
  }
  std::unique_ptr<QObject> animationObject(animationComponent.create());
  if (animationObject == nullptr || qobject_cast<QQuickItem *>(animationObject.get()) == nullptr) {
    qCritical() << "AnimationPreview.qml must create a QQuickItem.";
    return 2;
  }

  QQmlApplicationEngine hostEngine;
  hostEngine.rootContext()->setContextProperty(QStringLiteral("previewAnimationUrl"), animationUrl);
  hostEngine.load(QUrl::fromLocalFile(sourceFilePath(QStringLiteral("qml/PreviewHost.qml"))));
  if (hostEngine.rootObjects().isEmpty()) {
    qCritical() << "PreviewHost.qml did not create a root object.";
    return 3;
  }

  QTemporaryDir tempDir;
  QFile malformed(tempDir.filePath(QStringLiteral("Malformed.qml")));
  if (!malformed.open(QIODevice::WriteOnly | QIODevice::Text)) {
    return 4;
  }
  malformed.write("import QtQuick\nRectangle { width: ");
  malformed.close();
  QQmlComponent malformedComponent(&componentEngine, QUrl::fromLocalFile(malformed.fileName()));
  return malformedComponent.isError() ? 0 : 5;
}
