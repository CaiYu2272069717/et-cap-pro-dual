#include "recording_playback_window.h"

#include "eye_frame_transform.h"
#include "et_qt_overlay.h"
#include "organic_gaze_overlay.h"
#include "recording_playback_data.h"
#include "window_chrome.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QElapsedTimer>
#include <QtCore/QEvent>
#include <QtCore/QLineF>
#include <QtCore/QTimer>
#include <QtGui/QCloseEvent>
#include <QtGui/QKeyEvent>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPaintEvent>
#include <QtGui/QShowEvent>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <future>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace {

constexpr qreal kDesignWidth = 1152.0;
constexpr qreal kEmbeddedDesignWidth = 1088.0;
constexpr qreal kDesignHeight = 700.0;
const QRectF kSceneDesignRect(0.0, 0.0, 1152.0, 656.0);
const QRectF kEmbeddedSceneDesignRect(0.0, 0.0, 1088.0, 656.0);
const QRectF kEyeDesignRect(0.0, 0.0, 216.0, 162.0);
const QRectF kRightEyeDesignRect(217.0, 0.0, 216.0, 162.0);
const QRectF kPlayPauseButtonDesignRect(24.0, 662.0, 32.0, 32.0);
const QRectF kProgressHitDesignRect(70.0, 656.0, 1058.0, 44.0);
const QRectF kEmbeddedProgressHitDesignRect(70.0, 656.0, 994.0, 44.0);
const QLineF kProgressTrackDesign(QPointF(82.0, 678.0), QPointF(1128.0, 678.0));
const QLineF kEmbeddedProgressTrackDesign(QPointF(82.0, 678.0),
                                           QPointF(1064.0, 678.0));

struct PlaybackLayout {
  QRectF canvas;
  QRectF scene;
  QRectF eye;
  QRectF rightEye;
  QRectF playPauseButton;
  QRectF progressHit;
  QRectF progressStrip;
  QLineF progressTrack;
  qreal scale = 1.0;
};

qreal clampUnit(qreal value) {
  return std::clamp(value, 0.0, 1.0);
}

PlaybackLayout playbackLayout(const QSize size, bool embedded) {
  const qreal designWidth = embedded ? kEmbeddedDesignWidth : kDesignWidth;
  const QRectF &sceneDesignRect =
      embedded ? kEmbeddedSceneDesignRect : kSceneDesignRect;
  const QRectF &progressHitDesignRect =
      embedded ? kEmbeddedProgressHitDesignRect : kProgressHitDesignRect;
  const QLineF &progressTrackDesign =
      embedded ? kEmbeddedProgressTrackDesign : kProgressTrackDesign;
  const QRectF progressStripDesignRect(0.0, 656.0, designWidth, 44.0);
  const qreal availableWidth = std::max(1, size.width());
  const qreal availableHeight = std::max(1, size.height());
  const qreal scale =
      std::min(availableWidth / designWidth, availableHeight / kDesignHeight);
  const QSizeF canvasSize(designWidth * scale, kDesignHeight * scale);
  const QPointF origin((availableWidth - canvasSize.width()) * 0.5,
                       (availableHeight - canvasSize.height()) * 0.5);
  const auto scalePoint = [origin, scale](const QPointF &point) {
    return origin + point * scale;
  };
  const auto scaleRect = [origin, scale](const QRectF &rect) {
    return QRectF(origin + rect.topLeft() * scale, rect.size() * scale);
  };

  PlaybackLayout result;
  result.canvas = QRectF(origin, canvasSize);
  result.scene = scaleRect(sceneDesignRect);
  result.eye = scaleRect(kEyeDesignRect);
  result.rightEye = scaleRect(kRightEyeDesignRect);
  result.playPauseButton = scaleRect(kPlayPauseButtonDesignRect);
  result.progressHit = scaleRect(progressHitDesignRect);
  result.progressStrip = scaleRect(progressStripDesignRect);
  result.progressTrack = QLineF(scalePoint(progressTrackDesign.p1()),
                                scalePoint(progressTrackDesign.p2()));
  result.scale = scale;
  return result;
}

QRectF fitImageRect(const QRectF &target, const QImage &image) {
  if (target.isEmpty() || image.isNull() || image.width() <= 0 || image.height() <= 0) {
    return {};
  }
  const qreal scale = std::min(target.width() / image.width(), target.height() / image.height());
  const QSizeF scaled(image.width() * scale, image.height() * scale);
  return QRectF(target.center() - QPointF(scaled.width() * 0.5, scaled.height() * 0.5), scaled);
}

QRectF drawCenterCroppedImage(QPainter &painter, const QRectF &target, const QImage &image) {
  if (target.isEmpty() || image.isNull() || image.width() <= 0 || image.height() <= 0) {
    return {};
  }
  const qreal scale = std::max(target.width() / image.width(), target.height() / image.height());
  const QSizeF scaled(image.width() * scale, image.height() * scale);
  const QRectF sourceRect(target.center() - QPointF(scaled.width() * 0.5, scaled.height() * 0.5), scaled);
  painter.save();
  painter.setClipRect(target, Qt::IntersectClip);
  painter.drawImage(sourceRect, image);
  painter.restore();
  return sourceRect;
}

