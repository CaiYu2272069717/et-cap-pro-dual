#pragma once

#include <QtCore/QString>
#include <QtCore/QStringList>

namespace etcap {

inline QString missingCameraBannerText(bool leftEyeLive, bool rightEyeLive,
                                       bool sceneLive, bool binocularMode) {
  if (!leftEyeLive && !sceneLive && (!binocularMode || !rightEyeLive)) {
    return QStringLiteral("设备未连接，请检查线缆");
  }
  QStringList missing;
  if (!leftEyeLive) {
    missing.push_back(QStringLiteral("左近眼"));
  }
  if (binocularMode && !rightEyeLive) {
    missing.push_back(QStringLiteral("右近眼"));
  }
  if (!sceneLive) {
    missing.push_back(QStringLiteral("前视"));
  }
  return missing.isEmpty()
             ? QString()
             : QStringLiteral("%1相机未连接")
                   .arg(missing.join(QStringLiteral("、")));
}

inline QString missingCameraBannerText(bool eyeLive, bool sceneLive) {
  if (!eyeLive && !sceneLive) {
    return QStringLiteral("设备未连接，请检查线缆");
  }
  if (!eyeLive) {
    return QStringLiteral("近眼相机未连接");
  }
  if (!sceneLive) {
    return QStringLiteral("前视相机未连接");
  }
  return {};
}

}  // namespace etcap
