#include "recording_playback_window.h"

#include "xdc_container.h"

#include <QtCore/QBuffer>
#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QEventLoop>
#include <QtCore/QFile>
#include <QtCore/QHash>
#include <QtCore/QStringList>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimer>
#include <QtGui/QImage>
#include <QtGui/QKeyEvent>
#include <QtGui/QMouseEvent>
#include <QtGui/QPixmap>
#include <QtWidgets/QApplication>

#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {

void require(bool condition, const char *message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

void requireNear(double actual, double expected, double tolerance, const char *message) {
  require(std::abs(actual - expected) <= tolerance, message);
}

void writeFile(const QString &path, const QByteArray &bytes) {
  QFile file(path);
  require(file.open(QIODevice::WriteOnly | QIODevice::Truncate), "fixture file must open for writing");
  require(file.write(bytes) == bytes.size(), "fixture file must write all bytes");
}

QByteArray jpeg(const QColor &color) {
  QImage image(4, 3, QImage::Format_RGB32);
  image.fill(color);
  QByteArray bytes;
  QBuffer buffer(&bytes);
  require(buffer.open(QIODevice::WriteOnly), "JPEG fixture buffer must open");
  require(image.save(&buffer, "JPG", 100), "fixture image must encode as JPEG");
  return bytes;
}

QStringList trackingHeaders(bool rightEye = false) {
  QString header = QStringLiteral(
              "eye_sequence,eye_steady_seconds,eye_width_px,eye_height_px,"
              "near_eye_input_rotation_degrees,raw_left_eye_persisted,raw_left_eye_recording_status,"
             "pupil_detected,pupil_valid,"
             "pupil_roi_x_px,pupil_roi_y_px,pupil_roi_width_px,pupil_roi_height_px,"
             "pupil_cx_px,pupil_cy_px,pupil_major_radius_px,pupil_minor_radius_px,"
             "pupil_theta_radians,eye_model_valid,eye_model_status,eye_model_sequence,"
             "eye_model_timestamp_seconds,eye_confidence,eye_model_confidence,"
             "projected_sphere_valid,projected_sphere_cx_px,projected_sphere_cy_px,"
             "projected_sphere_major_radius_px,projected_sphere_minor_radius_px,"
             "projected_sphere_theta_radians,projected_ellipse_valid,projected_ellipse_cx_px,"
             "projected_ellipse_cy_px,projected_ellipse_major_radius_px,"
             "projected_ellipse_minor_radius_px,projected_ellipse_theta_radians,"
             "sphere_center_x_mm,sphere_center_y_mm,sphere_center_z_mm,sphere_radius_mm,"
             "circle_center_x_mm,circle_center_y_mm,circle_center_z_mm,circle_normal_x,"
             "circle_normal_y,circle_normal_z,circle_radius_mm,pupil_diameter_3d_mm,"
             "gaze_phi_radians,gaze_theta_radians,mapping_model,mapped_gaze_valid,"
              "mapped_gaze_u_px,mapped_gaze_v_px");
  if (rightEye) {
    header.replace(QStringLiteral("raw_left_eye_persisted"),
                   QStringLiteral("raw_right_eye_persisted"));
    header.replace(QStringLiteral("raw_left_eye_recording_status"),
                   QStringLiteral("raw_right_eye_recording_status"));
  }
  return header.split(',', Qt::KeepEmptyParts);
}

QString trackingRow(std::uint32_t sequence, double steadySeconds,
                    bool rawEyePersisted = true, bool rightEye = false) {
  QHash<QString, QString> values;
  values.insert(QStringLiteral("eye_sequence"), QString::number(sequence));
  values.insert(QStringLiteral("eye_steady_seconds"), QString::number(steadySeconds, 'f', 3));
  values.insert(QStringLiteral("eye_width_px"), QStringLiteral("4"));
  values.insert(QStringLiteral("eye_height_px"), QStringLiteral("3"));
  values.insert(QStringLiteral("near_eye_input_rotation_degrees"),
                rightEye ? QStringLiteral("0") : QStringLiteral("180"));
  values.insert(rightEye ? QStringLiteral("raw_right_eye_persisted")
                         : QStringLiteral("raw_left_eye_persisted"),
                rawEyePersisted ? QStringLiteral("1") : QStringLiteral("0"));
  values.insert(rightEye ? QStringLiteral("raw_right_eye_recording_status")
                         : QStringLiteral("raw_left_eye_recording_status"),
                rawEyePersisted ? QStringLiteral("persisted") : QStringLiteral("unavailable"));
  values.insert(QStringLiteral("pupil_detected"), QStringLiteral("1"));
  values.insert(QStringLiteral("pupil_valid"), QStringLiteral("1"));
  values.insert(QStringLiteral("pupil_cx_px"), QStringLiteral("1"));
  values.insert(QStringLiteral("pupil_cy_px"), QStringLiteral("1"));
  values.insert(QStringLiteral("pupil_major_radius_px"), QStringLiteral("0.45"));
  values.insert(QStringLiteral("pupil_minor_radius_px"), QStringLiteral("0.35"));
  values.insert(QStringLiteral("pupil_theta_radians"), QStringLiteral("0"));
  values.insert(QStringLiteral("eye_model_valid"), QStringLiteral("0"));
  values.insert(QStringLiteral("eye_model_status"), QStringLiteral("not_run"));
  values.insert(QStringLiteral("projected_sphere_valid"), QStringLiteral("0"));
  values.insert(QStringLiteral("projected_ellipse_valid"), QStringLiteral("0"));
  values.insert(QStringLiteral("mapping_model"), QStringLiteral("MapT6"));
  values.insert(QStringLiteral("mapped_gaze_valid"), QStringLiteral("1"));
  values.insert(QStringLiteral("mapped_gaze_u_px"), QStringLiteral("2"));
  values.insert(QStringLiteral("mapped_gaze_v_px"), QStringLiteral("1"));

  QStringList row;
  if (rightEye) {
    values.insert(QStringLiteral("mapped_gaze_valid"), QStringLiteral("0"));
    values.remove(QStringLiteral("mapped_gaze_u_px"));
    values.remove(QStringLiteral("mapped_gaze_v_px"));
  }
  for (const QString &header : trackingHeaders(rightEye)) {
    row.push_back(values.value(header));
  }
  return row.join(',');
}

std::filesystem::path createPlaybackFixture(QTemporaryDir *temporaryDirectory) {
  require(temporaryDirectory->isValid(), "temporary directory must be valid");
  const QString sessionPath = temporaryDirectory->filePath(QStringLiteral("session"));
  require(QDir().mkpath(sessionPath), "fixture session directory must be created");

  const std::vector<QByteArray> sceneFrames{jpeg(QColor("#a00000")), jpeg(QColor("#00a000")),
                                             jpeg(QColor("#0000a0"))};
  const std::vector<QByteArray> eyeFrames{jpeg(QColor("#101010")), jpeg(QColor("#505050")),
                                           jpeg(QColor("#909090"))};
  const std::vector<QByteArray> rightEyeFrames{jpeg(QColor("#c06020")), jpeg(QColor("#2060c0")),
                                                jpeg(QColor("#60c020"))};
  QByteArray sceneMjpeg;
  QByteArray eyeMjpeg;
  QByteArray rightEyeMjpeg;
  QString sceneCsv = QStringLiteral("callback_steady_seconds,sequence,width,height,bytes\n");
  QString eyeCsv = QStringLiteral("callback_steady_seconds,sequence,width,height,bytes\n");
  QString rightEyeCsv = QStringLiteral("callback_steady_seconds,sequence,width,height,bytes\n");
  for (int index = 0; index < 3; ++index) {
    sceneMjpeg += sceneFrames.at(static_cast<std::size_t>(index));
    eyeMjpeg += eyeFrames.at(static_cast<std::size_t>(index));
    rightEyeMjpeg += rightEyeFrames.at(static_cast<std::size_t>(index));
    sceneCsv += QStringLiteral("%1,%2,4,3,%3\n")
                    .arg(100.0 + index, 0, 'f', 3)
                    .arg(10 + index)
                    .arg(sceneFrames.at(static_cast<std::size_t>(index)).size());
    eyeCsv += QStringLiteral("%1,%2,4,3,%3\n")
                  .arg(100.0 + index, 0, 'f', 3)
                  .arg(200 + index)
                  .arg(eyeFrames.at(static_cast<std::size_t>(index)).size());
    rightEyeCsv += QStringLiteral("%1,%2,4,3,%3\n")
                       .arg(100.0 + index, 0, 'f', 3)
                       .arg(300 + index)
                       .arg(rightEyeFrames.at(static_cast<std::size_t>(index)).size());
  }

  QString trackingCsv = trackingHeaders().join(',') + '\n';
  trackingCsv += trackingRow(200, 100.0) + '\n';
  trackingCsv += trackingRow(201, 101.0) + '\n';
  trackingCsv += trackingRow(999, 101.5, false) + '\n';
  trackingCsv += trackingRow(202, 102.0) + '\n';
  QString rightTrackingCsv = trackingHeaders(true).join(',') + '\n';
  rightTrackingCsv += trackingRow(300, 100.0, true, true) + '\n';
  rightTrackingCsv += trackingRow(301, 101.0, true, true) + '\n';
  rightTrackingCsv += trackingRow(302, 102.0, true, true) + '\n';

  writeFile(QDir(sessionPath).filePath(QStringLiteral("Scene.mjpeg")), sceneMjpeg);
  writeFile(QDir(sessionPath).filePath(QStringLiteral("Scene_timestamps.csv")), sceneCsv.toUtf8());
  writeFile(QDir(sessionPath).filePath(QStringLiteral("Left Eye.mjpeg")), eyeMjpeg);
  writeFile(QDir(sessionPath).filePath(QStringLiteral("Left Eye_timestamps.csv")), eyeCsv.toUtf8());
  writeFile(QDir(sessionPath).filePath(QStringLiteral("Right Eye.mjpeg")), rightEyeMjpeg);
  writeFile(QDir(sessionPath).filePath(QStringLiteral("Right Eye_timestamps.csv")),
            rightEyeCsv.toUtf8());
  writeFile(QDir(sessionPath).filePath(QStringLiteral("eye_tracking.csv")), trackingCsv.toUtf8());
  writeFile(QDir(sessionPath).filePath(QStringLiteral("right_eye_tracking.csv")),
            rightTrackingCsv.toUtf8());
  writeFile(QDir(sessionPath).filePath(QStringLiteral("active_mapping.json")), QByteArray("{}\n"));

  const QString archivePath = temporaryDirectory->filePath(QStringLiteral("recording.xdc"));
  const etcap::XdcWriteResult result =
      etcap::writeXdcArchive(sessionPath.toStdWString(), archivePath.toStdWString());
  if (!result.ok) {
    std::cerr << result.error.toUtf8().constData() << '\n';
  }
  require(result.ok, "fixture session must package into XDC");
  return std::filesystem::path(archivePath.toStdWString());
}

void sendMouse(QWidget *target, QEvent::Type type, const QPointF &position,
               Qt::MouseButton button, Qt::MouseButtons buttons) {
  QMouseEvent event(type, position, position, button, buttons, Qt::NoModifier);
  QCoreApplication::sendEvent(target, &event);
}

void sendSpace(QWidget *target) {
  QKeyEvent event(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier);
  QCoreApplication::sendEvent(target, &event);
}

void runEventLoopFor(int milliseconds) {
  QEventLoop loop;
  QTimer::singleShot(milliseconds, &loop, &QEventLoop::quit);
  loop.exec();
}

void saveGalleryScreenshot(QWidget *window, const QString &fileName) {
  const QString galleryDirectory =
      qEnvironmentVariable("ETCAP_UI_GALLERY_DIR").trimmed();
  if (galleryDirectory.isEmpty()) {
    return;
  }
  require(QDir().mkpath(galleryDirectory),
          "UI gallery directory must be created");

  window->raise();
  window->activateWindow();
  runEventLoopFor(180);

  const QPixmap screenshot = window->grab();
  const QString path = QDir(galleryDirectory).filePath(fileName);
  require(!screenshot.isNull() && screenshot.save(path, "PNG"),
          "playback UI gallery screenshot must be saved");
}

void waitForFrameLoadToFinish(etcap::RecordingPlaybackWindow *window, bool *sawStaleFrame) {
  constexpr int kTimeoutMilliseconds = 3000;
  int elapsedMilliseconds = 0;
  while (window->frameLoadInFlightForTest() && elapsedMilliseconds < kTimeoutMilliseconds) {
    runEventLoopFor(5);
    elapsedMilliseconds += 5;
    if (window->sceneSequenceForTest() == 11U) {
      *sawStaleFrame = true;
    }
  }
  require(!window->frameLoadInFlightForTest(), "background frame loading must finish before timeout");
}

bool containsGreenOverlayPixel(const QImage &image, const QRect &area) {
  const QRect bounded = area.intersected(image.rect());
  for (int y = bounded.top(); y <= bounded.bottom(); ++y) {
    for (int x = bounded.left(); x <= bounded.right(); ++x) {
      const QColor pixel = image.pixelColor(x, y);
      if (pixel.green() > 150 && pixel.green() > pixel.red() + 45 &&
          pixel.green() > pixel.blue() + 45) {
        return true;
      }
    }
  }
  return false;
}

bool containsRedGazeMarkerPixel(const QImage &image, const QRect &area) {
  const qreal devicePixelRatio = image.devicePixelRatio();
  const QRect pixelArea =
      QRectF(area.x() * devicePixelRatio, area.y() * devicePixelRatio,
             area.width() * devicePixelRatio, area.height() * devicePixelRatio)
          .toAlignedRect();
  const QRect bounded = pixelArea.intersected(image.rect());
  for (int y = bounded.top(); y <= bounded.bottom(); ++y) {
    for (int x = bounded.left(); x <= bounded.right(); ++x) {
      const QColor pixel = image.pixelColor(x, y);
      if (pixel.red() > 200 && pixel.green() < 120 && pixel.blue() < 130 &&
          pixel.red() > pixel.green() + 100 &&
          pixel.red() > pixel.blue() + 100) {
        return true;
      }
    }
  }
  return false;
}

void testTopLevelGeometryAndControls() {
  etcap::RecordingPlaybackWindow window;
  require(window.windowType() == Qt::Window, "playback window must be top-level");
  require(window.windowModality() == Qt::NonModal, "playback window must be non-modal");
  require(window.size() == QSize(900, 547), "playback window must use its 900 x 547 default size");

  window.resize(1152, 700);
  require(window.sceneRectForTest() == QRectF(0.0, 0.0, 1152.0, 656.0),
          "scene must use the approved 1152 x 656 design rectangle");
  require(window.eyeRectForTest() == QRectF(0.0, 0.0, 216.0, 162.0),
          "left near-eye view must use the approved fixed design rectangle");
  require(window.rightEyeRectForTest() == QRectF(217.0, 0.0, 216.0, 162.0),
          "right near-eye view must sit beside the left near-eye view");
  require(window.progressRectForTest() == QRectF(70.0, 656.0, 1058.0, 44.0),
          "progress hit region must use the approved design rectangle");
  require(window.progressStripRectForTest() ==
              QRectF(0.0, 656.0, 1152.0, 44.0),
          "top-level playback must preserve its full-width bottom strip");
  require(window.playPauseButtonRectForTest() == QRectF(24.0, 662.0, 32.0, 32.0),
          "the bottom bar must expose a fixed play-pause button");
  require(window.playPauseIconNameForTest() == QStringLiteral("play"),
          "the stopped play-pause button must show a triangular play icon");

  window.resize(900, 547);
  requireNear(window.sceneRectForTest().width(), 900.0, 0.01,
              "scene rectangle must scale from the 1152 px design canvas");
  requireNear(window.eyeRectForTest().width(), 168.75, 0.01,
              "eye rectangle must scale from the fixed 216 px design width");
  requireNear(window.rightEyeRectForTest().left(), 169.53125, 0.01,
              "right eye rectangle must preserve the one-pixel design gap");
}

void testEmbeddedModeUsesItsParentAndRequestsExit() {
  QWidget parent;
  etcap::RecordingPlaybackWindow window(&parent, true);
  require(window.embeddedForTest(),
          "embedded playback must report widget mode");
  require(window.windowType() == Qt::Widget,
          "embedded playback must remain a child widget");

  window.resize(1088, 700);
  require(window.sceneRectForTest() == QRectF(0.0, 0.0, 1088.0, 656.0),
          "embedded scene must fill the full 1088 x 656 content width");
  require(window.eyeRectForTest() == QRectF(0.0, 0.0, 216.0, 162.0),
          "embedded left near-eye view must keep the approved geometry");
  require(window.rightEyeRectForTest() == QRectF(217.0, 0.0, 216.0, 162.0),
          "embedded right near-eye view must keep the approved geometry");
  require(window.playPauseButtonRectForTest() ==
              QRectF(24.0, 662.0, 32.0, 32.0),
          "embedded play-pause button must keep the approved geometry");
  require(window.progressRectForTest() == QRectF(70.0, 656.0, 994.0, 44.0),
          "embedded progress hit region must end 24 px from the right edge");
  require(window.progressStripRectForTest() ==
              QRectF(0.0, 656.0, 1088.0, 44.0),
          "embedded bottom strip must fill the scene width without letterboxing");
  require(window.sceneRectForTest().united(window.progressStripRectForTest()) ==
              QRectF(0.0, 0.0, 1088.0, 700.0),
          "embedded canvas must cover the complete 1088 x 700 content area");

  bool exitRequested = false;
  window.setExitRequestedHandler([&exitRequested] {
    exitRequested = true;
  });
  QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
  QCoreApplication::sendEvent(&window, &escape);
  require(exitRequested,
          "Escape in embedded playback must request a return to acquisition");
  require(!window.darkWindowChromeAppliedForTest(),
          "embedded playback must not apply independent native window chrome");
}

void testBothNearEyeImagesAreRendered() {
  QTemporaryDir temporaryDirectory;
  const std::filesystem::path archivePath = createPlaybackFixture(&temporaryDirectory);
  etcap::RecordingPlaybackWindow window;
  window.resize(1152, 700);
  QString error;
  require(window.openRecording(archivePath, &error), "binocular fixture must open for rendering");
  window.show();
  QCoreApplication::processEvents();

  const QImage rendered = window.grab().toImage();
  const qreal devicePixelRatio = rendered.devicePixelRatio();
  const auto colorAtLogicalPoint = [&rendered, devicePixelRatio](const QPointF &point) {
    return rendered.pixelColor(qRound(point.x() * devicePixelRatio),
                               qRound(point.y() * devicePixelRatio));
  };
  const QRect scanRect = window.rightEyeRectForTest().toAlignedRect();
  bool foundRightOverlayPixel = false;
  for (int y = scanRect.top(); y <= scanRect.bottom() && !foundRightOverlayPixel; ++y) {
    for (int x = scanRect.left(); x <= scanRect.right(); ++x) {
      const QColor pixel = colorAtLogicalPoint(QPointF(x, y));
      if (pixel.green() > 150 && pixel.red() < 120 && pixel.blue() < 170) {
        foundRightOverlayPixel = true;
        break;
      }
    }
  }
  require(foundRightOverlayPixel,
          "right near-eye card must render the persisted right-eye pupil overlay");
  window.close();
}

void testSeekPlayPauseEndAndBadReplacement() {
  QTemporaryDir temporaryDirectory;
  const std::filesystem::path archivePath = createPlaybackFixture(&temporaryDirectory);
  etcap::RecordingPlaybackWindow window;
  QString error;
  require(window.openRecording(archivePath, &error), "valid fixture must open in playback window");

  const QPointF playPause = window.playPauseButtonRectForTest().center();
  sendMouse(&window, QEvent::MouseButtonPress, playPause, Qt::LeftButton, Qt::LeftButton);
  sendMouse(&window, QEvent::MouseButtonRelease, playPause, Qt::LeftButton, Qt::NoButton);
  require(window.isPlayingForTest() && window.playPauseIconNameForTest() == QStringLiteral("pause"),
          "clicking the triangle must start playback and show two pause bars");
  sendMouse(&window, QEvent::MouseButtonPress, playPause, Qt::LeftButton, Qt::LeftButton);
  sendMouse(&window, QEvent::MouseButtonRelease, playPause, Qt::LeftButton, Qt::NoButton);
  require(!window.isPlayingForTest() && window.playPauseIconNameForTest() == QStringLiteral("play"),
          "clicking the pause bars must pause playback and restore the triangle");

  const QRectF progress = window.progressRectForTest();
  const QPointF middle(progress.center().x(), progress.center().y());
  sendMouse(&window, QEvent::MouseButtonPress, middle, Qt::LeftButton, Qt::LeftButton);
  sendMouse(&window, QEvent::MouseButtonRelease, middle, Qt::LeftButton, Qt::NoButton);
  requireNear(window.currentTimeForTest(), 1.0, 0.02,
              "clicking the midpoint of the progress track must seek to half duration");

  sendSpace(&window);
  require(window.isPlayingForTest(), "Space must start playback");
  sendSpace(&window);
  require(!window.isPlayingForTest(), "a second Space press must pause playback");

  sendSpace(&window);
  window.advancePlaybackForTest(10000);
  requireNear(window.currentTimeForTest(), 2.0, 0.001,
              "timer advancement must clamp playback at the recording duration");
  require(!window.isPlayingForTest(), "playback must pause at the end without looping");

  const QString brokenPath = temporaryDirectory.filePath(QStringLiteral("broken.xdc"));
  writeFile(brokenPath, QByteArray("not an xdc"));
  require(!window.openRecording(std::filesystem::path(brokenPath.toStdWString()), &error),
          "a malformed replacement XDC must be rejected");
  requireNear(window.currentTimeForTest(), 2.0, 0.001,
              "a malformed replacement must leave the active playback unchanged");
}

void testPlaybackAppliesTheSharedDarkWindowChrome() {
  etcap::RecordingPlaybackWindow window;
  require(!window.darkWindowChromeAppliedForTest(),
          "the playback chrome must not be marked applied before the native window is shown");
  window.show();
  QCoreApplication::processEvents();
  require(window.darkWindowChromeAppliedForTest(),
          "showing playback must apply the same dark native title bar as the main window");
  window.close();
}

void testRotatedRawEyeKeepsAnalysisOverlayCoordinates() {
  QTemporaryDir temporaryDirectory;
  const std::filesystem::path archivePath = createPlaybackFixture(&temporaryDirectory);
  etcap::RecordingPlaybackWindow window;
  window.resize(1152, 700);
  QString error;
  require(window.openRecording(archivePath, &error), "fixture must open for rotation test");
  window.show();
  QCoreApplication::processEvents();

  const QImage rendered = window.grab().toImage();
  require(containsGreenOverlayPixel(rendered, QRect(44, 44, 22, 22)),
          "a rotated raw eye image must keep its analysis overlay at the saved analysis coordinate");
  window.close();
}

void testMappedGazeSurvivesAnUnjoinableNearEyeRow() {
  QTemporaryDir temporaryDirectory;
  const std::filesystem::path archivePath = createPlaybackFixture(&temporaryDirectory);
  const QString galleryRecordingPath =
      qEnvironmentVariable("ETCAP_UI_GALLERY_FIXTURE_PATH").trimmed();
  if (!galleryRecordingPath.isEmpty()) {
    const QFileInfo galleryRecording(galleryRecordingPath);
    require(QDir().mkpath(galleryRecording.absolutePath()),
            "gallery recording directory must be created");
    if (QFileInfo::exists(galleryRecordingPath)) {
      require(QFile::remove(galleryRecordingPath),
              "old gallery recording must be replaceable");
    }
    const QString fixturePath = QString::fromStdWString(archivePath.wstring());
    require(QFile::copy(fixturePath, galleryRecordingPath),
            "gallery recording fixture must be saved");
  }
  etcap::RecordingPlaybackWindow window;
  window.setGazeColor(QColor("#ee2631"));
  window.resize(1152, 700);
  QString error;
  require(window.openRecording(archivePath, &error), "fixture must open for mapped gaze test");
  const QRectF progress = window.progressRectForTest();
  const QPointF atThreeQuarters(progress.left() + progress.width() * 0.75, progress.center().y());
  sendMouse(&window, QEvent::MouseButtonPress, atThreeQuarters, Qt::LeftButton, Qt::LeftButton);
  sendMouse(&window, QEvent::MouseButtonRelease, atThreeQuarters, Qt::LeftButton, Qt::NoButton);
  bool ignoredStaleFrame = false;
  waitForFrameLoadToFinish(&window, &ignoredStaleFrame);
  window.show();
  QCoreApplication::processEvents();

  const QImage rendered = window.grab().toImage();
  require(containsRedGazeMarkerPixel(rendered, QRect(480, 90, 190, 190)),
          "mapped gaze from an unjoinable near-eye row must remain visible as a colored gaze ring");
  saveGalleryScreenshot(&window,
                        QStringLiteral("05_playback_recording_red_gaze.png"));
  window.close();
}

void testCloseCleansPlaybackState() {
  QTemporaryDir temporaryDirectory;
  const std::filesystem::path archivePath = createPlaybackFixture(&temporaryDirectory);
  etcap::RecordingPlaybackWindow window;
  QString error;
  require(window.openRecording(archivePath, &error), "fixture must open before close cleanup test");
  sendSpace(&window);
  require(window.isPlayingForTest(), "playback must be active before close");
  window.close();
  require(!window.isPlayingForTest(), "closing must stop the playback timer");
  requireNear(window.currentTimeForTest(), 0.0, 0.001,
              "closing must clear the current playback time");
}

void testRapidSeekDiscardsAnObsoleteBackgroundFrame() {
  QTemporaryDir temporaryDirectory;
  const std::filesystem::path archivePath = createPlaybackFixture(&temporaryDirectory);
  etcap::RecordingPlaybackWindow window;
  window.resize(1152, 700);
  QString error;
  require(window.openRecording(archivePath, &error), "fixture must open before rapid seeks");
  require(window.sceneSequenceForTest() == 10U, "the synchronous initial frame must be installed");

  const QRectF progress = window.progressRectForTest();
  const QPointF middle(progress.center().x(), progress.center().y());
  const QPointF end(progress.right(), progress.center().y());
  sendMouse(&window, QEvent::MouseButtonPress, middle, Qt::LeftButton, Qt::LeftButton);
  sendMouse(&window, QEvent::MouseButtonRelease, middle, Qt::LeftButton, Qt::NoButton);
  sendMouse(&window, QEvent::MouseButtonPress, end, Qt::LeftButton, Qt::LeftButton);
  sendMouse(&window, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);

  require(window.frameLoadInFlightForTest(),
          "rapid seek must keep JPEG decoding off the GUI thread in one background request");
  bool sawStaleFrame = false;
  waitForFrameLoadToFinish(&window, &sawStaleFrame);
  require(!sawStaleFrame, "the superseded seek result must never be installed");
  require(window.sceneSequenceForTest() == 12U,
          "the latest rapid-seek target must be installed after the obsolete result is discarded");
}

void testCloseInvalidatesAnInFlightBackgroundFrame() {
  QTemporaryDir temporaryDirectory;
  const std::filesystem::path archivePath = createPlaybackFixture(&temporaryDirectory);
  etcap::RecordingPlaybackWindow window;
  QString error;
  require(window.openRecording(archivePath, &error), "fixture must open before close invalidation");

  const QRectF progress = window.progressRectForTest();
  const QPointF end(progress.right(), progress.center().y());
  sendMouse(&window, QEvent::MouseButtonPress, end, Qt::LeftButton, Qt::LeftButton);
  sendMouse(&window, QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
  require(window.frameLoadInFlightForTest(), "seek must start a background frame request before closing");

  window.show();
  window.close();
  bool sawStaleFrame = false;
  waitForFrameLoadToFinish(&window, &sawStaleFrame);
  require(!sawStaleFrame, "a completed frame after close must not be installed");
  require(!window.isVisible(), "a completed frame after close must not reopen the playback window");
  require(window.sceneSequenceForTest() == 0U, "closing must leave no stale scene frame behind");
  requireNear(window.currentTimeForTest(), 0.0, 0.001,
              "closing during a frame load must preserve cleared playback state");
}

void testPauseCatchesUpAfterAnInFlightFrame() {
  QTemporaryDir temporaryDirectory;
  const std::filesystem::path archivePath = createPlaybackFixture(&temporaryDirectory);
  etcap::RecordingPlaybackWindow window;
  QString error;
  require(window.openRecording(archivePath, &error), "fixture must open before pause catch-up");

  sendSpace(&window);
  window.advancePlaybackForTest(500);
  require(window.frameLoadInFlightForTest(), "playback advancement must start a background frame request");
  window.advancePlaybackForTest(750);
  sendSpace(&window);
  require(!window.isPlayingForTest(), "Space must pause while a prior frame request is in flight");

  bool ignoredStaleFrame = false;
  waitForFrameLoadToFinish(&window, &ignoredStaleFrame);
  require(window.sceneSequenceForTest() == 11U,
          "pausing after time advances must install the paused target frame, not the earlier in-flight frame");
}

void testEndCatchesUpAfterAnInFlightFrame() {
  QTemporaryDir temporaryDirectory;
  const std::filesystem::path archivePath = createPlaybackFixture(&temporaryDirectory);
  etcap::RecordingPlaybackWindow window;
  QString error;
  require(window.openRecording(archivePath, &error), "fixture must open before end catch-up");

  sendSpace(&window);
  window.advancePlaybackForTest(1000);
  require(window.frameLoadInFlightForTest(), "playback advancement must start a background frame request");
  window.advancePlaybackForTest(10000);
  require(!window.isPlayingForTest(), "reaching the end must pause playback while a prior frame is in flight");

  bool ignoredStaleFrame = false;
  waitForFrameLoadToFinish(&window, &ignoredStaleFrame);
  require(window.sceneSequenceForTest() == 12U,
          "reaching the end must install the final target frame after an earlier request is in flight");
}

void testAsyncOpenCompletesOnTheGuiThread() {
  QTemporaryDir temporaryDirectory;
  const std::filesystem::path archivePath = createPlaybackFixture(&temporaryDirectory);
  etcap::RecordingPlaybackWindow window;
  QEventLoop loop;
  bool completed = false;
  bool opened = false;
  QString openError;
  require(window.openRecordingAsync(archivePath, [&](bool ok, const QString &error) {
            completed = true;
            opened = ok;
            openError = error;
            loop.quit();
          }),
          "asynchronous open must be accepted");
  QTimer::singleShot(5000, &loop, &QEventLoop::quit);
  loop.exec();
  require(completed, "asynchronous open must complete before the timeout");
  require(opened, "asynchronous open must load a valid XDC fixture");
  require(openError.isEmpty(), "successful asynchronous open must not return an error");
}

void testCancelPendingOpenSuppressesItsCompletion() {
  QTemporaryDir temporaryDirectory;
  const std::filesystem::path archivePath =
      createPlaybackFixture(&temporaryDirectory);
  etcap::RecordingPlaybackWindow window;
  bool completionCalled = false;
  require(window.openRecordingAsync(
              archivePath, [&completionCalled](bool, const QString &) {
                completionCalled = true;
              }),
          "asynchronous open must start before explicit cancellation");
  window.cancelPendingOpen();

  runEventLoopFor(500);
  require(!completionCalled,
          "an explicitly cancelled open must not deliver a late completion");

  QString error;
  require(window.openRecording(archivePath, &error),
          "the cancelled asynchronous result must be reaped for a later open");
}

void testProV1AndProV2EyeOrientationMatchesRecordedRotation() {
  QTemporaryDir temporaryDirectory;
  require(temporaryDirectory.isValid(), "temporary directory must be valid");
  const QString sessionPath = temporaryDirectory.filePath(QStringLiteral("pro-261201-120000-0001-r"));
  require(QDir().mkpath(sessionPath), "pro fixture session directory must be created");

  QImage splitImage(640, 480, QImage::Format_RGB32);
  splitImage.fill(QColor(220, 20, 20));
  for (int y = 240; y < 480; ++y) {
    for (int x = 0; x < 640; ++x) {
      splitImage.setPixelColor(x, y, QColor(20, 20, 220));
    }
  }
  QByteArray splitJpeg;
  QBuffer splitBuffer(&splitJpeg);
  require(splitBuffer.open(QIODevice::WriteOnly), "split JPEG buffer must open");
  require(splitImage.save(&splitBuffer, "JPG", 95), "split image must encode as JPEG");

  const QByteArray sceneFrame = jpeg(QColor("#101010"));
  writeFile(QDir(sessionPath).filePath(QStringLiteral("Scene.mjpeg")), sceneFrame);
  writeFile(QDir(sessionPath).filePath(QStringLiteral("Scene_timestamps.csv")),
            QStringLiteral("callback_steady_seconds,sequence,width,height,bytes\n100.000,10,4,3,%1\n")
                .arg(sceneFrame.size())
                .toUtf8());
  writeFile(QDir(sessionPath).filePath(QStringLiteral("Left Eye.mjpeg")), splitJpeg);
  writeFile(QDir(sessionPath).filePath(QStringLiteral("Left Eye_timestamps.csv")),
            QStringLiteral("callback_steady_seconds,sequence,width,height,bytes\n100.000,200,640,480,%1\n")
                .arg(splitJpeg.size())
                .toUtf8());

  QString proV1Tracking = trackingHeaders(false).join(',') + '\n';
  {
    QHash<QString, QString> values;
    values.insert(QStringLiteral("eye_sequence"), QStringLiteral("200"));
    values.insert(QStringLiteral("eye_steady_seconds"), QStringLiteral("100.000"));
    values.insert(QStringLiteral("eye_width_px"), QStringLiteral("640"));
    values.insert(QStringLiteral("eye_height_px"), QStringLiteral("480"));
    values.insert(QStringLiteral("near_eye_input_rotation_degrees"), QStringLiteral("0"));
    values.insert(QStringLiteral("raw_left_eye_persisted"), QStringLiteral("1"));
    values.insert(QStringLiteral("raw_left_eye_recording_status"), QStringLiteral("persisted"));
    values.insert(QStringLiteral("pupil_detected"), QStringLiteral("0"));
    values.insert(QStringLiteral("pupil_valid"), QStringLiteral("0"));
    values.insert(QStringLiteral("eye_model_valid"), QStringLiteral("0"));
    values.insert(QStringLiteral("eye_model_status"), QStringLiteral("not_run"));
    values.insert(QStringLiteral("projected_sphere_valid"), QStringLiteral("0"));
    values.insert(QStringLiteral("projected_ellipse_valid"), QStringLiteral("0"));
    values.insert(QStringLiteral("mapping_model"), QStringLiteral("MapT6"));
    values.insert(QStringLiteral("mapped_gaze_valid"), QStringLiteral("0"));
    QStringList row;
    for (const QString &header : trackingHeaders(false)) {
      row.push_back(values.value(header));
    }
    proV1Tracking += row.join(',') + '\n';
  }
  writeFile(QDir(sessionPath).filePath(QStringLiteral("eye_tracking.csv")), proV1Tracking.toUtf8());
  writeFile(QDir(sessionPath).filePath(QStringLiteral("active_mapping.json")), QByteArray("{}\n"));

  const QString archivePath = temporaryDirectory.filePath(QStringLiteral("pro-v1.xdc"));
  const etcap::XdcWriteResult writeResult =
      etcap::writeXdcArchive(sessionPath.toStdWString(), archivePath.toStdWString());
  require(writeResult.ok, "Pro V1 fixture must package into XDC");

  etcap::RecordingPlaybackWindow window;
  window.resize(1152, 700);
  QString error;
  require(window.openRecording(archivePath.toStdWString(), &error),
          "Pro V1 XDC must open in playback window");
  window.show();
  QCoreApplication::processEvents();

  const QImage rendered = window.grab().toImage();
  const qreal dpr = rendered.devicePixelRatio();
  const QRectF eyeRect = window.eyeRectForTest();
  const QColor topColor = rendered.pixelColor(
      qRound(eyeRect.center().x() * dpr),
      qRound((eyeRect.top() + eyeRect.height() * 0.25) * dpr));
  const QColor bottomColor = rendered.pixelColor(
      qRound(eyeRect.center().x() * dpr),
      qRound((eyeRect.top() + eyeRect.height() * 0.75) * dpr));
  require(topColor.red() > 160 && topColor.blue() < 80 &&
              bottomColor.blue() > 160 && bottomColor.red() < 80,
          "Pro V1 640x480 eye recording with rotation=0 must remain upright and not be inverted by Lite transform");
  window.close();
}

void testCloseCancelsAnInFlightAsyncOpen() {
  QTemporaryDir temporaryDirectory;
  const std::filesystem::path archivePath = createPlaybackFixture(&temporaryDirectory);
  etcap::RecordingPlaybackWindow window;
  bool completionCalled = false;
  window.show();
  require(window.openRecordingAsync(archivePath, [&](bool, const QString &) {
            completionCalled = true;
            window.show();
          }),
          "asynchronous open must start before cancellation");
  window.close();

  QEventLoop loop;
  QTimer::singleShot(500, &loop, &QEventLoop::quit);
  loop.exec();
  require(!completionCalled, "closing during asynchronous open must cancel its completion");
  require(!window.isVisible(), "a cancelled asynchronous open must not reopen the player");

  QString error;
  require(window.openRecording(archivePath, &error),
          "the cancelled asynchronous result must be reaped for a later open");
}

} // namespace

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  try {
    testTopLevelGeometryAndControls();
    testEmbeddedModeUsesItsParentAndRequestsExit();
    testBothNearEyeImagesAreRendered();
    testPlaybackAppliesTheSharedDarkWindowChrome();
    testSeekPlayPauseEndAndBadReplacement();
    testRotatedRawEyeKeepsAnalysisOverlayCoordinates();
    testProV1AndProV2EyeOrientationMatchesRecordedRotation();
    testMappedGazeSurvivesAnUnjoinableNearEyeRow();
    testCloseCleansPlaybackState();
    testRapidSeekDiscardsAnObsoleteBackgroundFrame();
    testCloseInvalidatesAnInFlightBackgroundFrame();
    testPauseCatchesUpAfterAnInFlightFrame();
    testEndCatchesUpAfterAnInFlightFrame();
    testAsyncOpenCompletesOnTheGuiThread();
    testCancelPendingOpenSuppressesItsCompletion();
    testCloseCancelsAnInFlightAsyncOpen();
    return 0;
  } catch (const std::exception &exception) {
    std::cerr << "FAILED: " << exception.what() << '\n';
    return 1;
  }
}