std::filesystem::path findRuntimeAsset(const std::string &fileName) {
  const std::filesystem::path appDirectory =
      QCoreApplication::applicationDirPath().toStdWString();
  const std::vector<std::filesystem::path> candidates{
      std::filesystem::current_path() / fileName,
      appDirectory / fileName,
      appDirectory.parent_path() / fileName,
      appDirectory.parent_path().parent_path() / fileName,
  };
  for (const std::filesystem::path &candidate : candidates) {
    std::error_code error;
    if (std::filesystem::exists(candidate, error)) {
      return candidate;
    }
  }
  return {};
}

} // namespace

namespace etcap {

class RecordingPlaybackWindow::Impl final {
public:
  struct OpenResult {
    std::unique_ptr<RecordingPlaybackData> data;
    PlaybackFrame initialFrame;
    QString error;
  };

  struct FrameResult {
    std::shared_ptr<RecordingPlaybackData> source;
    PlaybackFrame frame;
    QString error;
    std::uint64_t generation = 0;
    double requestedTimeSeconds = 0.0;
  };

  struct FrameRequest {
    std::shared_ptr<RecordingPlaybackData> source;
    std::uint64_t generation = 0;
    double requestedTimeSeconds = 0.0;
  };

  Impl() {
    const std::filesystem::path calibration =
        findRuntimeAsset("config/eye_fisheye_calibration.yaml");
    EyeFisheyeProfile profile;
    if (loadEyeFisheyeProfile(calibration, EyeCameraRole::Left, &profile)) {
      liteEyeTransformConfigured = liteEyeTransform.configure(profile);
      liteEye120TransformConfigured = liteEye120Transform.configure(
          centerCroppedEyeFisheyeProfile(profile, cv::Size(320, 240)));
    }
    EyeFisheyeProfile rightProfile;
    if (loadEyeFisheyeProfile(calibration, EyeCameraRole::Right, &rightProfile)) {
      rightLiteEyeTransformConfigured = rightLiteEyeTransform.configure(rightProfile);
      rightLiteEye120TransformConfigured = rightLiteEye120Transform.configure(
          centerCroppedEyeFisheyeProfile(rightProfile, cv::Size(320, 240)));
    }
    frameWorker = std::thread(&Impl::runFrameWorker, this);
  }

  ~Impl() {
    {
      std::lock_guard lock(frameMutex);
      stopFrameWorker = true;
      pendingFrameRequest.reset();
      completedFrameResult.reset();
    }
    frameWorkAvailable.notify_one();
    if (frameWorker.joinable()) {
      frameWorker.join();
    }
  }

  std::shared_ptr<RecordingPlaybackData> data;
  PlaybackFrame frame;
  OrganicGazeTrail gazeTrail;
  OrganicGazeHeatmapCache gazeHeatmapCache;
  QColor gazeColor = defaultOrganicGazeColor();
  QTimer timer;
  QElapsedTimer elapsed;
  struct DisplayEyeCache {
    std::uint32_t sequence = 0;
    int rotationDegrees = -1;
    QImage image;
    bool valid = false;
  };
  DisplayEyeCache leftEyeDisplayCache;
  DisplayEyeCache rightEyeDisplayCache;
  EyeFrameTransform liteEyeTransform;
  bool liteEyeTransformConfigured = false;
  EyeFrameTransform liteEye120Transform;
  bool liteEye120TransformConfigured = false;
  EyeFrameTransform rightLiteEyeTransform;
  bool rightLiteEyeTransformConfigured = false;
  EyeFrameTransform rightLiteEye120Transform;
  bool rightLiteEye120TransformConfigured = false;
  double currentTimeSeconds = 0.0;
  bool playing = false;
  bool seeking = false;
  bool darkWindowChromeApplied = false;
  bool embedded = false;
  std::function<void()> exitRequestedHandler;
  QTimer framePollTimer;
  mutable std::mutex frameMutex;
  std::condition_variable frameWorkAvailable;
  std::optional<FrameRequest> pendingFrameRequest;
  std::optional<FrameResult> completedFrameResult;
  bool frameWorkerBusy = false;
  bool stopFrameWorker = false;
  std::thread frameWorker;
  std::uint64_t frameGeneration = 0;
  double latestRequestedFrameTimeSeconds = 0.0;
  QTimer openPollTimer;
  std::future<OpenResult> openFuture;
  OpenCompletion openCompletion;
  std::uint64_t openGeneration = 0;
  std::uint64_t activeOpenGeneration = 0;

