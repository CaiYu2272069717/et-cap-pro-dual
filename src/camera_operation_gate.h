#pragma once

#include "connection_banner_policy.h"

namespace etcap {

inline bool cameraOperationAllowed(bool eyeLive, bool sceneLive) {
  return eyeLive && sceneLive;
}

inline QString cameraOperationConnectionMessage(bool eyeLive, bool sceneLive) {
  return missingCameraBannerText(eyeLive, sceneLive);
}

}  // namespace etcap
