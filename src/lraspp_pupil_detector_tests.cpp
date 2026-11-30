#include "near_eye_preview_processor.h"

#include <QtCore/QBuffer>
#include <QtCore/QCoreApplication>
#include <QtCore/QFile>
#include <QtGui/QImage>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <thread>

namespace {

etcap::NearEyePreviewResult runSingleFrame(etcap::NearEyePreviewProcessor &processor,
                                           const QByteArray &jpeg, int width, int height,
                                           std::uint32_t sequence) {
  processor.submit(etcap::NearEyePreviewFrame{jpeg, sequence, static_cast<double>(sequence) * 0.033,
                                              0.0, false, width, height, true});
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
  etcap::NearEyePreviewResult result;
  do {
    result = processor.result();
    if (result.frame.hasFrame && result.frame.sequence == sequence) {
      return result;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  } while (std::chrono::steady_clock::now() < deadline);
  return result;
}

QByteArray encodeJpeg(const QImage &image) {
  QByteArray jpeg;
  QBuffer buffer(&jpeg);
  if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "JPG", 95)) {
    return {};
  }
  return jpeg;
}

} // namespace

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);

  // 1. Test Pro LR-ASPP model on real test-split ground-truth eye image if present.
  const std::filesystem::path proTestImage =
      std::filesystem::path(ETCAP_SOURCE_DIR).parent_path() / "mobilenetv3_lraspp" / "Pro" /
      "data" / "images" /
      "pro_v2__20260910__pro-260904-174453-weijia-c__point_02_region_11_right_eye.jpg";

  {
    etcap::NearEyePreviewProcessor proRight;
    QString err;
    if (!proRight.start(etcap::EyeCameraRole::Right, etcap::CameraModel::ProEye240, 640, 480, &err)) {
      std::cerr << "Pro LR-ASPP start failed: " << err.toStdString() << '\n';
      return 1;
    }
    std::cout << "Pro LR-ASPP backend: " << proRight.backendName().toStdString() << '\n';

    if (std::filesystem::is_regular_file(proTestImage)) {
      QFile file(QString::fromStdWString(proTestImage.wstring()));
      if (!file.open(QIODevice::ReadOnly)) {
        std::cerr << "Could not open Pro test image\n";
        return 2;
      }
      const QByteArray jpeg = file.readAll();
      const auto res = runSingleFrame(proRight, jpeg, 640, 480, 1U);
      if (!res.frame.hasFrame || !res.pupilDetected || !res.pupil.valid) {
        std::cerr << "Pro LR-ASPP failed to detect real test pupil: " << res.error.toStdString() << '\n';
        return 3;
      }
      const double gtCx = 351.21;
      const double gtCy = 284.45;
      const double centerErr = std::hypot(res.pupil.cx - gtCx, res.pupil.cy - gtCy);
      std::cout << "Pro GT test: pred=(" << res.pupil.cx << ", " << res.pupil.cy
                << ") gt=(" << gtCx << ", " << gtCy << ") err=" << centerErr
                << " px, major=" << res.pupil.majorRadius << " minor=" << res.pupil.minorRadius
                << " eye3d=" << (res.eyeModelValid ? "valid" : "invalid") << '\n';
      if (centerErr > 4.0) {
        std::cerr << "Pro LR-ASPP center error too large: " << centerErr << " px\n";
        return 4;
      }
      if (res.orientedFrame.size() != QSize(640, 480)) {
        std::cerr << "Pro orientedFrame size mismatch\n";
        return 5;
      }
    }

    // Negative frame must not detect a pupil.
    QImage blank(640, 480, QImage::Format_RGB888);
    blank.fill(QColor(40, 40, 40));
    const auto neg = runSingleFrame(proRight, encodeJpeg(blank), 640, 480, 2U);
    if (!neg.frame.hasFrame || neg.pupilDetected) {
      std::cerr << "Pro LR-ASPP falsely detected pupil on blank image\n";
      return 6;
    }
    proRight.stop();
  }

  // 2. Test Lite LR-ASPP model on 640x480 and 320x240 (120fps scaled fisheye).
  {
    etcap::NearEyePreviewProcessor lite30;
    QString err;
    if (!lite30.start(etcap::EyeCameraRole::Left, etcap::CameraModel::LiteEye30, 640, 480, &err)) {
      std::cerr << "Lite 640x480 LR-ASPP start failed: " << err.toStdString() << '\n';
      return 7;
    }
    QImage blank(640, 480, QImage::Format_RGB888);
    blank.fill(QColor(30, 30, 30));
    const auto res = runSingleFrame(lite30, encodeJpeg(blank), 640, 480, 1U);
    if (!res.frame.hasFrame || res.orientedFrame.size() != QSize(480, 360) || res.pupilDetected) {
      std::cerr << "Lite 640x480 LR-ASPP check failed\n";
      return 8;
    }
    lite30.stop();
  }

  {
    etcap::NearEyePreviewProcessor lite120;
    QString err;
    if (!lite120.start(etcap::EyeCameraRole::Right, etcap::CameraModel::LiteEye30, 320, 240, &err)) {
      std::cerr << "Lite 320x240 LR-ASPP start failed: " << err.toStdString() << '\n';
      return 9;
    }
    QImage blankSmall(320, 240, QImage::Format_RGB888);
    blankSmall.fill(QColor(30, 30, 30));
    const auto res = runSingleFrame(lite120, encodeJpeg(blankSmall), 320, 240, 1U);
    if (!res.frame.hasFrame || res.orientedFrame.size() != QSize(320, 240) || res.pupilDetected) {
      std::cerr << "Lite 320x240 LR-ASPP check failed\n";
      return 10;
    }
    lite120.stop();
  }

  std::cout << "lraspp_pupil_detector_tests passed\n";
  return 0;
}
