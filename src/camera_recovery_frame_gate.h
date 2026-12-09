#pragma once

#include "camera_capture.h"

#include <QtCore/QStringList>

#include <algorithm>

namespace etcap {

inline bool freshNativeRecoveryFrame(const Snapshot &frame, double notBefore, double now) {
  return frame.hasFrame && !frame.jpeg.isEmpty() && frame.error.empty() &&
         !frame.directShowDevicePath.empty() && frame.steadySeconds > notBefore &&
         frame.steadySeconds <= now && now - frame.steadySeconds <= 2.0;
}

// Each required stream needs a different live video interface, and together
// they must cover all authorized targets (either the video node or its parent).
inline bool nativeRecoveryFramesCoverTargets(const QStringList &targets,
                                              const std::vector<QStringList> &ownersByChannel) {
  if (targets.isEmpty() || ownersByChannel.empty()) {
    return false;
  }
  QStringList videoInterfaces;
  for (const QStringList &owners : ownersByChannel) {
    if (owners.isEmpty() || owners.front().isEmpty() ||
        videoInterfaces.contains(owners.front(), Qt::CaseInsensitive)) {
      return false;
    }
    videoInterfaces.append(owners.front());
  }
  return std::all_of(targets.cbegin(), targets.cend(), [&](const QString &target) {
    return !target.isEmpty() &&
           std::any_of(ownersByChannel.cbegin(), ownersByChannel.cend(),
                       [&](const QStringList &owners) {
                         return owners.contains(target, Qt::CaseInsensitive);
                       });
  });
}

}  // namespace etcap