  [[nodiscard]] static OpenResult loadRecording(const std::filesystem::path &path) {
    OpenResult result;
    auto candidate = std::make_unique<RecordingPlaybackData>();
    if (!candidate->open(path, &result.error)) {
      return result;
    }
    result.initialFrame = candidate->frameAt(0.0, &result.error);
    if (!result.error.isEmpty()) {
      return result;
    }
    result.data = std::move(candidate);
    return result;
  }

  [[nodiscard]] static FrameResult loadFrame(FrameRequest request) {
    FrameResult result;
    result.source = std::move(request.source);
    result.generation = request.generation;
    result.requestedTimeSeconds = request.requestedTimeSeconds;
    if (result.source == nullptr || !result.source->isOpen()) {
      result.error = QStringLiteral("No XDC recording is open");
      return result;
    }
    result.frame = result.source->frameAt(result.requestedTimeSeconds, &result.error);
    return result;
  }

  void runFrameWorker() {
    for (;;) {
      FrameRequest request;
      {
        std::unique_lock lock(frameMutex);
        frameWorkAvailable.wait(lock, [this] {
          return stopFrameWorker || pendingFrameRequest.has_value();
        });
        if (stopFrameWorker) {
          return;
        }
        request = std::move(*pendingFrameRequest);
        pendingFrameRequest.reset();
        frameWorkerBusy = true;
      }

      FrameResult result;
      result.source = request.source;
      result.generation = request.generation;
      result.requestedTimeSeconds = request.requestedTimeSeconds;
      try {
        result = loadFrame(std::move(request));
      } catch (const std::exception &exception) {
        result.error = QString::fromUtf8(exception.what());
      } catch (...) {
        result.error = QStringLiteral("Failed to decode XDC playback frame");
      }

      {
        std::lock_guard lock(frameMutex);
        frameWorkerBusy = false;
        if (!stopFrameWorker) {
          completedFrameResult = std::move(result);
        }
      }
    }
  }

  void discardQueuedFrameWork() {
    std::lock_guard lock(frameMutex);
    pendingFrameRequest.reset();
    completedFrameResult.reset();
  }

  [[nodiscard]] bool hasFrameWork() const {
    std::lock_guard lock(frameMutex);
    return frameWorkerBusy || pendingFrameRequest.has_value() || completedFrameResult.has_value();
  }

  [[nodiscard]] std::optional<FrameResult> takeCompletedFrame() {
    std::lock_guard lock(frameMutex);
    if (!completedFrameResult.has_value()) {
      return std::nullopt;
    }
    std::optional<FrameResult> result = std::move(completedFrameResult);
    completedFrameResult.reset();
    return result;
  }

  void installRecording(OpenResult &&result) {
    ++frameGeneration;
    stopPlayback();
    discardQueuedFrameWork();
    data = std::shared_ptr<RecordingPlaybackData>(std::move(result.data));
    frame = std::move(result.initialFrame);
    currentTimeSeconds = 0.0;
    latestRequestedFrameTimeSeconds = 0.0;
    seeking = false;
    leftEyeDisplayCache = DisplayEyeCache{};
    rightEyeDisplayCache = DisplayEyeCache{};
    gazeTrail.clear();
    gazeHeatmapCache.clear();
    updateGazeTrailForCurrentFrame(0.0);
  }

  void updateGazeTrailForCurrentFrame(double timeSeconds) {
    if (!frame.scene.valid || frame.scene.image.isNull() ||
        !std::isfinite(timeSeconds) || timeSeconds < 0.0) {
      gazeTrail.clear();
      gazeHeatmapCache.clear();
      return;
    }
    const std::int64_t timeMs =
        static_cast<std::int64_t>(std::llround(timeSeconds * 1000.0));
    if (!frame.tracking.mappedGazeValid) {
      gazeTrail.advanceMissingGaze(timeMs);
      if (gazeTrail.empty()) {
        gazeHeatmapCache.clear();
      }
      return;
    }
    (void)gazeTrail.update(
        frame.tracking.mappedGazePoint,
        timeMs,
        frame.scene.image.size());
  }

  [[nodiscard]] bool hasOpenRecording() const {
    return data != nullptr && data->isOpen();
  }

  [[nodiscard]] double recordingDuration() const {
    return hasOpenRecording() ? std::max(0.0, data->durationSeconds()) : 0.0;
  }

  void requestLatestFrame() {
    if (!hasOpenRecording()) {
      return;
    }
    FrameRequest request;
    request.source = data;
    request.generation = frameGeneration;
    request.requestedTimeSeconds = currentTimeSeconds;
    latestRequestedFrameTimeSeconds = request.requestedTimeSeconds;
    {
      std::lock_guard lock(frameMutex);
      if (stopFrameWorker) {
        return;
      }
      pendingFrameRequest = std::move(request);
    }
    frameWorkAvailable.notify_one();
    framePollTimer.start();
  }

