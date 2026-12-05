#pragma once

#include "camera_error_policy.h"

#include <QtCore/QString>
#include <QtCore/QStringList>

#include <string>
#include <vector>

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

inline QString missingCameraBannerTextWithErrors(
    bool leftEyeLive, bool rightEyeLive, bool sceneLive, bool binocularMode,
    const std::string &leftEyeError, const std::string &rightEyeError,
    const std::string &sceneError, bool proV1SingleRightEye = false) {
  struct ChannelState {
    QString name;
    bool live = false;
    CameraErrorSummary error;
  };
  std::vector<ChannelState> channels;
  channels.push_back({proV1SingleRightEye ? QStringLiteral("右近眼") : QStringLiteral("左近眼"),
                      leftEyeLive, summarizeCameraError(leftEyeError)});
  if (binocularMode) {
    channels.push_back({QStringLiteral("右近眼"), rightEyeLive,
                        summarizeCameraError(rightEyeError)});
  }
  channels.push_back({QStringLiteral("前视"), sceneLive,
                      summarizeCameraError(sceneError)});

  bool anyMissing = false;
  bool allMissing = true;
  bool anyActionableError = false;
  for (const auto &ch : channels) {
    if (!ch.live) {
      anyMissing = true;
      if (ch.error.isActionableDetail()) {
        anyActionableError = true;
      }
    } else {
      allMissing = false;
    }
  }
  if (!anyMissing) {
    return {};
  }

  if (anyActionableError) {
    QStringList parts;
    for (const auto &ch : channels) {
      if (ch.live) {
        continue;
      }
      if (ch.error.hasError()) {
        parts.push_back(QStringLiteral("%1：%2").arg(ch.name, ch.error.shortText));
      } else {
        parts.push_back(QStringLiteral("%1：未连接").arg(ch.name));
      }
    }
    return parts.join(QStringLiteral("；"));
  }

  if (allMissing) {
    return QStringLiteral("设备未连接，请检查线缆");
  }
  QStringList missing;
  for (const auto &ch : channels) {
    if (!ch.live) {
      missing.push_back(ch.name);
    }
  }
  return QStringLiteral("%1相机未连接").arg(missing.join(QStringLiteral("、")));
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
