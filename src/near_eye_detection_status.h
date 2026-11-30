#pragma once

#include <QtCore/QString>

namespace etcap {

struct NearEyeDetectionStatusInput {
  bool processorRunning = false;
  bool hasProcessedFrame = false;
  bool pupilDetected = false;
  bool eyeModelValid = false;
};

inline bool liteDirectMlProcessorReady(bool running, const QString &backendName) {
  return running &&
         backendName.contains(QStringLiteral("ONNX Runtime DirectML"),
                              Qt::CaseInsensitive);
}

inline bool liteCpuFallbackProcessorReady(bool running, const QString &backendName) {
  return running &&
         (backendName.contains(QStringLiteral("OpenCV DNN CPU"), Qt::CaseInsensitive) ||
          backendName.contains(QStringLiteral("ONNX Runtime CPU"), Qt::CaseInsensitive));
}

inline bool liteNearEyeProcessorReady(bool running, const QString &backendName) {
  return liteDirectMlProcessorReady(running, backendName) ||
         liteCpuFallbackProcessorReady(running, backendName);
}

inline bool liteNearEyeProcessorsReady(bool binocularMode,
                                       bool leftRunning,
                                       const QString &leftBackendName,
                                       bool rightRunning,
                                       const QString &rightBackendName) {
  return liteNearEyeProcessorReady(leftRunning, leftBackendName) &&
         (!binocularMode ||
          liteNearEyeProcessorReady(rightRunning, rightBackendName));
}

inline QString nearEyeDetectionStatusText(const NearEyeDetectionStatusInput &input) {
  const bool detection2dSucceeded =
      input.processorRunning && input.hasProcessedFrame && input.pupilDetected;
  const bool model3dEstablished = input.processorRunning && input.eyeModelValid;
  return QStringLiteral("NEAR EYE  2D检测%1 · 3D模型%2")
      .arg(detection2dSucceeded ? QStringLiteral("成功") : QStringLiteral("未成功"),
           model3dEstablished ? QStringLiteral("已建立") : QStringLiteral("未建立"));
}

} // namespace etcap