  [[nodiscard]] bool installCompletedFrame() {
    std::optional<FrameResult> completed = takeCompletedFrame();
    if (!completed.has_value()) {
      if (!hasFrameWork()) {
        framePollTimer.stop();
      }
      return false;
    }
    FrameResult result = std::move(*completed);

    const bool currentRequest = result.generation == frameGeneration && result.source == data &&
                                hasOpenRecording() &&
                                std::abs(result.requestedTimeSeconds - latestRequestedFrameTimeSeconds) <=
                                    0.000001;
    if (!currentRequest) {
      if (hasOpenRecording() &&
          std::abs(currentTimeSeconds - result.requestedTimeSeconds) > 0.000001) {
        requestLatestFrame();
      }
      return false;
    }
    if (!result.error.isEmpty()) {
      stopPlayback();
      return false;
    }

    frame = std::move(result.frame);
    updateGazeTrailForCurrentFrame(result.requestedTimeSeconds);
    if (hasOpenRecording() &&
        std::abs(currentTimeSeconds - result.requestedTimeSeconds) > 0.000001) {
      requestLatestFrame();
    }
    if (!hasFrameWork()) {
      framePollTimer.stop();
    }
    return true;
  }

  void stopPlayback() {
    playing = false;
    timer.stop();
    elapsed.invalidate();
  }

  void seekTo(double seconds) {
    currentTimeSeconds = std::clamp(seconds, 0.0, recordingDuration());
    gazeTrail.clear();
    gazeHeatmapCache.clear();
    ++frameGeneration;
    latestRequestedFrameTimeSeconds = currentTimeSeconds;
    requestLatestFrame();
    if (playing) {
      elapsed.restart();
    }
  }

  void advancePlayback(std::int64_t elapsedMilliseconds) {
    if (!playing || !hasOpenRecording() || elapsedMilliseconds <= 0) {
      return;
    }
    const double duration = recordingDuration();
    currentTimeSeconds = std::min(duration, currentTimeSeconds + elapsedMilliseconds / 1000.0);
    requestLatestFrame();
    if (currentTimeSeconds >= duration) {
      stopPlayback();
    }
  }

  [[nodiscard]] const QImage *prepareDisplayEyeImage(
      const PlaybackVideoFrame &videoFrame,
      const PlaybackTrackingSample &tracking,
      bool isRightEye,
      DisplayEyeCache *cache) {
    const int rotationDegrees = tracking.nearEyeInputRotationDegrees;
    const bool wantRotate180 = rotationDegrees == 180;
    const QString session = data != nullptr ? data->sessionName() : QString();
    const bool isProSession = session.startsWith(QStringLiteral("pro-"), Qt::CaseInsensitive);
    const bool isLiteSession = session.startsWith(QStringLiteral("lite-"), Qt::CaseInsensitive);

    const EyeFrameTransform *fisheyeTransform = nullptr;
    if (!isProSession) {
      if (videoFrame.image.size() == QSize(640, 480)) {
        const bool defaultLiteRotationMatches = wantRotate180 == !isRightEye;
        if (isLiteSession || defaultLiteRotationMatches) {
          if (isRightEye && rightLiteEyeTransformConfigured) {
            fisheyeTransform = &rightLiteEyeTransform;
          } else if (!isRightEye && liteEyeTransformConfigured) {
            fisheyeTransform = &liteEyeTransform;
          }
        }
      } else if (isLiteSession && videoFrame.image.size() == QSize(320, 240)) {
        if (isRightEye && rightLiteEye120TransformConfigured) {
          fisheyeTransform = &rightLiteEye120Transform;
        } else if (!isRightEye && liteEye120TransformConfigured) {
          fisheyeTransform = &liteEye120Transform;
        }
      }
    }

    if (fisheyeTransform == nullptr && !wantRotate180) {
      return &videoFrame.image;
    }

    if (!cache->valid || cache->sequence != videoFrame.sequence ||
        cache->rotationDegrees != rotationDegrees) {
      QImage processed;
      if (fisheyeTransform != nullptr) {
        processed = fisheyeTransform->apply(videoFrame.image);
        if (!processed.isNull() && fisheyeTransform->profile().rotate180 != wantRotate180) {
          processed = processed.mirrored(true, true);
        }
      } else {
        processed = videoFrame.image.mirrored(true, true);
      }
      cache->image = std::move(processed);
      cache->sequence = videoFrame.sequence;
      cache->rotationDegrees = rotationDegrees;
      cache->valid = !cache->image.isNull();
    }
    return cache->valid ? &cache->image : &videoFrame.image;
  }

