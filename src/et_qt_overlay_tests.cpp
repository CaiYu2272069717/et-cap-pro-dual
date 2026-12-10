#include "et_qt_overlay.h"
#include "organic_gaze_overlay.h"
#include "camera_reconnect_policy.h"
#include "camera_selection_policy.h"
#include "camera_operation_gate.h"
#include "connection_banner_policy.h"
#include "near_eye_detection_status.h"
#include "near_eye_generation_gate.h"
#include "near_eye_preview_processor.h"
#include "near_eye_preview_sync.h"
#include "near_eye_stability_history.h"
#include "recording_sequence_policy.h"

#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtGui/QImage>
#include <QtGui/QPainter>

#include <condition_variable>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <string_view>
#include <thread>

namespace {

void require(bool condition, const char *message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

void testFilledMarkerDoesNotLeakBrushState() {
  QImage image(64, 64, QImage::Format_ARGB32);
  image.fill(Qt::black);

  QPainter painter(&image);
  painter.setBrush(Qt::NoBrush);
  painter.setPen(Qt::NoPen);

  etcap::drawFilledMarkerPreservingPainterState(painter, QPointF(32.0, 32.0), 4.0,
                                                QColor("#101010"), QColor("#18c7ff"), 2);

  require(painter.brush().style() == Qt::NoBrush,
          "filled marker drawing must preserve caller brush state");
}

void testHighVisibilityGazeMarkerIsRedAndPreservesPainterState() {
  QImage image(96, 96, QImage::Format_ARGB32);
  image.fill(Qt::transparent);

  QPainter painter(&image);
  painter.setBrush(Qt::NoBrush);
  painter.setPen(Qt::NoPen);
  etcap::drawHighVisibilityGazeMarker(painter, QPointF(48.0, 48.0));

  const QColor center = image.pixelColor(48, 48);
  const QColor ring = image.pixelColor(61, 48);
  const QColor formerCrosshair = image.pixelColor(69, 48);
  require(center.alpha() >= 70 && center.alpha() <= 110 &&
              center.red() > 220 &&
              center.green() < 80 && center.blue() < 90,
          "gaze marker must have a translucent red heat-map fill");
  require(ring.alpha() > 220 && ring.red() > 220 &&
              ring.green() < 80 && ring.blue() < 90,
          "gaze marker must retain an opaque red ring");
  require(formerCrosshair.alpha() < 10,
          "gaze marker must not retain crosshair arms");
  int translucentRedPixels = 0;
  int opaqueRedPixels = 0;
  int darkPixels = 0;
  int whitePixels = 0;
  for (int y = 0; y < image.height(); ++y) {
    for (int x = 0; x < image.width(); ++x) {
      const QColor pixel = image.pixelColor(x, y);
      if (pixel.alpha() >= 60 && pixel.alpha() <= 150 &&
          pixel.red() > 190 &&
          pixel.green() < 110 && pixel.blue() < 120) {
        ++translucentRedPixels;
      }
      if (pixel.alpha() > 200 && pixel.red() > 190 &&
          pixel.green() < 110 && pixel.blue() < 120) {
        ++opaqueRedPixels;
      }
      if (pixel.alpha() > 80 && pixel.red() < 55 &&
          pixel.green() < 55 && pixel.blue() < 55) {
        ++darkPixels;
      }
      if (pixel.alpha() > 80 && pixel.red() > 220 &&
          pixel.green() > 220 && pixel.blue() > 220) {
        ++whitePixels;
      }
    }
  }
  require(translucentRedPixels > 200 && opaqueRedPixels > 100,
          "gaze marker must combine a red ring with translucent red fill");
  require(darkPixels == 0,
          "heat-map gaze marker must not retain the dark crosshair underlay");
  require(whitePixels == 0,
          "gaze marker must not retain the old white ring");
  require(painter.brush().style() == Qt::NoBrush &&
              painter.pen().style() == Qt::NoPen,
          "gaze marker drawing must preserve caller painter state");
}

void testOrganicGazeTrailUsesReferenceAdaptiveFilterAndWindow() {
  etcap::OrganicGazeTrail trail;
  const QSize sourceSize(1920, 1080);
  require(trail.update(QPointF(100.0, 200.0), 0, sourceSize),
          "the first valid gaze sample must start an organic trail");
  require(trail.update(QPointF(120.0, 220.0), 33, sourceSize),
          "a nearby gaze sample must extend the organic trail");

  std::vector<QPointF> points = trail.sourcePoints();
  const qreal distance = std::hypot(20.0, 20.0);
  const qreal alpha = 0.30 + distance / 360.0;
  require(points.size() == 2 &&
              std::abs(points.back().x() - (100.0 + alpha * 20.0)) <
                  1.0e-9 &&
              std::abs(points.back().y() - (200.0 + alpha * 20.0)) <
                  1.0e-9,
          "organic trail filtering must match the reference adaptive formula");

  for (int index = 2; index < 20; ++index) {
    require(trail.update(QPointF(100.0 + index * 20.0, 220.0),
                         index * 33, sourceSize),
            "valid moving gaze samples must remain renderable");
  }
  require(trail.size() <= etcap::kOrganicGazeTrailMaximumSamples,
          "organic trail must retain at most the reference twelve samples");

  require(trail.update(QPointF(1000.0, 600.0), 660, sourceSize),
          "a valid large-jump sample must remain renderable");
  points = trail.sourcePoints();
  require(points.size() == 1 && points.front() == QPointF(1000.0, 600.0),
          "a jump over 240 px must start a new isolated heat spot");

  // Brief gaze dropout (A -> invalid frames for ~100 ms -> B) must hold without
  // flickering and smoothly connect A -> B instead of resetting to a plain circle.
  etcap::OrganicGazeTrail dropoutTrail;
  require(dropoutTrail.update(QPointF(300.0, 300.0), 1000, sourceSize),
          "point A must initialize the dropout continuity trail");
  dropoutTrail.advanceMissingGaze(1033);
  dropoutTrail.advanceMissingGaze(1066);
  dropoutTrail.advanceMissingGaze(1100);
  require(!dropoutTrail.empty() && dropoutTrail.displayOpacityAt(1100) == 1.0,
          "brief gaze dropout under 180 ms must keep the trail alive at full opacity");
  require(dropoutTrail.update(QPointF(360.0, 320.0), 1120, sourceSize),
          "point B resuming after a brief dropout must succeed");
  require(dropoutTrail.size() == 2,
          "A -> brief dropout -> B must preserve both points for continuous organic trail");

  // Fade out smoothly between 180 ms and 360 ms, then hard-clear after 500 ms.
  const qreal midFade = dropoutTrail.displayOpacityAt(1120 + 270);
  require(midFade > 0.3 && midFade < 0.7,
          "prolonged gaze dropout must fade smoothly rather than snapping");
  require(dropoutTrail.displayOpacityAt(1120 + 380) == 0.0,
          "gaze ring must reach zero opacity after fade end");
  dropoutTrail.advanceMissingGaze(1120 + 550);
  require(dropoutTrail.empty(),
          "gaze trail must clear cleanly after exceeding the 500 ms reset gap");
}

void testOrganicHeatmapKeepsCurrentCenterDeepest() {
  QImage image(320, 200, QImage::Format_ARGB32);
  image.fill(Qt::transparent);
  QPainter painter(&image);
  painter.setPen(Qt::NoPen);
  painter.setBrush(Qt::NoBrush);

  const QString previewDir = qEnvironmentVariable("ETCAP_GAZE_PREVIEW_DIR").trimmed();
  if (!previewDir.isEmpty()) {
    QDir().mkpath(previewDir);
    // 1. Diagonal sweeping lime-yellow bubble on black (compare against reference Image 1)
    {
      QImage canvas(420, 320, QImage::Format_ARGB32);
      canvas.fill(QColor(4, 4, 5));
      QPainter p(&canvas);
      const std::vector<QPointF> sweep = {
          QPointF(145.0, 255.0), QPointF(162.0, 228.0), QPointF(180.0, 200.0),
          QPointF(198.0, 174.0), QPointF(214.0, 150.0), QPointF(228.0, 128.0)};
      etcap::drawMappedOrganicGazeHeatmap(
          p, QRectF(0, 0, 420, 320), QRectF(0, 0, 420, 320), QSize(420, 320),
          sweep, 101, nullptr, sweep.back(), 1.0, QColor(212, 225, 55));
      canvas.save(QDir(previewDir).filePath(QStringLiteral("preview_moving_lime.png")));
    }
    // 2. Stationary delicate white ring on dark textured background (compare against reference Image 2)
    {
      QImage canvas(420, 320, QImage::Format_ARGB32);
      canvas.fill(QColor(48, 52, 46));
      QPainter p(&canvas);
      const std::vector<QPointF> rest = {QPointF(210.0, 160.0)};
      etcap::drawMappedOrganicGazeHeatmap(
          p, QRectF(0, 0, 420, 320), QRectF(0, 0, 420, 320), QSize(420, 320),
          rest, 102, nullptr, rest.back(), 1.0, etcap::defaultOrganicGazeColor());
      canvas.save(QDir(previewDir).filePath(QStringLiteral("preview_rest_white.png")));
    }
    // 3. Stationary white ring on bright sky background (verifies Tobii drop shadow visibility)
    {
      QImage canvas(420, 320, QImage::Format_ARGB32);
      canvas.fill(QColor(236, 241, 248));
      QPainter p(&canvas);
      const std::vector<QPointF> rest = {QPointF(210.0, 160.0)};
      etcap::drawMappedOrganicGazeHeatmap(
          p, QRectF(0, 0, 420, 320), QRectF(0, 0, 420, 320), QSize(420, 320),
          rest, 103, nullptr, rest.back(), 1.0, etcap::defaultOrganicGazeColor());
      canvas.save(QDir(previewDir).filePath(QStringLiteral("preview_rest_white_on_bright.png")));
    }
  }

  etcap::OrganicGazeHeatmapCache cache;
  const std::vector<QPointF> points = {
      QPointF(80.0, 100.0), QPointF(120.0, 100.0),
      QPointF(160.0, 100.0)};
  const QColor limeYellow(212, 225, 55);
  etcap::drawMappedOrganicGazeHeatmap(
      painter, QRectF(0.0, 0.0, 320.0, 200.0),
      QRectF(0.0, 0.0, 320.0, 200.0), image.size(), points, 7, &cache,
      std::nullopt, 1.0, limeYellow);

  const QColor center = image.pixelColor(160, 100);
  const QColor outside = image.pixelColor(0, 0);
  int ringPeakAlpha = 0;
  QColor ringPeakColor;
  for (int x = 175; x <= 235; ++x) {
    const QColor px = image.pixelColor(x, 100);
    if (px.alpha() > ringPeakAlpha) {
      ringPeakAlpha = px.alpha();
      ringPeakColor = px;
    }
  }
  int tailMaxAlpha = 0;
  for (int x = 35; x <= 75; ++x) {
    for (int y = 75; y <= 125; ++y) {
      tailMaxAlpha = std::max(tailMaxAlpha, image.pixelColor(x, y).alpha());
    }
  }
  require(center.alpha() <= 35,
          "transparent hollow gaze ring must keep the current gaze center clear");
  require(ringPeakAlpha >= 140 &&
              ringPeakColor.red() > 190 && ringPeakColor.green() > 200 &&
              ringPeakColor.blue() < 165,
          "head contour must render a bright luminous ring in the configured custom color");
  require(tailMaxAlpha >= 30 && tailMaxAlpha < ringPeakAlpha,
          "older motion samples must remain as a softer ecological glow trail");
  require(outside.alpha() == 0,
          "organic gaze ring rendering must stay within its local effect bounds");
  require(painter.pen().style() == Qt::NoPen &&
              painter.brush().style() == Qt::NoBrush,
          "organic gaze ring drawing must preserve caller painter state");

  QImage cachedImage(image.size(), QImage::Format_ARGB32);
  cachedImage.fill(Qt::transparent);
  QPainter cachedPainter(&cachedImage);
  etcap::drawMappedOrganicGazeHeatmap(
      cachedPainter, QRectF(0.0, 0.0, 320.0, 200.0),
      QRectF(0.0, 0.0, 320.0, 200.0), cachedImage.size(), points, 7,
      &cache, std::nullopt, 1.0, limeYellow);
  require(cache.buildCount() == 1 &&
              cachedImage.pixelColor(195, 100) == image.pixelColor(195, 100),
          "an unchanged trail, layout, and color must reuse the rendered overlay");
  etcap::drawMappedOrganicGazeHeatmap(
      cachedPainter, QRectF(0.0, 0.0, 320.0, 200.0),
      QRectF(0.0, 0.0, 320.0, 200.0), cachedImage.size(), points, 8,
      &cache, std::nullopt, 1.0, limeYellow);
  require(cache.buildCount() == 2,
          "a new gaze observation must invalidate the rendered overlay cache");
  etcap::drawMappedOrganicGazeHeatmap(
      cachedPainter, QRectF(0.0, 0.0, 320.0, 200.0),
      QRectF(0.0, 0.0, 320.0, 200.0), cachedImage.size(), points, 8,
      &cache, std::nullopt, 1.0, QColor(42, 230, 247));
  require(cache.buildCount() == 3,
          "changing the gaze ring color must invalidate the rendered overlay cache");

  // Verify Tobii-style drop shadow keeps the default white ring legible on bright sky backgrounds.
  {
    const QColor brightSky(236, 241, 248);
    QImage brightCanvas(240, 240, QImage::Format_ARGB32);
    brightCanvas.fill(brightSky);
    QPainter bp(&brightCanvas);
    etcap::drawMappedOrganicGazeHeatmap(
        bp, QRectF(0.0, 0.0, 240.0, 240.0), QRectF(0.0, 0.0, 240.0, 240.0),
        brightCanvas.size(), {QPointF(120.0, 120.0)}, 99, nullptr,
        std::nullopt, 1.0, etcap::defaultOrganicGazeColor());
    int maxDarkContrast = 0;
    for (int y = 70; y <= 170; ++y) {
      for (int x = 70; x <= 170; ++x) {
        const QColor px = brightCanvas.pixelColor(x, y);
        const int delta = std::max({brightSky.red() - px.red(),
                                    brightSky.green() - px.green(),
                                    brightSky.blue() - px.blue()});
        maxDarkContrast = std::max(maxDarkContrast, delta);
      }
    }
    require(maxDarkContrast >= 40,
            "default white hollow ring must include a dark drop shadow for bright-scene contrast");
  }

  // Verify historical comet wake decays smoothly as sample freshness drops toward 0.
  {
    QImage agedImage(image.size(), QImage::Format_ARGB32);
    agedImage.fill(Qt::transparent);
    QPainter ap(&agedImage);
    etcap::drawMappedOrganicGazeHeatmap(
        ap, QRectF(0.0, 0.0, 320.0, 200.0), QRectF(0.0, 0.0, 320.0, 200.0),
        agedImage.size(), points, 100, nullptr, std::nullopt, 1.0, limeYellow,
        {0.05F, 0.08F, 1.0F});
    int agedTailMaxAlpha = 0;
    for (int x = 35; x <= 75; ++x) {
      for (int y = 75; y <= 125; ++y) {
        agedTailMaxAlpha = std::max(agedTailMaxAlpha, agedImage.pixelColor(x, y).alpha());
      }
    }
    require(agedTailMaxAlpha < tailMaxAlpha / 2,
            "aging trail samples must smoothly fade out before 400 ms eviction");
  }
}

void testOrganicHeatmapWorstCaseFitsFrameBudget() {
  const QSize sourceSize(1920, 1080);
  const QSize viewportSize(1152, 656);
  const QRectF viewport(QPointF(0.0, 0.0), viewportSize);
  const std::vector<QPointF> nearThresholdSweep = {
      QPointF(100.0, 100.0), QPointF(250.0, 270.0),
      QPointF(400.0, 440.0), QPointF(550.0, 610.0),
      QPointF(700.0, 780.0), QPointF(850.0, 950.0),
      QPointF(1070.0, 950.0), QPointF(1290.0, 950.0),
      QPointF(1510.0, 950.0), QPointF(1730.0, 950.0),
      QPointF(1580.0, 780.0), QPointF(1730.0, 610.0)};

  std::int64_t bestColdRenderNs =
      std::numeric_limits<std::int64_t>::max();
  for (int run = 0; run < 4; ++run) {
    QImage image(viewportSize, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    etcap::OrganicGazeHeatmapCache cache;
    QElapsedTimer timer;
    timer.start();
    etcap::drawMappedOrganicGazeHeatmap(
        painter, viewport, viewport, sourceSize, nearThresholdSweep,
        static_cast<std::uint64_t>(run + 1), &cache);
    bestColdRenderNs = std::min(bestColdRenderNs, timer.nsecsElapsed());
    require(cache.buildCount() == 1,
            "each cold worst-case render must build exactly one heatmap");
  }

  if (bestColdRenderNs >= 33'000'000) {
    qWarning("organic heatmap best cold render: %.3f ms",
             bestColdRenderNs / 1'000'000.0);
  }
  require(bestColdRenderNs < 33'000'000,
          "a twelve-sample near-threshold sweep at the largest viewport "
          "must fit the 30 fps frame budget");
}

void testMappedHighVisibilityGazeMarkerStaysInsideCenterCroppedViewport() {
  const QRectF centerCroppedImage(-50.0, 0.0, 200.0, 100.0);
  const QRectF viewport(0.0, 0.0, 100.0, 100.0);
  const QSize sourceSize(200, 100);
  const qreal inset = etcap::highVisibilityGazeMarkerPaintExtent();

  const auto center = etcap::mappedHighVisibilityGazeMarkerCenter(
      centerCroppedImage, viewport, sourceSize, QPointF(100.0, 50.0));
  const auto left = etcap::mappedHighVisibilityGazeMarkerCenter(
      centerCroppedImage, viewport, sourceSize, QPointF(0.0, 50.0));
  const auto right = etcap::mappedHighVisibilityGazeMarkerCenter(
      centerCroppedImage, viewport, sourceSize, QPointF(200.0, 50.0));
  const auto top = etcap::mappedHighVisibilityGazeMarkerCenter(
      centerCroppedImage, viewport, sourceSize, QPointF(100.0, 0.0));
  const auto bottom = etcap::mappedHighVisibilityGazeMarkerCenter(
      centerCroppedImage, viewport, sourceSize, QPointF(100.0, 100.0));

  require(center && left && right && top && bottom,
          "valid gaze points must map into the visible center-cropped viewport");
  require(*center == QPointF(50.0, 50.0),
          "center gaze must retain its mapped center");
  require(std::abs(left->x() - inset) < 1e-9 &&
              std::abs(right->x() - (viewport.right() - inset)) < 1e-9 &&
              std::abs(top->y() - inset) < 1e-9 &&
              std::abs(bottom->y() - (viewport.bottom() - inset)) < 1e-9,
          "all edge gaze points must be inset by the complete ring shadow extent");
}

void testNearEyeOverlayMapsSourceCenterToPreviewCenter() {
  const QRectF source(0.0, 0.0, 640.0, 480.0);
  const QRectF preview(80.0, 0.0, 640.0, 480.0);

  const QPointF mapped =
      etcap::mapNearEyeSourcePoint(source, preview, QPointF(320.0, 240.0));

  require(mapped == QPointF(400.0, 240.0),
          "source center must map to displayed-image center");
}

void testCompletedNearEyeFrameRemainsRenderableAfterNewCaptureArrives() {
  const std::uint32_t processedSequence = 41;
  const std::uint32_t currentCaptureSequence = 42;
  require(processedSequence != currentCaptureSequence,
          "test setup must model asynchronous inference lag");
  require(etcap::nearEyeResultRenderable(true, true),
          "a completed result must remain renderable after acquisition advances");
}

void testNearEyeOverlayVisibilityFollowsDisplaySettings() {
  require(etcap::nearEyeOverlayVisible(true, true),
          "enabled preview and overlay settings must allow near-eye overlay drawing");
  require(!etcap::nearEyeOverlayVisible(true, false),
          "disabled overlay setting must suppress near-eye overlay drawing");
  require(!etcap::nearEyeOverlayVisible(false, true),
          "hidden preview must suppress near-eye overlay drawing");
}

void testNearEyeOverlayClipConfinesDrawingToPreview() {
  QImage image(32, 32, QImage::Format_ARGB32);
  image.fill(Qt::transparent);

  QPainter painter(&image);
  etcap::clipNearEyeOverlayToPreview(painter, QRectF(8.0, 8.0, 16.0, 16.0));
  painter.fillRect(QRectF(0.0, 0.0, 32.0, 32.0), Qt::green);
  painter.end();

  require(image.pixelColor(4, 4).alpha() == 0,
          "near-eye overlay drawing must not escape the preview rectangle");
  require(image.pixelColor(16, 16).alpha() != 0,
          "near-eye overlay drawing must remain visible inside the preview rectangle");
}

void testNearEyeDetectionStatusReportsOnlyDetectionAndModelState() {
  etcap::NearEyeDetectionStatusInput input;
  require(etcap::nearEyeDetectionStatusText(input) ==
              QStringLiteral("NEAR EYE  2D检测未成功 · 3D模型未建立"),
          "stopped processor must report unsuccessful 2D detection and no 3D model");

  input.processorRunning = true;
  require(etcap::nearEyeDetectionStatusText(input) ==
              QStringLiteral("NEAR EYE  2D检测未成功 · 3D模型未建立"),
          "running processor without output must keep both states negative");

  input.hasProcessedFrame = true;
  require(etcap::nearEyeDetectionStatusText(input) ==
              QStringLiteral("NEAR EYE  2D检测未成功 · 3D模型未建立"),
          "processed frame without a pupil must report unsuccessful 2D detection");

  input.pupilDetected = true;
  require(etcap::nearEyeDetectionStatusText(input) ==
              QStringLiteral("NEAR EYE  2D检测成功 · 3D模型未建立"),
          "pupil-only result must report successful 2D detection and no 3D model");

  input.eyeModelValid = true;
  require(etcap::nearEyeDetectionStatusText(input) ==
              QStringLiteral("NEAR EYE  2D检测成功 · 3D模型已建立"),
          "valid model must report successful 2D detection and an established 3D model");

  input.pupilDetected = false;
  require(etcap::nearEyeDetectionStatusText(input) ==
              QStringLiteral("NEAR EYE  2D检测未成功 · 3D模型已建立"),
          "2D detection and 3D model state must be reported independently");
}

void testCalibrationGazeQualityIgnoresModelConfidence() {
  etcap::NearEyePreviewResult result;
  result.eyeModelValid = true;
  result.eyeModel.valid = true;
  result.eyeModel.modelConfidence = 0.10;
  require(etcap::nearEyeCalibrationGazeQualityUsable(result),
          "calibration must accept a valid 3D gaze regardless of model confidence");

  result.eyeModel.modelConfidence = std::numeric_limits<double>::quiet_NaN();
  require(etcap::nearEyeCalibrationGazeQualityUsable(result),
          "model confidence must not participate in the calibration gaze gate");

  result.eyeModel.valid = false;
  require(!etcap::nearEyeCalibrationGazeQualityUsable(result),
          "calibration must still require a valid 3D gaze result");
}

void testRealtimeGazeQualityDoesNotRequireCalibrationStability() {
  etcap::NearEyePreviewResult result;
  result.frame.hasFrame = true;
  result.pupilDetected = true;
  result.pupil.valid = true;
  result.pupil.cx = 320.0;
  result.pupil.cy = 240.0;
  result.pupil.majorRadius = 20.0;
  result.pupil.minorRadius = 15.0;
  result.pupil.thetaRadians = 0.25;
  result.eyeModelValid = true;
  result.eyeModel.valid = true;
  result.eyeModel.modelConfidence = 0.50;
  result.stable = false;
  result.stableSeconds = 0.0;

  require(etcap::nearEyeRealtimeGazeQualityUsable(result),
          "a current valid 3D gaze must map even while the calibration stability window is open");

  result.eyeModel.modelConfidence = 0.49;
  require(etcap::nearEyeRealtimeGazeQualityUsable(result),
          "realtime mapping must ignore model confidence once 3D geometry is valid");
}

void testNearEyeStabilityHistorySuppliesFourteenPriorFrames() {
  etcap::NearEyeStabilityHistory history;
  for (uint32_t sequence = 1; sequence <= 14; ++sequence) {
    etcap::NearEyePreviewFrame frame;
    frame.jpeg = QByteArray("frame");
    frame.sequence = sequence;
    frame.steadySeconds = sequence / 30.0;
    frame.width = 640;
    frame.height = 480;
    frame.hasFrame = true;
    history.append(frame);
  }
  etcap::NearEyePreviewFrame current;
  current.jpeg = QByteArray("current");
  current.sequence = 15;
  current.steadySeconds = 15.0 / 30.0;
  current.width = 640;
  current.height = 480;
  current.hasFrame = true;

  const auto prior = history.framesBefore(current);
  require(prior.size() == 14, "stability requires fourteen prior eye frames");
  require(prior.front().sequence == 1 && prior.back().sequence == 14,
          "history must exclude the current eye frame");

  history.clear();
  require(history.framesBefore(current).empty(),
          "a calibration-point reset must clear prior eye frames");
}

void testCameraReconnectPolicyTargetsOnlyMissingStreams() {
  require(!etcap::cameraStreamStalled(10.0, 11.99, 2.0),
          "frames younger than the retry interval must keep streaming");
  require(etcap::cameraStreamStalled(10.0, 12.0, 2.0),
          "two seconds without a frame must trigger reconnection");
  require(!etcap::cameraStreamStalled(10.0, 9.0, 2.0),
          "a non-monotonic clock value must not trigger reconnection");
}

void testCameraSelectionTargetsExactPhysicalDevice() {
  const etcap::CameraDeviceInfo first{"USB Camera", "", 0x0BDE, 0x8076, 1, 4};
  const etcap::CameraDeviceInfo second{"USB Camera", "", 0x0BDE, 0x8076, 1, 5};
  require(etcap::cameraDeviceKey(first) != etcap::cameraDeviceKey(second),
          "camera selection keys must distinguish otherwise-identical devices by USB address");
  etcap::CameraDeviceInfo restored;
  require(etcap::cameraDeviceFromKey(etcap::cameraDeviceKey(second), &restored) &&
              restored.product == second.product && restored.serial == second.serial &&
              restored.vid == second.vid && restored.pid == second.pid &&
              restored.bus == second.bus && restored.address == second.address,
          "persisted camera selection keys must restore the complete physical identity");

  CameraSpec preset{"Left Eye", "USB Camera", "", 0x0BDE, 0x8076, 640, 480, 24, 240, true, true, 2.0f};
  preset.excludedDevices.emplace_back(9, 9);
  CameraSpec selected = etcap::cameraSpecForDevice(preset, second, "Left Eye", true);
  require(selected.product == second.product && selected.vid == second.vid && selected.pid == second.pid &&
              selected.bus == second.bus && selected.address == second.address,
          "manual selection must copy the exact physical device identity into the camera spec");
  require(selected.width == 640 && selected.height == 480 && selected.actualFps == 240 && selected.rotate180,
          "manual selection must preserve the near-eye role's stream mode and orientation");
  require(selected.matchIndex == 0 && selected.excludedDevices.empty(),
          "an exact manual selection must clear automatic-match offsets and exclusions");

  const etcap::CameraDeviceInfo descriptorWithoutProduct{"", "SERIAL", 0x1234, 0x5678, 2, 3};
  const CameraSpec productless =
      etcap::cameraSpecForDevice(preset, descriptorWithoutProduct, "Scene", false);
  require(productless.product.empty() && productless.vid == 0x1234 && productless.pid == 0x5678,
          "manual selection must preserve an empty product descriptor and rely on exact USB identity");
}

void testBinocularAutomaticSelectionUsesDistinctMatchIndices() {
  require(etcap::automaticEyeCameraMatchIndex(false, false) == 0 &&
              etcap::automaticEyeCameraMatchIndex(true, false) == 1 &&
              etcap::automaticEyeCameraMatchIndex(false, true) == 1 &&
              etcap::automaticEyeCameraMatchIndex(true, true) == 0,
          "automatic binocular selection must reverse the first and second camera IDs when swapped");

  const etcap::CameraDeviceInfo id1{"USB 2.0 Camera", "SN0001", 0x0C45, 0x6366, 3, 6};
  const etcap::CameraDeviceInfo id0{"USB 2.0 Camera", "SN0001", 0x0C45, 0x6366, 3, 5};
  const std::vector<etcap::CameraDeviceInfo> devices{id1, id0};
  CameraSpec spec{"Left Eye", "USB 2.0 Camera", "", 0x0C45, 0x6366, 640, 480, 30, 30};
  spec.matchIndex = etcap::automaticEyeCameraMatchIndex(false, false);
  const etcap::CameraDeviceInfo *left = etcap::cameraDeviceForSpec(devices, spec);
  spec.matchIndex = etcap::automaticEyeCameraMatchIndex(true, false);
  const etcap::CameraDeviceInfo *right = etcap::cameraDeviceForSpec(devices, spec);
  require(left != nullptr && left->address == 5 && right != nullptr && right->address == 6,
          "normal Lite routing must map sorted USB ID 0 to left and ID 1 to right");

  spec.matchIndex = etcap::automaticEyeCameraMatchIndex(false, true);
  left = etcap::cameraDeviceForSpec(devices, spec);
  spec.matchIndex = etcap::automaticEyeCameraMatchIndex(true, true);
  right = etcap::cameraDeviceForSpec(devices, spec);
  require(left != nullptr && left->address == 6 && right != nullptr && right->address == 5,
          "swapped Lite routing must map sorted USB ID 1 to left and ID 0 to right");
}

void testNearEyeGenerationGateRejectsPreResetWork() {
  etcap::NearEyeGenerationGate gate;
  const std::uint64_t preResetGeneration = gate.current();
  gate.advance();

  bool staleUpdateRan = false;
  const bool accepted = gate.updateIfCurrent(
      preResetGeneration, [&staleUpdateRan] { staleUpdateRan = true; });
  require(!accepted && !staleUpdateRan,
          "a pre-reset near-eye frame must not update the reset 3D model");
}

void testNearEyeGenerationGateOrdersResetAfterInFlightUpdate() {
  etcap::NearEyeGenerationGate gate;
  const std::uint64_t preResetGeneration = gate.current();
  std::mutex testMutex;
  std::condition_variable testCondition;
  bool updateStarted = false;
  bool releaseUpdate = false;
  int modelState = 0;

  std::thread updater([&] {
    gate.updateIfCurrent(preResetGeneration, [&] {
      std::unique_lock<std::mutex> lock(testMutex);
      updateStarted = true;
      testCondition.notify_all();
      testCondition.wait(lock, [&releaseUpdate] { return releaseUpdate; });
      modelState = 1;
    });
  });
  {
    std::unique_lock<std::mutex> lock(testMutex);
    testCondition.wait(lock, [&updateStarted] { return updateStarted; });
  }
  std::thread resetter([&] {
    gate.advance();
    gate.withModelLock([&modelState] { modelState = 0; });
  });
  while (gate.current() == preResetGeneration) {
    std::this_thread::yield();
  }
  {
    std::lock_guard<std::mutex> lock(testMutex);
    releaseUpdate = true;
  }
  testCondition.notify_all();

  updater.join();
  resetter.join();
  require(modelState == 0,
          "near-eye reset must run after an accepted in-flight 3D model update");
}

void testNearEyeRoiStabilityUsesPointZeroTwoMaximumChange() {
  require(etcap::nearEyeRoiDiffStable(0.020),
          "the ROI stability gate must accept the inclusive 0.020 boundary");
  require(!etcap::nearEyeRoiDiffStable(0.020001),
          "the ROI stability gate must reject maximum normalized change above 0.020");
  require(!etcap::nearEyeRoiDiffStable(std::numeric_limits<double>::quiet_NaN()),
          "the ROI stability gate must reject a non-finite maximum change");
}

void testNearEyeRoiStabilityDoesNotRequireValidPupilEllipse() {
  etcap::NearEyePreviewResult result;
  result.frame.hasFrame = true;
  result.pupilDetected = true;
  result.pupil.valid = false;
  result.pupilRoi = QRect(20, 30, 96, 96);
  result.stable = true;
  result.stableSeconds = 0.50;
  result.diffMeanNorm = 0.020;
  result.diffMaxNorm = 0.020;

  require(etcap::nearEyeRoiStabilityUsable(result),
          "ROI stability must not depend on pupil ellipse validity or geometry");

  result.pupilRoi = QRect();
  require(!etcap::nearEyeRoiStabilityUsable(result),
          "ROI stability must still require a valid near-eye image region");
}

void testLiteOperationAcceptsDirectMlOrCpuForEveryEnabledEyeChannel() {
  const QString directMl = QStringLiteral("ONNX Runtime DirectML DML2 HighPerformance 1.24.4");
  const QString cpu = QStringLiteral("OpenCV DNN CPU");
  require(etcap::liteNearEyeProcessorsReady(false, true, directMl, false, {}),
          "single-eye operation must accept a running DirectML processor");
  require(etcap::liteNearEyeProcessorsReady(false, true, cpu, false, {}),
          "single-eye operation must accept the CPU fallback backend");
  require(!etcap::liteNearEyeProcessorsReady(true, true, directMl, false, {}),
          "binocular operation must reject a stopped right-eye processor");
  require(etcap::liteNearEyeProcessorsReady(true, true, directMl, true, cpu),
          "binocular operation must accept a CPU fallback on either eye channel");
  require(!etcap::liteNearEyeProcessorsReady(false, true, QStringLiteral("not_loaded"),
                                             false, {}),
          "operation must reject an unloaded inference backend");
  require(etcap::liteNearEyeProcessorsReady(true, true, directMl, true, directMl),
          "binocular operation must accept DirectML on both eye channels");
}

void testAutomaticCameraSelectionReportsMatchedPhysicalDevice() {
  const etcap::CameraDeviceInfo secondEye{"USB Camera", "RIGHT", 0x0BDE, 0x8076, 2, 8};
  const etcap::CameraDeviceInfo scene{"USB HDR Camera", "SCENE", 0x0EDC, 0x2B10, 1, 4};
  const etcap::CameraDeviceInfo firstEye{"USB Camera", "LEFT", 0x0BDE, 0x8076, 2, 7};
  const std::vector<etcap::CameraDeviceInfo> devices{secondEye, scene, firstEye};

  CameraSpec sceneSpec{"Scene", "USB Camera", "", 0x0EDC, 0x2B10, 1920, 1080, 30, 30};
  const etcap::CameraDeviceInfo *matchedScene = etcap::cameraDeviceForSpec(devices, sceneSpec);
  require(matchedScene != nullptr && matchedScene->serial == "SCENE",
          "automatic scene selection must report the supported scene camera it will actually open");

  CameraSpec leftSpec{"Left Eye", "USB Camera", "", 0x0BDE, 0x8076, 640, 480, 24, 240};
  leftSpec.matchIndex = etcap::automaticEyeCameraMatchIndex(false);
  const etcap::CameraDeviceInfo *matchedLeft = etcap::cameraDeviceForSpec(devices, leftSpec);
  require(matchedLeft != nullptr && matchedLeft->serial == "LEFT",
          "automatic left-eye selection must report the first matching physical camera");

  CameraSpec rightSpec = leftSpec;
  rightSpec.label = "Right Eye";
  rightSpec.matchIndex = etcap::automaticEyeCameraMatchIndex(true);
  const etcap::CameraDeviceInfo *matchedRight = etcap::cameraDeviceForSpec(devices, rightSpec);
  require(matchedRight != nullptr && matchedRight->serial == "RIGHT",
          "automatic right-eye selection must report the second matching physical camera");

  rightSpec.matchIndex = 0;
  rightSpec.excludedDevices.emplace_back(firstEye.bus, firstEye.address);
  matchedRight = etcap::cameraDeviceForSpec(devices, rightSpec);
  require(matchedRight != nullptr && matchedRight->serial == "RIGHT",
          "automatic selection display must honor devices excluded by another assigned role");
}

void testAutomaticHardwareKitSelection() {
  using etcap::HardwareKit;
  const etcap::CameraDeviceInfo v2Scene{"", "", 0x0BDE, 0xB740, 1, 1};
  const etcap::CameraDeviceInfo v2Left{"", "", 0x0BDE, 0xC0A1, 1, 2};
  const etcap::CameraDeviceInfo v2Right{"", "", 0x0BDE, 0xC0A2, 1, 3};
  const etcap::CameraDeviceInfo v1Scene{"", "", 0x0EDC, 0x2B10, 1, 4};
  const etcap::CameraDeviceInfo v1Eye{"", "", 0x0BDE, 0x8076, 1, 5};
  const etcap::CameraDeviceInfo liteScene{"", "", 0x10BB, 0x2B08, 1, 6};
  const etcap::CameraDeviceInfo liteEye1{"", "same", 0x0C45, 0x6366, 1, 7, "lite-eye-1"};
  const etcap::CameraDeviceInfo liteEye2{"", "same", 0x0C45, 0x6366, 1, 8, "lite-eye-2"};
  const etcap::CameraDeviceInfo webcam{"USB Camera", "", 0x174F, 0x246A, 1, 9};
  const auto detect = [](const std::vector<etcap::CameraDeviceInfo> &devices,
                         HardwareKit connected = HardwareKit::Unknown, bool binocular = false) {
    return etcap::autoSelectHardwareKit(devices, connected, binocular);
  };
  require(detect({}) == HardwareKit::Unknown && detect({webcam}) == HardwareKit::Unknown,
          "do not connect when no supported glasses are detected");
  require(detect({v2Scene, v2Left, v2Right}) == HardwareKit::Unknown,
          "Pro V1 + Lite edition must ignore Pro V2 cameras");
  require(detect({liteScene, liteEye1, liteEye2}, HardwareKit::Unknown, true) ==
              HardwareKit::ThreeUsbLite,
          "3-USB Lite binocular kit must be auto-detected when complete");
  require(detect({liteScene, liteEye1}, HardwareKit::Unknown, true) == HardwareKit::Unknown &&
              detect({liteScene, liteEye1}, HardwareKit::Unknown, false) ==
                  HardwareKit::ThreeUsbLite,
          "3-USB Lite binocular mode requires 2 eye cameras while monocular accepts 1");
  const etcap::CameraDeviceInfo liteEye1Upper{"", "same", 0x0C45, 0x6366, 1, 7, "LITE-EYE-1"};
  require(detect({liteScene, liteEye1, liteEye1Upper}, HardwareKit::Unknown, true) ==
              HardwareKit::Unknown,
          "case-variant duplicate DirectShow path must not count as a second Lite eye");
  require(detect({v1Scene}) == HardwareKit::Unknown && detect({v1Eye}) == HardwareKit::Unknown,
          "Pro V1 requires both scene (0EDC:2B10) and right eye (0BDE:8076)");
  require(detect({v1Eye, v1Scene, v2Scene, v2Left, v2Right, liteScene, liteEye1, liteEye2},
                 HardwareKit::Unknown, true) == HardwareKit::ProV1,
          "Pro V1 takes priority over 3-USB Lite when both are present");
  require(detect({v1Eye, v1Scene, liteScene, liteEye1, liteEye2},
                 HardwareKit::ThreeUsbLite, true) == HardwareKit::ThreeUsbLite,
          "an already connected 3-USB Lite kit must stay sticky when Pro V1 is plugged in");
  require(detect({v1Eye, liteScene, liteEye1, liteEye2}, HardwareKit::Unknown, true) ==
              HardwareKit::ThreeUsbLite,
          "an unpaired Pro eye must not take the front camera from a complete 3-USB Lite kit");
  require(detect({v1Eye, liteScene}, HardwareKit::Unknown, true) == HardwareKit::ProV1,
          "a Pro V1 kit alone must keep supporting the alternate 10BB:2B08 scene module");
  require(detect({v1Eye, liteScene, liteEye1, liteEye2}, HardwareKit::ProV1, true) ==
              HardwareKit::ProV1,
          "a Pro V1 kit already bound to its 10BB:2B08 scene must not be preempted");

  // Capability-based Scene matching for alternate Pro V1 scene camera batches (different VID/PID/FriendlyName):
  etcap::CameraDeviceInfo altBatchScene{"HD 1080P Webcam Module B", "", 0x1A2B, 0x3C4D, 1, 10, "alt-scene-path"};
  altBatchScene.mjpgProfiles.push_back(etcap::CameraStreamProfile{1920, 1080, 30, 30, false});
  etcap::CameraDeviceInfo laptopCam{"Integrated Camera", "", 0x174F, 0x246A, 1, 11, "laptop-cam-path"};
  laptopCam.mjpgProfiles.push_back(etcap::CameraStreamProfile{1920, 1080, 30, 30, false});
  require(detect({v1Eye, laptopCam}) == HardwareKit::Unknown,
          "built-in laptop webcam must NEVER be mistaken for Pro V1 scene camera");
  require(detect({v1Eye, laptopCam, altBatchScene}) == HardwareKit::ProV1,
          "external MJPG 1080p scene camera from another batch must match Pro V1 by capability");
  const etcap::CameraDeviceInfo *pickedScene =
      etcap::selectBestProV1SceneDevice({v1Eye, laptopCam, altBatchScene});
  require(pickedScene != nullptr && pickedScene->vid == 0x1A2B && pickedScene->pid == 0x3C4D,
          "capability matcher must pick the external batch scene camera over built-in laptop webcam");

  CameraSpec dshowSpec;
  dshowSpec.dshowDevicePath = "@device:pnp:LITE-EYE-1";
  require(etcap::cameraDeviceMatchesSpec(liteEye1, dshowSpec),
          "DirectShow device path matching must be case-insensitive and ignore @device:pnp: prefix");

  // External USB HD webcam on a lower USB bus must NOT steal 3-USB Lite's exact Scene (10BB:2B08).
  etcap::CameraDeviceInfo externalWebcam{"Logitech HD Webcam", "", 0x046D, 0x0825, 1, 1, "ext-webcam"};
  externalWebcam.hardwareKit = HardwareKit::Unknown;
  externalWebcam.mjpgProfiles.push_back(etcap::CameraStreamProfile{1920, 1080, 30, 30, false});
  etcap::CameraDeviceInfo liteSceneHigherBus{"", "", 0x10BB, 0x2B08, 3, 8, "lite-scene"};
  liteSceneHigherBus.hardwareKit = HardwareKit::ThreeUsbLite;
  liteSceneHigherBus.mjpgProfiles.push_back(etcap::CameraStreamProfile{1920, 1080, 30, 30, false});
  CameraSpec liteSceneSpec;
  liteSceneSpec.label = "Scene";
  liteSceneSpec.hardwareKit = HardwareKit::ThreeUsbLite;
  liteSceneSpec.vid = 0x10BB;
  liteSceneSpec.pid = 0x2B08;
  const etcap::CameraDeviceInfo *pickedLiteScene =
      etcap::cameraDeviceForSpec({externalWebcam, liteSceneHigherBus}, liteSceneSpec);
  require(pickedLiteScene != nullptr && pickedLiteScene->vid == 0x10BB &&
              pickedLiteScene->pid == 0x2B08,
          "3-USB Lite automatic Scene matching must prefer exact 10BB:2B08 over external USB webcams");

  // 3-USB Lite unit shipped with alternate 0EDC:2B10 scene camera + two 0C45:6366 eyes:
  require(detect({v1Scene, liteEye1, liteEye2}, HardwareKit::Unknown, true) ==
              HardwareKit::ThreeUsbLite,
          "3-USB Lite with 0EDC:2B10 scene + two 0C45:6366 eyes must auto-select ThreeUsbLite");
  require(detect({v1Eye, v1Scene, liteEye1, liteEye2}, HardwareKit::Unknown, true) ==
              HardwareKit::ProV1,
          "Pro V1 with its own 0EDC:2B10 scene and 0BDE:8076 eye must still take priority over Lite");
  etcap::CameraDeviceInfo altLiteScene{"USB Camera", "", 0x0EDC, 0x2B10, 1, 2, "alt-lite-scene"};
  altLiteScene.hardwareKit = HardwareKit::ProV1;
  altLiteScene.mjpgProfiles.push_back(etcap::CameraStreamProfile{1920, 1080, 30, 30, false});
  const etcap::CameraDeviceInfo *pickedAltLiteScene =
      etcap::cameraDeviceForSpec({externalWebcam, altLiteScene}, liteSceneSpec);
  require(pickedAltLiteScene != nullptr && pickedAltLiteScene->vid == 0x0EDC &&
              pickedAltLiteScene->pid == 0x2B10,
          "3-USB Lite automatic Scene matching must fall back to alternate 0EDC:2B10 scene module");

  // Pinned DirectShow device path with matchIndex==1 (Left Eye default swapped) must still resolve:
  CameraSpec pinnedLeftEye;
  pinnedLeftEye.label = "Left Eye";
  pinnedLeftEye.hardwareKit = HardwareKit::ThreeUsbLite;
  pinnedLeftEye.vid = 0x0C45;
  pinnedLeftEye.pid = 0x6366;
  pinnedLeftEye.matchIndex = 1;
  pinnedLeftEye.dshowDevicePath = liteEye2.dshowDevicePath;
  const std::vector<etcap::CameraDeviceInfo> pinnedLiteEyes{liteEye1, liteEye2};
  const etcap::CameraDeviceInfo *resolvedPinnedLeft =
      etcap::cameraDeviceForSpec(pinnedLiteEyes, pinnedLeftEye);
  require(resolvedPinnedLeft != nullptr &&
              resolvedPinnedLeft->dshowDevicePath == liteEye2.dshowDevicePath,
          "cameraDeviceForSpec must ignore matchIndex when dshowDevicePath is already pinned");

  // Tier 3 capability fallback for future 3-USB Lite batches with different Scene or Eye VID/PIDs:
  require(detect({laptopCam, liteEye1, liteEye2}, HardwareKit::Unknown, true) ==
              HardwareKit::Unknown,
          "built-in laptop webcam must NEVER be mistaken for 3-USB Lite scene camera");
  require(detect({altBatchScene, liteEye1, liteEye2}, HardwareKit::Unknown, true) ==
              HardwareKit::ThreeUsbLite,
          "external 1080p MJPG scene camera paired with two Lite eyes must auto-select ThreeUsbLite");
  etcap::CameraDeviceInfo altLiteEye1{"IR Eye A", "", 0x2233, 0x4455, 1, 20, "alt-lite-eye-1"};
  altLiteEye1.mjpgProfiles = {{640, 480, 30, 30, false}, {320, 240, 120, 120, false}};
  etcap::CameraDeviceInfo altLiteEye2{"IR Eye B", "", 0x2233, 0x4455, 1, 21, "alt-lite-eye-2"};
  altLiteEye2.mjpgProfiles = {{640, 480, 30, 30, false}, {320, 240, 120, 120, false}};
  require(detect({altBatchScene, altLiteEye1, altLiteEye2}, HardwareKit::Unknown, true) ==
              HardwareKit::ThreeUsbLite,
          "alternate-batch Lite eye modules with 640x480@30 + 320x240@120 MJPG must auto-select ThreeUsbLite");
}

void testNearEyePupilOverlayPenCompensatesForDownscale() {
  const QPen pen = etcap::nearEyePupilOverlayPen(
      QColor(etcap::kNearEyePupilOverlayColorHex),
      QRectF(0.0, 0.0, 640.0, 480.0), QRectF(0.0, 0.0, 216.0, 162.0));
  const qreal renderedWidth = pen.widthF() * (216.0 / 640.0);
  require(renderedWidth >= 2.75 && renderedWidth <= 2.85,
          "downscaled eye preview must keep a thick visible green pupil stroke");
}

void testCameraStreamProfilePolicy() {
  const etcap::CameraStreamProfile profile{640, 480, 30, 30, false};
  require(etcap::cameraStreamProfileValid(profile),
          "a normal MJPEG profile with equal descriptor and actual rates must be valid");
  require(etcap::cameraStreamProfileKey(profile) == QStringLiteral("mjpeg|640|480|30|30|0"),
          "camera stream profiles need a stable persistence key");

  etcap::CameraStreamProfile restored;
  require(etcap::cameraStreamProfileFromKey(etcap::cameraStreamProfileKey(profile), &restored) &&
              restored.width == 640 && restored.height == 480 && restored.descriptorFps == 30 &&
              restored.actualFps == 30 && !restored.overrideInterval,
          "a persisted camera stream profile must restore every capture parameter");
  require(!etcap::cameraStreamProfileFromKey(QStringLiteral("mjpeg|640|480|30|240|0"), &restored) &&
              !etcap::cameraStreamProfileFromKey(QStringLiteral("mjpeg|0|480|30|30|0"), &restored),
          "invalid or internally inconsistent profile keys must be rejected");
  require(etcap::cameraStreamProfileDisplayName(profile) ==
              QStringLiteral("MJPEG · 640×480 @ 30 fps"),
          "the device menu profile label must show format, dimensions, and rate");

  CameraSpec preset{"Left Eye", "USB Camera", "", 0x0BDE, 0x8076, 640, 480, 24, 240, true, true, 2.0f};
  const CameraSpec adapted = etcap::cameraSpecWithStreamProfile(preset, profile);
  require(adapted.width == 640 && adapted.height == 480 && adapted.descriptorFps == 30 &&
              adapted.actualFps == 30 && !adapted.overrideInterval && adapted.rotate180,
          "applying a profile must change stream timing while preserving role orientation");

  const etcap::CameraDeviceInfo ordinaryCamera{"USB 2.0 Camera", "SN0001", 0x0C45, 0x6366, 3, 21};
  const etcap::CameraStreamProfile highSpeedOverride{640, 480, 24, 240, true};
  require(!etcap::cameraStreamProfileAllowedForDevice(highSpeedOverride, ordinaryCamera),
          "a persisted high-speed interval override must not be accepted for an arbitrary camera");
  const etcap::CameraDeviceInfo originalEyeCamera{"USB Camera", "", 0x0BDE, 0x8076, 3, 22};
  require(etcap::cameraStreamProfileAllowedForDevice(highSpeedOverride, originalEyeCamera),
          "the verified original eye camera must retain its high-speed interval override");

  const std::vector<etcap::CameraStreamProfile> freshPartialProfiles{{640, 480, 30, 30, false}};
  const std::vector<etcap::CameraStreamProfile> cachedCompleteProfiles{
      {640, 480, 30, 30, false}, {320, 240, 120, 120, false}};
  const auto mergedProfiles =
      etcap::mergedCameraStreamProfiles(freshPartialProfiles, cachedCompleteProfiles);
  require(mergedProfiles.size() == 2 && mergedProfiles[0].width == 640 &&
              mergedProfiles[1].actualFps == 120,
          "a partial live refresh must retain cached profiles from temporarily busy subdevices");

  const std::vector<etcap::CameraStreamProfile> arbitraryCameraProfiles{
      {320, 240, 120, 120, false}, {640, 480, 30, 30, false}};
  const etcap::CameraStreamProfile *recommended =
      etcap::recommendedCameraStreamProfile(arbitraryCameraProfiles, preset);
  require(recommended != nullptr && recommended->width == 640 && recommended->height == 480 &&
              recommended->actualFps == 30,
          "an arbitrary near-eye camera must prefer the role's resolution before a smaller high-rate mode");
}

void testConnectionBannerIdentifiesMissingCameras() {
  require(etcap::missingCameraBannerText(false, true) ==
              QStringLiteral("近眼相机未连接"),
          "missing eye camera must be identified in the connection banner");
  require(etcap::missingCameraBannerText(true, false) ==
              QStringLiteral("前视相机未连接"),
          "missing scene camera must be identified in the connection banner");
  require(etcap::missingCameraBannerText(false, false) ==
              QStringLiteral("设备未连接，请检查线缆"),
          "a fully disconnected device must show the cable guidance banner");
  require(etcap::missingCameraBannerText(true, true).isEmpty(),
          "a successful camera connection must not show a banner");
  require(etcap::missingCameraBannerText(true, false, true, true) ==
              QStringLiteral("右近眼相机未连接"),
          "binocular mode must identify a missing right-eye camera");
  require(etcap::missingCameraBannerText(false, false, false, true) ==
              QStringLiteral("设备未连接，请检查线缆"),
          "the production banner must show cable guidance when every camera is missing");
}

void testCameraOperationsRequireBothLiveStreams() {
  require(!etcap::cameraOperationAllowed(false, true),
          "recording and calibration must be blocked when the eye camera is missing");
  require(!etcap::cameraOperationAllowed(true, false),
          "recording and calibration must be blocked when the scene camera is missing");
  require(!etcap::cameraOperationAllowed(false, false),
          "recording and calibration must be blocked when both cameras are missing");
  require(etcap::cameraOperationAllowed(true, true),
          "recording and calibration must be allowed when both streams are live");
  require(etcap::cameraOperationConnectionMessage(false, true) ==
              QStringLiteral("近眼相机未连接"),
          "the operation gate must identify a missing eye camera");
  require(etcap::cameraOperationConnectionMessage(true, false) ==
              QStringLiteral("前视相机未连接"),
          "the operation gate must identify a missing scene camera");
  require(etcap::cameraOperationConnectionMessage(false, false) ==
              QStringLiteral("设备未连接，请检查线缆"),
          "the operation gate must show cable guidance when the device is disconnected");
}

void testRecordingSequenceResetInvalidatesReconnectSpanningSessions() {
  require(etcap::recordingSequenceContinues(100, 101),
          "an increasing UVC sequence must remain valid within a recording");
  require(!etcap::recordingSequenceContinues(100, 1),
          "a UVC sequence reset after reconnect must invalidate the recording session");
  require(!etcap::recordingSequenceContinues(100, 100),
          "a duplicate UVC sequence must invalidate the recording session");
  require(etcap::recordingSequenceContinues(0xFFFFFFFFU, 0U),
          "the natural 32-bit UVC sequence wrap must remain valid");
}

} // namespace

int main(int argc, char **argv) {
  try {
    if (argc == 2 && std::string_view(argv[1]) == "--hardware-kit-selection") {
      testAutomaticHardwareKitSelection();
      return 0;
    }
    testFilledMarkerDoesNotLeakBrushState();
    testHighVisibilityGazeMarkerIsRedAndPreservesPainterState();
    testOrganicGazeTrailUsesReferenceAdaptiveFilterAndWindow();
    testOrganicHeatmapKeepsCurrentCenterDeepest();
    testOrganicHeatmapWorstCaseFitsFrameBudget();
    testMappedHighVisibilityGazeMarkerStaysInsideCenterCroppedViewport();
    testNearEyeOverlayMapsSourceCenterToPreviewCenter();
    testNearEyePupilOverlayPenCompensatesForDownscale();
    testCompletedNearEyeFrameRemainsRenderableAfterNewCaptureArrives();
    testNearEyeOverlayVisibilityFollowsDisplaySettings();
    testNearEyeOverlayClipConfinesDrawingToPreview();
    testNearEyeDetectionStatusReportsOnlyDetectionAndModelState();
    testNearEyeGenerationGateRejectsPreResetWork();
    testNearEyeGenerationGateOrdersResetAfterInFlightUpdate();
    testLiteOperationAcceptsDirectMlOrCpuForEveryEnabledEyeChannel();
    testCalibrationGazeQualityIgnoresModelConfidence();
    testRealtimeGazeQualityDoesNotRequireCalibrationStability();
    testNearEyeRoiStabilityUsesPointZeroTwoMaximumChange();
    testNearEyeRoiStabilityDoesNotRequireValidPupilEllipse();
    testNearEyeStabilityHistorySuppliesFourteenPriorFrames();
    testCameraReconnectPolicyTargetsOnlyMissingStreams();
    testCameraSelectionTargetsExactPhysicalDevice();
    testBinocularAutomaticSelectionUsesDistinctMatchIndices();
    testAutomaticCameraSelectionReportsMatchedPhysicalDevice();
    testAutomaticHardwareKitSelection();
    testCameraStreamProfilePolicy();
    testConnectionBannerIdentifiesMissingCameras();
    testCameraOperationsRequireBothLiveStreams();
    testRecordingSequenceResetInvalidatesReconnectSpanningSessions();
  } catch (const std::exception &ex) {
    qWarning("et_qt_overlay_tests failed: %s", ex.what());
    return 1;
  }
  return 0;
}
