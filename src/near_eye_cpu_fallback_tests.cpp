#include "near_eye_preview_processor.h"

#include <QtCore/QBuffer>
#include <QtCore/QCoreApplication>
#include <QtCore/QDebug>
#include <QtGui/QImage>

#include <chrono>
#include <atomic>
#include <thread>

namespace {

int fail(int code, const QString &message) {
  qWarning().noquote() << message;
  return code;
}

} // namespace

int main(int argc, char **argv) {
  QCoreApplication application(argc, argv);

  if (etcap::kLiteYoloRequiresGpu) {
    return fail(1, QStringLiteral("Lite YOLO still declares GPU inference as mandatory."));
  }

  etcap::NearEyePreviewProcessor processor;
  std::atomic<std::uint32_t> observedRawSequence{0U};
  std::atomic<int> observedRawWidth{0};
  std::atomic<int> observedRawHeight{0};
  processor.setRawFrameObserver(
      [&](std::uint32_t sequence, const QImage &rawFrame) {
        observedRawWidth.store(rawFrame.width());
        observedRawHeight.store(rawFrame.height());
        observedRawSequence.store(sequence);
      });
  QString startError;
  if (!processor.start(etcap::EyeCameraRole::Right, etcap::CameraModel::ProEye240, 640, 480, &startError)) {
    return fail(2, QStringLiteral("CPU fallback processor could not start: %1").arg(startError));
  }
  const QString backend = processor.backendName();
  if (!backend.contains(QStringLiteral("OpenCV DNN CPU"), Qt::CaseInsensitive) &&
      !backend.contains(QStringLiteral("ONNX Runtime CPU"), Qt::CaseInsensitive)) {
    processor.stop();
    return fail(3, QStringLiteral("Unexpected CPU fallback backend: %1").arg(backend));
  }

  QImage source(640, 480, QImage::Format_RGB32);
  source.fill(QColor(32, 32, 32));
  QByteArray jpeg;
  QBuffer buffer(&jpeg);
  if (!buffer.open(QIODevice::WriteOnly) || !source.save(&buffer, "JPG")) {
    processor.stop();
    return fail(4, QStringLiteral("Could not create the synthetic near-eye JPEG."));
  }

  processor.submit(
      etcap::NearEyePreviewFrame{jpeg, 1U, 1.0, 0.0, false, 640, 480, true});
  etcap::NearEyePreviewResult result;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
  do {
    result = processor.result();
    if (result.frame.hasFrame && result.frame.sequence == 1U) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  } while (std::chrono::steady_clock::now() < deadline);
  processor.stop();

  if (!result.frame.hasFrame || result.frame.sequence != 1U || result.orientedFrame.isNull()) {
    return fail(5, QStringLiteral("CPU fallback did not finish the synthetic frame."));
  }
  if (result.error.contains(QStringLiteral("inference failed"), Qt::CaseInsensitive) ||
      result.error.contains(QStringLiteral("session is not loaded"), Qt::CaseInsensitive)) {
    return fail(6, QStringLiteral("CPU fallback inference failed: %1").arg(result.error));
  }
  if (result.orientedFrame.size() != QSize(640, 480)) {
    return fail(7, QStringLiteral("Unexpected transformed frame size: %1x%2")
                       .arg(result.orientedFrame.width())
                       .arg(result.orientedFrame.height()));
  }
  if (observedRawSequence.load() != 1U || observedRawWidth.load() != 640 ||
      observedRawHeight.load() != 480) {
    return fail(8, QStringLiteral("Raw-frame observer did not receive the pre-transform frame."));
  }
  return 0;
}