  void togglePlayback() {
    if (!hasOpenRecording() || recordingDuration() <= 0.0) {
      return;
    }
    if (playing) {
      stopPlayback();
      return;
    }
    if (currentTimeSeconds >= recordingDuration()) {
      seekTo(0.0);
    }
    playing = true;
    elapsed.restart();
    timer.start();
  }
};

namespace {

void drawNearEyeOverlays(QPainter &painter, const PlaybackTrackingSample &tracking,
                         const QRectF &sourceRect, const QRectF &imageRect) {
  if (!tracking.valid || !nearEyeOverlayGeometryValid(sourceRect, imageRect)) {
    return;
  }
  if (tracking.pupilDetected) {
    const QColor pupilColor(kNearEyePupilOverlayColorHex);
    const QRect &roi = tracking.pupilRoi;
    if (roi.width() > 0 && roi.height() > 0) {
      const QPointF topLeft = mapNearEyeSourcePoint(sourceRect, imageRect, roi.topLeft());
      const QPointF bottomRight = mapNearEyeSourcePoint(sourceRect, imageRect, roi.bottomRight());
      painter.save();
      painter.setPen(QPen(pupilColor, kNearEyePupilRoiPenWidth));
      painter.setBrush(Qt::NoBrush);
      painter.drawRect(QRectF(topLeft, bottomRight).normalized());
      painter.restore();
    }
    drawNearEyeSourceEllipse(painter, sourceRect, imageRect, tracking.pupilValid,
                             tracking.pupilEllipse.cxPx, tracking.pupilEllipse.cyPx,
                             tracking.pupilEllipse.majorRadiusPx, tracking.pupilEllipse.minorRadiusPx,
                             tracking.pupilEllipse.thetaRadians,
                             nearEyePupilOverlayPen(pupilColor, sourceRect, imageRect));
  }

  if (!tracking.eyeModelValid) {
    return;
  }
  painter.save();
  clipNearEyeOverlayToPreview(painter, imageRect);
  drawNearEyeSourceEllipse(painter, sourceRect, imageRect, tracking.projectedSphere.valid,
                           tracking.projectedSphere.cxPx, tracking.projectedSphere.cyPx,
                           tracking.projectedSphere.majorRadiusPx,
                           tracking.projectedSphere.minorRadiusPx,
                           tracking.projectedSphere.thetaRadians, QPen(QColor("#18c7ff"), 1.5));
  drawNearEyeSourceEllipse(painter, sourceRect, imageRect, tracking.projectedEllipse.valid,
                           tracking.projectedEllipse.cxPx, tracking.projectedEllipse.cyPx,
                           tracking.projectedEllipse.majorRadiusPx,
                           tracking.projectedEllipse.minorRadiusPx,
                           tracking.projectedEllipse.thetaRadians, QPen(QColor("#ffcc44"), 1.5));

  if (tracking.projectedSphere.valid) {
    const QPointF center = mapNearEyeSourcePoint(
        sourceRect, imageRect, QPointF(tracking.projectedSphere.cxPx, tracking.projectedSphere.cyPx));
    drawFilledMarkerPreservingPainterState(painter, center, 2.5, QColor("#101010"),
                                           QColor("#18c7ff"), 2);
  }

  painter.restore();
}

} // namespace

RecordingPlaybackWindow::RecordingPlaybackWindow(QWidget *parent,
                                                 bool embedded)
    : QWidget(parent), impl_(std::make_unique<Impl>()) {
  impl_->embedded = embedded;
  if (embedded) {
    setWindowFlags(Qt::Widget);
  } else {
    setWindowFlags(Qt::Window);
    setWindowModality(Qt::NonModal);
    setAttribute(Qt::WA_DeleteOnClose, false);
  }
  setFocusPolicy(Qt::StrongFocus);
  setMouseTracking(true);
  setWindowTitle(QStringLiteral("XDCLAB Eye Tracking"));
  if (!embedded) {
    resize(900, 547);
  }

  impl_->timer.setInterval(16);
  impl_->timer.setTimerType(Qt::PreciseTimer);
  connect(&impl_->timer, &QTimer::timeout, this, [this] {
    if (!isVisible() || !impl_->playing || !impl_->elapsed.isValid()) {
      return;
    }
    const std::int64_t elapsedMilliseconds = impl_->elapsed.restart();
    impl_->advancePlayback(elapsedMilliseconds);
    update();
  });

  impl_->framePollTimer.setInterval(5);
  connect(&impl_->framePollTimer, &QTimer::timeout, this, [this] {
    if (impl_->installCompletedFrame()) {
      update();
    }
  });

  impl_->openPollTimer.setInterval(15);
  connect(&impl_->openPollTimer, &QTimer::timeout, this, [this] {
    using namespace std::chrono_literals;
    if (!impl_->openFuture.valid() || impl_->openFuture.wait_for(0ms) != std::future_status::ready) {
      return;
    }

    const std::uint64_t completedGeneration = impl_->activeOpenGeneration;
    Impl::OpenResult result;
    try {
      result = impl_->openFuture.get();
    } catch (const std::exception &exception) {
      result.error = QString::fromUtf8(exception.what());
    } catch (...) {
      result.error = QStringLiteral("打开 XDC 录像时发生未知错误");
    }
    impl_->openPollTimer.stop();
    OpenCompletion completion = std::move(impl_->openCompletion);

    if (completedGeneration != impl_->openGeneration) {
      return;
    }
    const bool ok = result.data != nullptr;
    if (ok) {
      impl_->installRecording(std::move(result));
      update();
    }
    if (completion) {
      completion(ok, result.error);
    }
  });
}

RecordingPlaybackWindow::~RecordingPlaybackWindow() = default;

bool RecordingPlaybackWindow::openRecording(const std::filesystem::path &path, QString *error) {
  if (impl_->openFuture.valid()) {
    if (error != nullptr) {
      *error = QStringLiteral("正在打开另一个 XDC 录像");
    }
    return false;
  }
  Impl::OpenResult result = Impl::loadRecording(path);
  if (result.data == nullptr) {
    if (error != nullptr) {
      *error = result.error;
    }
    return false;
  }
  impl_->installRecording(std::move(result));
  update();
  return true;
}

bool RecordingPlaybackWindow::openRecordingAsync(const std::filesystem::path &path,
                                                  OpenCompletion completion) {
  if (impl_->openFuture.valid()) {
    return false;
  }

  impl_->activeOpenGeneration = ++impl_->openGeneration;
  impl_->openCompletion = std::move(completion);
  try {
    impl_->openFuture = std::async(std::launch::async, [path] {
      return Impl::loadRecording(path);
    });
  } catch (const std::exception &exception) {
    const QString error = QString::fromUtf8(exception.what());
    OpenCompletion failedCompletion = std::move(impl_->openCompletion);
    if (failedCompletion) {
      failedCompletion(false, error);
    }
    return false;
  }

  impl_->openPollTimer.start();
  return true;
}

void RecordingPlaybackWindow::setExitRequestedHandler(
    std::function<void()> handler) {
  impl_->exitRequestedHandler = std::move(handler);
}

void RecordingPlaybackWindow::setGazeColor(const QColor &color) {
  const QColor resolved = color.isValid() ? color : defaultOrganicGazeColor();
  if (impl_->gazeColor == resolved) {
    return;
  }
  impl_->gazeColor = resolved;
  impl_->gazeHeatmapCache.clear();
  update();
}

void RecordingPlaybackWindow::pause() {
  impl_->stopPlayback();
  update();
}

void RecordingPlaybackWindow::cancelPendingOpen() {
  ++impl_->openGeneration;
  impl_->openCompletion = {};
}

bool RecordingPlaybackWindow::embeddedForTest() const noexcept {
  return impl_->embedded;
}

double RecordingPlaybackWindow::currentTimeForTest() const noexcept {
  return impl_->currentTimeSeconds;
}

bool RecordingPlaybackWindow::isPlayingForTest() const noexcept {
  return impl_->playing;
}

QRectF RecordingPlaybackWindow::sceneRectForTest() const {
  return playbackLayout(size(), impl_->embedded).scene;
}

QRectF RecordingPlaybackWindow::eyeRectForTest() const {
  return playbackLayout(size(), impl_->embedded).eye;
}

QRectF RecordingPlaybackWindow::rightEyeRectForTest() const {
  return playbackLayout(size(), impl_->embedded).rightEye;
}

QRectF RecordingPlaybackWindow::progressRectForTest() const {
  return playbackLayout(size(), impl_->embedded).progressHit;
}

QRectF RecordingPlaybackWindow::progressStripRectForTest() const {
  return playbackLayout(size(), impl_->embedded).progressStrip;
}

QRectF RecordingPlaybackWindow::playPauseButtonRectForTest() const {
  return playbackLayout(size(), impl_->embedded).playPauseButton;
}

QString RecordingPlaybackWindow::playPauseIconNameForTest() const {
  return impl_->playing ? QStringLiteral("pause") : QStringLiteral("play");
}

bool RecordingPlaybackWindow::darkWindowChromeAppliedForTest() const noexcept {
  return impl_->darkWindowChromeApplied;
}

bool RecordingPlaybackWindow::frameLoadInFlightForTest() const noexcept {
  return impl_->hasFrameWork();
}

std::uint32_t RecordingPlaybackWindow::sceneSequenceForTest() const noexcept {
  return impl_->frame.scene.valid ? impl_->frame.scene.sequence : 0U;
}

void RecordingPlaybackWindow::advancePlaybackForTest(std::int64_t elapsedMilliseconds) {
  impl_->advancePlayback(elapsedMilliseconds);
  update();
}

void RecordingPlaybackWindow::changeEvent(QEvent *event) {
  QWidget::changeEvent(event);
  if (!impl_->embedded &&
      event->type() == QEvent::WindowStateChange) {
    applyDarkRedWindowChrome(this);
    impl_->darkWindowChromeApplied = true;
  }
}

void RecordingPlaybackWindow::paintEvent(QPaintEvent *event) {
  Q_UNUSED(event);
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.fillRect(rect(), QColor("#101011"));

  const PlaybackLayout layout = playbackLayout(size(), impl_->embedded);
  painter.fillRect(layout.scene, QColor("#050506"));
  if (impl_->frame.scene.valid && !impl_->frame.scene.image.isNull()) {
    const QRectF sceneImageRect = drawCenterCroppedImage(painter, layout.scene, impl_->frame.scene.image);
    if (!impl_->gazeTrail.empty()) {
      const std::int64_t currentMs =
          static_cast<std::int64_t>(std::llround(impl_->currentTimeSeconds * 1000.0));
      const qreal fadeOpacity = impl_->gazeTrail.displayOpacityAt(currentMs);
      if (fadeOpacity > 0.0) {
        drawMappedOrganicGazeHeatmap(
            painter, sceneImageRect, layout.scene,
            impl_->frame.scene.image.size(),
            impl_->gazeTrail.sourcePoints(),
            impl_->gazeTrail.generation(),
            &impl_->gazeHeatmapCache,
            impl_->gazeTrail.currentRawPoint(),
            fadeOpacity, impl_->gazeColor,
            impl_->gazeTrail.sampleFreshness(currentMs));
      }
    }
  }

  painter.fillRect(layout.eye, QColor("#050506"));
  if (impl_->frame.eye.valid && !impl_->frame.eye.image.isNull()) {
    const QImage *displayEyeImage = impl_->prepareDisplayEyeImage(
        impl_->frame.eye, impl_->frame.tracking, false, &impl_->leftEyeDisplayCache);
    const QRectF eyeImageRect = fitImageRect(layout.eye, *displayEyeImage);
    const QRectF sourceRect(0.0, 0.0, displayEyeImage->width(), displayEyeImage->height());
    painter.save();
    painter.setClipRect(layout.eye, Qt::IntersectClip);
    painter.drawImage(eyeImageRect, *displayEyeImage);
    drawNearEyeOverlays(painter, impl_->frame.tracking, sourceRect, eyeImageRect);
    painter.restore();
  }

  if (impl_->frame.rightEye.valid && !impl_->frame.rightEye.image.isNull()) {
    painter.fillRect(layout.rightEye, QColor("#050506"));
    const QImage *displayRightEyeImage = impl_->prepareDisplayEyeImage(
        impl_->frame.rightEye, impl_->frame.rightTracking, true, &impl_->rightEyeDisplayCache);
    const QRectF rightEyeImageRect = fitImageRect(layout.rightEye, *displayRightEyeImage);
    const QRectF rightSourceRect(0.0, 0.0, displayRightEyeImage->width(),
                                 displayRightEyeImage->height());
    painter.save();
    painter.setClipRect(layout.rightEye, Qt::IntersectClip);
    painter.drawImage(rightEyeImageRect, *displayRightEyeImage);
    drawNearEyeOverlays(painter, impl_->frame.rightTracking,
                        rightSourceRect, rightEyeImageRect);
    painter.restore();

    painter.save();
    painter.setPen(QColor(245, 245, 246, 190));
    QFont labelFont = painter.font();
    labelFont.setPixelSize(std::max(8, qRound(9.0 * layout.scale)));
    labelFont.setWeight(QFont::DemiBold);
    painter.setFont(labelFont);
    const qreal labelInset = 8.0 * layout.scale;
    const qreal labelHeight = 18.0 * layout.scale;
    painter.drawText(QRectF(layout.eye.left() + labelInset, layout.eye.top() + labelInset,
                            layout.eye.width() * 0.3, labelHeight),
                     Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("LEFT"));
    painter.drawText(QRectF(layout.rightEye.left() + labelInset,
                            layout.rightEye.top() + labelInset,
                            layout.rightEye.width() * 0.35, labelHeight),
                     Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("RIGHT"));
    painter.restore();
  }

  painter.fillRect(layout.progressStrip, QColor("#1b1b1d"));
  const bool playbackAvailable = impl_->hasOpenRecording() && impl_->recordingDuration() > 0.0;
  painter.setPen(QPen(impl_->playing ? QColor("#ee2631") : QColor("#555559"), 1.25));
  painter.setBrush(impl_->playing ? QColor("#ee2631") : QColor("#29292c"));
  painter.drawRect(layout.playPauseButton);
  painter.setPen(Qt::NoPen);
  painter.setBrush(playbackAvailable ? QColor("#f5f5f5") : QColor("#858589"));
  const QPointF buttonCenter = layout.playPauseButton.center();
  const qreal iconHeight = layout.playPauseButton.height() * 0.42;
  if (impl_->playing) {
    const qreal barWidth = std::max<qreal>(2.0, layout.playPauseButton.width() * 0.10);
    const qreal gap = layout.playPauseButton.width() * 0.10;
    const QRectF leftBar(buttonCenter.x() - gap - barWidth,
                         buttonCenter.y() - iconHeight * 0.5, barWidth, iconHeight);
    const QRectF rightBar(buttonCenter.x() + gap,
                          buttonCenter.y() - iconHeight * 0.5, barWidth, iconHeight);
    painter.drawRect(leftBar);
    painter.drawRect(rightBar);
  } else {
    const qreal halfHeight = iconHeight * 0.5;
    const qreal halfWidth = layout.playPauseButton.width() * 0.16;
    QPainterPath playIcon;
    playIcon.moveTo(buttonCenter.x() - halfWidth * 0.65, buttonCenter.y() - halfHeight);
    playIcon.lineTo(buttonCenter.x() - halfWidth * 0.65, buttonCenter.y() + halfHeight);
    playIcon.lineTo(buttonCenter.x() + halfWidth * 1.15, buttonCenter.y());
    playIcon.closeSubpath();
    painter.drawPath(playIcon);
  }

  const double duration = impl_->recordingDuration();
  const qreal ratio = duration > 0.0 ? clampUnit(impl_->currentTimeSeconds / duration) : 0.0;
  painter.setPen(QPen(QColor("#6e6e70"), 4.0, Qt::SolidLine, Qt::RoundCap));
  painter.drawLine(layout.progressTrack);
  const QPointF thumb(layout.progressTrack.p1() +
                      (layout.progressTrack.p2() - layout.progressTrack.p1()) * ratio);
  painter.setPen(QPen(QColor("#ee2631"), 4.0, Qt::SolidLine, Qt::RoundCap));
  painter.drawLine(layout.progressTrack.p1(), thumb);
  painter.setPen(Qt::NoPen);
  painter.setBrush(QColor("#ee2631"));
  painter.drawEllipse(thumb, 5.0, 5.0);
}

void RecordingPlaybackWindow::mousePressEvent(QMouseEvent *event) {
  const PlaybackLayout layout = playbackLayout(size(), impl_->embedded);
  if (event->button() == Qt::LeftButton && layout.playPauseButton.contains(event->position())) {
    impl_->togglePlayback();
    setFocus(Qt::MouseFocusReason);
    update();
    event->accept();
    return;
  }
  if (event->button() == Qt::LeftButton && layout.progressHit.contains(event->position())) {
    impl_->seeking = true;
    const qreal trackWidth = layout.progressTrack.dx();
    if (trackWidth > 0.0) {
      impl_->seekTo(impl_->recordingDuration() *
                    clampUnit((event->position().x() - layout.progressTrack.x1()) / trackWidth));
    }
    setFocus(Qt::MouseFocusReason);
    update();
    event->accept();
    return;
  }
  if (event->button() == Qt::LeftButton && layout.scene.contains(event->position())) {
    impl_->togglePlayback();
    setFocus(Qt::MouseFocusReason);
    update();
    event->accept();
    return;
  }
  QWidget::mousePressEvent(event);
}

void RecordingPlaybackWindow::mouseMoveEvent(QMouseEvent *event) {
  if (impl_->seeking) {
    const PlaybackLayout layout = playbackLayout(size(), impl_->embedded);
    const qreal trackWidth = layout.progressTrack.dx();
    if (trackWidth > 0.0) {
      impl_->seekTo(impl_->recordingDuration() *
                    clampUnit((event->position().x() - layout.progressTrack.x1()) / trackWidth));
    }
    update();
    event->accept();
    return;
  }
  QWidget::mouseMoveEvent(event);
}

void RecordingPlaybackWindow::mouseReleaseEvent(QMouseEvent *event) {
  if (event->button() == Qt::LeftButton && impl_->seeking) {
    impl_->seeking = false;
    event->accept();
    return;
  }
  QWidget::mouseReleaseEvent(event);
}

void RecordingPlaybackWindow::keyPressEvent(QKeyEvent *event) {
  if (event->key() == Qt::Key_Space) {
    impl_->togglePlayback();
    update();
    event->accept();
    return;
  }
  if (event->key() == Qt::Key_Escape) {
    if (impl_->embedded && impl_->exitRequestedHandler) {
      impl_->exitRequestedHandler();
    } else {
      close();
    }
    event->accept();
    return;
  }
  QWidget::keyPressEvent(event);
}

void RecordingPlaybackWindow::closeEvent(QCloseEvent *event) {
  ++impl_->openGeneration;
  ++impl_->frameGeneration;
  impl_->openCompletion = {};
  impl_->stopPlayback();
  impl_->discardQueuedFrameWork();
  impl_->data.reset();
  impl_->frame = PlaybackFrame{};
  impl_->gazeTrail.clear();
  impl_->gazeHeatmapCache.clear();
  impl_->currentTimeSeconds = 0.0;
  impl_->latestRequestedFrameTimeSeconds = 0.0;
  impl_->seeking = false;
  impl_->leftEyeDisplayCache = Impl::DisplayEyeCache{};
  impl_->rightEyeDisplayCache = Impl::DisplayEyeCache{};
  if (!impl_->hasFrameWork()) {
    impl_->framePollTimer.stop();
  }
  event->accept();
}

void RecordingPlaybackWindow::showEvent(QShowEvent *event) {
  QWidget::showEvent(event);
  if (!impl_->embedded) {
    applyDarkRedWindowChrome(this);
    impl_->darkWindowChromeApplied = true;
  }
  if (impl_->playing) {
    impl_->elapsed.restart();
  }
}

} // namespace etcap
