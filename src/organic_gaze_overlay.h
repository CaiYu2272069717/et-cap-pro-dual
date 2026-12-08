#pragma once

#include <QtCore/QPointF>
#include <QtCore/QRectF>
#include <QtCore/QSize>
#include <QtGui/QColor>
#include <QtGui/QImage>
#include <QtGui/QPainter>

#include <opencv2/core.hpp>
#if __has_include(<opencv2/geometry/2d.hpp>)
#include <opencv2/geometry/2d.hpp>
#endif
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

namespace etcap {

inline constexpr std::int64_t kOrganicGazeTrailDurationMs = 400;
inline constexpr std::int64_t kOrganicGazeTrailResetGapMs = 500;
inline constexpr std::int64_t kOrganicGazeDropoutHoldMs = 180;
inline constexpr std::int64_t kOrganicGazeDropoutFadeEndMs = 360;
inline constexpr std::size_t kOrganicGazeTrailMaximumSamples = 12;
inline constexpr qreal kOrganicGazeJumpThresholdPx = 240.0;
inline constexpr qreal kOrganicGazeMinimumSpacingPx = 5.0;
inline constexpr qreal kOrganicGazeTailRadiusPx = 14.0;
inline constexpr qreal kOrganicGazeHeadRadiusPx = 39.0;
inline constexpr qreal kOrganicGazeEdgeSoftnessPx = 8.5;
inline constexpr qreal kOrganicGazeMaximumAlpha = 0.86;
inline constexpr qreal kOrganicGazeRasterScale = 1.0;

[[nodiscard]] inline QColor defaultOrganicGazeColor() noexcept {
  return QColor(245, 248, 255);
}

struct OrganicGazeTrailSample {
  QPointF sourcePoint;
  std::int64_t timestampMs = 0;
};

class OrganicGazeTrail final {
public:
  [[nodiscard]] bool update(const QPointF &rawPoint,
                            std::int64_t timestampMs,
                            const QSize &sourceSize) {
    if (sourceSize.width() <= 0 || sourceSize.height() <= 0 ||
        timestampMs < 0) {
      clear();
      return false;
    }
    if (!std::isfinite(rawPoint.x()) || !std::isfinite(rawPoint.y()) ||
        rawPoint.x() < 0.0 || rawPoint.x() >= sourceSize.width() ||
        rawPoint.y() < 0.0 || rawPoint.y() >= sourceSize.height()) {
      advanceMissingGaze(timestampMs);
      return false;
    }

    const auto distance = [](const QPointF &a, const QPointF &b) {
      return std::hypot(a.x() - b.x(), a.y() - b.y());
    };

    if (!samples_.empty()) {
      const std::int64_t gapMs = timestampMs - samples_.back().timestampMs;
      if (gapMs < 0 || gapMs > kOrganicGazeTrailResetGapMs ||
          distance(rawPoint, filteredPoint_) > kOrganicGazeJumpThresholdPx) {
        clear();
      }
    }

    if (samples_.empty()) {
      filteredPoint_ = rawPoint;
    } else {
      const qreal movement = distance(rawPoint, filteredPoint_);
      const qreal alpha =
          std::clamp(0.30 + movement / 360.0, 0.30, 0.82);
      filteredPoint_ += (rawPoint - filteredPoint_) * alpha;
    }

    rawPoint_ = rawPoint;
    OrganicGazeTrailSample sample{filteredPoint_, timestampMs};
    if (!samples_.empty() &&
        distance(samples_.back().sourcePoint, filteredPoint_) <
            kOrganicGazeMinimumSpacingPx) {
      samples_.back() = sample;
    } else {
      samples_.push_back(sample);
    }

    const std::int64_t oldestTimestamp =
        timestampMs - kOrganicGazeTrailDurationMs;
    while (!samples_.empty() &&
           samples_.front().timestampMs < oldestTimestamp) {
      samples_.pop_front();
    }
    while (samples_.size() > kOrganicGazeTrailMaximumSamples) {
      samples_.pop_front();
    }
    ++generation_;
    return true;
  }

  void clear() noexcept {
    if (!samples_.empty()) {
      ++generation_;
    }
    samples_.clear();
    filteredPoint_ = {};
    rawPoint_.reset();
  }

  // Called on frames where gaze is momentarily unavailable (e.g., 1-5 frame pupil drop
  // or fast blink). Keeps the trail intact during the grace window so the ring neither
  // flickers nor resets to a plain static circle when valid gaze resumes at point B.
  void advanceMissingGaze(std::int64_t timestampMs) noexcept {
    if (samples_.empty()) {
      return;
    }
    const std::int64_t gapMs = timestampMs - samples_.back().timestampMs;
    if (gapMs < 0 || gapMs > kOrganicGazeTrailResetGapMs) {
      clear();
      return;
    }
    const std::int64_t oldestTimestamp =
        timestampMs - kOrganicGazeTrailDurationMs;
    bool pruned = false;
    while (samples_.size() > 1 &&
           samples_.front().timestampMs < oldestTimestamp) {
      samples_.pop_front();
      pruned = true;
    }
    if (pruned) {
      ++generation_;
    }
  }

  [[nodiscard]] std::int64_t latestTimestampMs() const noexcept {
    return samples_.empty() ? -1 : samples_.back().timestampMs;
  }

  [[nodiscard]] qreal displayOpacityAt(std::int64_t timestampMs) const noexcept {
    if (samples_.empty()) {
      return 0.0;
    }
    const std::int64_t gapMs = timestampMs - samples_.back().timestampMs;
    if (gapMs < 0 || gapMs > kOrganicGazeDropoutFadeEndMs) {
      return 0.0;
    }
    if (gapMs <= kOrganicGazeDropoutHoldMs) {
      return 1.0;
    }
    const qreal span = static_cast<qreal>(
        std::max<std::int64_t>(1, kOrganicGazeDropoutFadeEndMs - kOrganicGazeDropoutHoldMs));
    return std::clamp(
        1.0 - static_cast<qreal>(gapMs - kOrganicGazeDropoutHoldMs) / span,
        0.0, 1.0);
  }

  [[nodiscard]] bool empty() const noexcept { return samples_.empty(); }
  [[nodiscard]] std::size_t size() const noexcept { return samples_.size(); }
  [[nodiscard]] std::uint64_t generation() const noexcept {
    return generation_;
  }
  [[nodiscard]] std::optional<QPointF> currentRawPoint() const {
    return rawPoint_;
  }

  [[nodiscard]] std::vector<QPointF> sourcePoints() const {
    std::vector<QPointF> points;
    points.reserve(samples_.size());
    for (const OrganicGazeTrailSample &sample : samples_) {
      points.push_back(sample.sourcePoint);
    }
    return points;
  }

  [[nodiscard]] std::vector<float> sampleFreshness(
      std::optional<std::int64_t> referenceTimestampMs = std::nullopt) const {
    std::vector<float> freshness;
    freshness.reserve(samples_.size());
    if (samples_.empty()) {
      return freshness;
    }
    const std::int64_t latestTimestamp =
        std::max(samples_.back().timestampMs,
                 referenceTimestampMs.value_or(samples_.back().timestampMs));
    const float duration =
        static_cast<float>(std::max<std::int64_t>(1, kOrganicGazeTrailDurationMs));
    for (const OrganicGazeTrailSample &sample : samples_) {
      const std::int64_t ageMs = std::max<std::int64_t>(0, latestTimestamp - sample.timestampMs);
      freshness.push_back(std::clamp(1.0F - static_cast<float>(ageMs) / duration, 0.0F, 1.0F));
    }
    return freshness;
  }

private:
  std::deque<OrganicGazeTrailSample> samples_;
  QPointF filteredPoint_;
  std::optional<QPointF> rawPoint_;
  std::uint64_t generation_ = 0;
};

namespace organic_gaze_detail {

struct MetaballCenter {
  QPointF sourcePoint;
  QPointF displayPoint;
  float progress = 0.0F;
  float freshness = 1.0F;
};

[[nodiscard]] inline float smoothstep(float low, float high, float value) {
  const float denominator = std::max(high - low, 1.0e-6F);
  const float scaled = std::clamp((value - low) / denominator, 0.0F, 1.0F);
  return scaled * scaled * (3.0F - 2.0F * scaled);
}

[[nodiscard]] inline QPointF projectSourcePoint(
    const QRectF &imageRect, const QSize &sourceSize,
    const QPointF &sourcePoint) {
  return QPointF(
      imageRect.left() +
          sourcePoint.x() * imageRect.width() / sourceSize.width(),
      imageRect.top() +
          sourcePoint.y() * imageRect.height() / sourceSize.height());
}

[[nodiscard]] inline qreal radiusAtProgress(qreal progress) {
  return kOrganicGazeTailRadiusPx +
         (kOrganicGazeHeadRadiusPx - kOrganicGazeTailRadiusPx) *
             std::pow(std::clamp(progress, 0.0, 1.0), 0.72);
}

[[nodiscard]] inline std::vector<MetaballCenter> interpolatedCenters(
    const QRectF &imageRect, const QSize &sourceSize,
    const std::vector<QPointF> &sourcePoints,
    const std::vector<float> &sampleFreshness = {}) {
  const bool useFreshness = sampleFreshness.size() == sourcePoints.size();
  std::vector<QPointF> control;
  std::vector<float> controlFresh;
  control.reserve(sourcePoints.size());
  controlFresh.reserve(sourcePoints.size());
  for (std::size_t i = 0; i < sourcePoints.size(); ++i) {
    const QPointF &point = sourcePoints[i];
    if (std::isfinite(point.x()) && std::isfinite(point.y())) {
      control.push_back(point);
      controlFresh.push_back(
          useFreshness ? std::clamp(sampleFreshness[i], 0.0F, 1.0F) : 1.0F);
    }
  }
  if (control.empty()) {
    return {};
  }
  if (control.size() == 1) {
    return {{control.front(),
             projectSourcePoint(imageRect, sourceSize, control.front()),
             1.0F, controlFresh.front()}};
  }

  std::vector<qreal> cumulative(control.size(), 0.0);
  for (std::size_t index = 1; index < control.size(); ++index) {
    cumulative[index] =
        cumulative[index - 1] +
        std::hypot(control[index].x() - control[index - 1].x(),
                   control[index].y() - control[index - 1].y());
  }
  const qreal totalLength = cumulative.back();
  if (totalLength <= 1.0e-6) {
    return {{control.back(),
             projectSourcePoint(imageRect, sourceSize, control.back()),
             1.0F, controlFresh.back()}};
  }

  std::vector<float> progress(control.size(), 0.0F);
  for (std::size_t index = 0; index < control.size(); ++index) {
    progress[index] =
        static_cast<float>(cumulative[index] / totalLength);
  }

  std::vector<MetaballCenter> result;
  result.push_back(
      {control.front(),
       projectSourcePoint(imageRect, sourceSize, control.front()),
       progress.front(), controlFresh.front()});
  for (std::size_t index = 1; index < control.size(); ++index) {
    const QPointF start = control[index - 1];
    const QPointF end = control[index];
    const qreal distance =
        std::hypot(end.x() - start.x(), end.y() - start.y());
    const qreal startRadius = radiusAtProgress(progress[index - 1]);
    const qreal endRadius = radiusAtProgress(progress[index]);
    const qreal spacing =
        std::max<qreal>(8.0, 0.72 * std::min(startRadius, endRadius));
    const int steps =
        std::max(1, static_cast<int>(std::ceil(distance / spacing)));
    for (int step = 1; step <= steps; ++step) {
      const qreal fraction = static_cast<qreal>(step) / steps;
      const QPointF sourcePoint = start + (end - start) * fraction;
      const float along =
          progress[index - 1] +
          (progress[index] - progress[index - 1]) *
              static_cast<float>(fraction);
      const float fresh =
          controlFresh[index - 1] +
          (controlFresh[index] - controlFresh[index - 1]) *
              static_cast<float>(fraction);
      result.push_back(
          {sourcePoint,
           projectSourcePoint(imageRect, sourceSize, sourcePoint), along,
           fresh});
    }
  }
  return result;
}

} // namespace organic_gaze_detail

class OrganicGazeHeatmapCache final {
public:
  [[nodiscard]] bool matches(const QRectF &imageRect,
                             const QRectF &visibleViewport,
                             const QSize &sourceSize,
                             std::uint64_t trailGeneration,
                             const QPointF &currentSourcePoint,
                             qreal opacity,
                             QRgb gazeColorRgb,
                             int freshnessBucket) const noexcept {
    return valid_ && imageRect_ == imageRect &&
           visibleViewport_ == visibleViewport && sourceSize_ == sourceSize &&
           trailGeneration_ == trailGeneration &&
           currentSourcePoint_ == currentSourcePoint && opacity_ == opacity &&
           gazeColorRgb_ == gazeColorRgb &&
           freshnessBucket_ == freshnessBucket;
  }

  void store(const QRectF &imageRect, const QRectF &visibleViewport,
             const QSize &sourceSize, std::uint64_t trailGeneration,
             const QPointF &currentSourcePoint, qreal opacity,
             QRgb gazeColorRgb, int freshnessBucket, const QRect &roi,
             QImage overlay) {
    imageRect_ = imageRect;
    visibleViewport_ = visibleViewport;
    sourceSize_ = sourceSize;
    trailGeneration_ = trailGeneration;
    currentSourcePoint_ = currentSourcePoint;
    opacity_ = opacity;
    gazeColorRgb_ = gazeColorRgb;
    freshnessBucket_ = freshnessBucket;
    roi_ = roi;
    overlay_ = std::move(overlay);
    valid_ = true;
    ++buildCount_;
  }

  void clear() noexcept {
    valid_ = false;
    overlay_ = QImage();
    roi_ = QRect();
  }

  void paint(QPainter &painter) const {
    if (!valid_ || overlay_.isNull()) {
      return;
    }
    painter.save();
    painter.setClipRect(visibleViewport_, Qt::IntersectClip);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.drawImage(QRectF(roi_), overlay_,
                      QRectF(QPointF(0.0, 0.0), overlay_.size()));
    painter.restore();
  }

  [[nodiscard]] std::uint64_t buildCount() const noexcept {
    return buildCount_;
  }

private:
  QRectF imageRect_;
  QRectF visibleViewport_;
  QSize sourceSize_;
  std::uint64_t trailGeneration_ = 0;
  QPointF currentSourcePoint_;
  qreal opacity_ = 1.0;
  QRgb gazeColorRgb_ = defaultOrganicGazeColor().rgb();
  int freshnessBucket_ = 0;
  QRect roi_;
  QImage overlay_;
  bool valid_ = false;
  std::uint64_t buildCount_ = 0;
};

inline void drawMappedOrganicGazeHeatmap(
    QPainter &painter, const QRectF &imageRect,
    const QRectF &visibleViewport, const QSize &sourceSize,
    const std::vector<QPointF> &sourcePoints,
    std::uint64_t trailGeneration = 0,
    OrganicGazeHeatmapCache *cache = nullptr,
    const std::optional<QPointF> &currentSourcePoint = std::nullopt,
    qreal opacity = 1.0,
    const QColor &gazeColor = defaultOrganicGazeColor(),
    const std::vector<float> &sampleFreshness = {}) {
  if (imageRect.isEmpty() || visibleViewport.isEmpty() ||
      sourceSize.width() <= 0 || sourceSize.height() <= 0 ||
      sourcePoints.empty() || !std::isfinite(opacity) || opacity <= 0.0) {
    if (cache != nullptr) {
      cache->clear();
    }
    return;
  }
  const QColor resolvedColor =
      gazeColor.isValid() ? gazeColor : defaultOrganicGazeColor();
  const QRgb gazeColorRgb = resolvedColor.rgb();

  QPointF heatSourcePoint =
      currentSourcePoint.value_or(sourcePoints.back());
  if (!std::isfinite(heatSourcePoint.x()) ||
      !std::isfinite(heatSourcePoint.y())) {
    heatSourcePoint = sourcePoints.back();
  }

  int freshnessBucket = 0;
  if (sourcePoints.size() > 1) {
    float maxHistFresh = 1.0F;
    if (sampleFreshness.size() == sourcePoints.size()) {
      maxHistFresh = 0.0F;
      for (std::size_t i = 0; i + 1 < sampleFreshness.size(); ++i) {
        maxHistFresh = std::max(maxHistFresh, std::clamp(sampleFreshness[i], 0.0F, 1.0F));
      }
    }
    freshnessBucket = qRound(maxHistFresh * 20.0F);
  }
  const qreal quantizedOpacity =
      std::round(std::clamp(opacity, 0.0, 1.0) * 50.0) / 50.0;

  if (cache != nullptr &&
      cache->matches(imageRect, visibleViewport, sourceSize,
                     trailGeneration, heatSourcePoint, quantizedOpacity,
                     gazeColorRgb, freshnessBucket)) {
    cache->paint(painter);
    return;
  }
  if (cache != nullptr) {
    cache->clear();
  }

  const QRectF visibleImageRect = imageRect.intersected(visibleViewport);
  if (visibleImageRect.isEmpty()) {
    return;
  }

  const qreal scaleX = std::abs(imageRect.width() / sourceSize.width());
  const qreal scaleY = std::abs(imageRect.height() / sourceSize.height());
  const qreal rawDisplayScale = (scaleX + scaleY) * 0.5;
  if (!std::isfinite(rawDisplayScale) || rawDisplayScale <= 0.0) {
    return;
  }
  // Cap ring scale on ultra-low-res sources (e.g., synthetic playback fixtures)
  // while keeping 1:1 and standard 720p/1080p video scaling unchanged.
  const qreal maxReasonableScale =
      std::max<qreal>(1.0, std::min(imageRect.width() / 960.0,
                                    imageRect.height() / 540.0));
  const qreal displayScale = std::min(rawDisplayScale, maxReasonableScale);

  using organic_gaze_detail::MetaballCenter;
  const std::vector<MetaballCenter> centers =
      organic_gaze_detail::interpolatedCenters(
          imageRect, sourceSize, sourcePoints, sampleFreshness);
  if (centers.empty()) {
    return;
  }

  qreal minimumX = std::numeric_limits<qreal>::max();
  qreal minimumY = std::numeric_limits<qreal>::max();
  qreal maximumX = std::numeric_limits<qreal>::lowest();
  qreal maximumY = std::numeric_limits<qreal>::lowest();
  for (const MetaballCenter &center : centers) {
    minimumX = std::min(minimumX, center.displayPoint.x());
    minimumY = std::min(minimumY, center.displayPoint.y());
    maximumX = std::max(maximumX, center.displayPoint.x());
    maximumY = std::max(maximumY, center.displayPoint.y());
  }

  // Expanded padding keeps comet outer glow free of rectangular ROI edge clipping
  // while remaining tightly bounded around active gaze samples.
  const qreal padding =
      std::ceil((kOrganicGazeHeadRadiusPx +
                 kOrganicGazeEdgeSoftnessPx * 5.6 + 24.0) *
                displayScale);
  const QRectF effectBounds(
      QPointF(minimumX - padding, minimumY - padding),
      QPointF(maximumX + padding, maximumY + padding));
  const QRect roi =
      effectBounds.toAlignedRect().intersected(
          visibleImageRect.toAlignedRect());
  if (roi.isEmpty()) {
    return;
  }

  // Render at crisp 1:1 native resolution for normal fixations & trails, while
  // gracefully capping huge cross-screen sweep ROIs to stay well under 33 ms.
  const qreal roiArea =
      static_cast<qreal>(roi.width()) * static_cast<qreal>(roi.height());
  constexpr qreal kMaxFullResPixels = 160000.0;
  qreal effectiveRasterScale = kOrganicGazeRasterScale;
  if (roiArea > kMaxFullResPixels) {
    effectiveRasterScale = std::clamp(
        std::sqrt(kMaxFullResPixels / roiArea), 0.45, kOrganicGazeRasterScale);
  }
  const QSize rasterSize(
      std::max(1, qCeil(roi.width() * effectiveRasterScale)),
      std::max(1, qCeil(roi.height() * effectiveRasterScale)));
  const qreal rasterScaleX =
      rasterSize.width() / static_cast<qreal>(roi.width());
  const qreal rasterScaleY =
      rasterSize.height() / static_cast<qreal>(roi.height());
  const qreal rasterScale = (rasterScaleX + rasterScaleY) * 0.5;
  std::vector<QPointF> rasterCenters;
  rasterCenters.reserve(centers.size());
  for (const MetaballCenter &center : centers) {
    rasterCenters.emplace_back(
        (center.displayPoint.x() - roi.left()) * rasterScaleX,
        (center.displayPoint.y() - roi.top()) * rasterScaleY);
  }

  // Compute display-space motion length and historical freshness so trails decay
  // smoothly to zero during fixation instead of popping out abruptly at 400 ms.
  qreal displayMotionLength = 0.0;
  float historicalFreshness = 0.0F;
  for (std::size_t i = 1; i < centers.size(); ++i) {
    displayMotionLength +=
        std::hypot(centers[i].displayPoint.x() - centers[i - 1].displayPoint.x(),
                   centers[i].displayPoint.y() - centers[i - 1].displayPoint.y());
    historicalFreshness = std::max(historicalFreshness, centers[i - 1].freshness);
  }
  const float motionFactor =
      organic_gaze_detail::smoothstep(4.0F, 48.0F,
                                      static_cast<float>(displayMotionLength)) *
      organic_gaze_detail::smoothstep(0.02F, 0.35F, historicalFreshness);
  const bool hasMotionTrail =
      centers.size() > 1 && displayMotionLength > 2.0 && historicalFreshness > 0.02F;

  // Motion direction at the head (points forward toward where the eye moved).
  QPointF headForwardDir(1.0, 0.0);
  if (hasMotionTrail) {
    const QPointF headPt = rasterCenters.back();
    const QPointF anchorPt =
        rasterCenters[rasterCenters.size() > 3 ? rasterCenters.size() - 3 : 0];
    const QPointF delta = headPt - anchorPt;
    const qreal len = std::hypot(delta.x(), delta.y());
    if (len > 1.0e-5) {
      headForwardDir = delta / len;
    }
  }

  // Two coupled organic fields:
  //   1) bubbleField: full-res head + recent trail -> crisp hollow ring contour.
  //   2) cometHalf  : half-res low-frequency ecological wake -> ~4x fewer exp() ops
  //                   on the UI thread with smooth bilinear upsampling after blur.
  cv::Mat1f bubbleField(rasterSize.height(), rasterSize.width(), 0.0F);
  const int cometCols = std::max(1, (rasterSize.width() + 1) / 2);
  const int cometRows = std::max(1, (rasterSize.height() + 1) / 2);
  const qreal cometScaleX =
      static_cast<qreal>(cometCols) / static_cast<qreal>(rasterSize.width());
  const qreal cometScaleY =
      static_cast<qreal>(cometRows) / static_cast<qreal>(rasterSize.height());
  const qreal cometScale = (cometScaleX + cometScaleY) * 0.5;
  cv::Mat1f cometNearSeedHalf(cometRows, cometCols, 0.0F);
  cv::Mat1f cometFarSeedHalf(cometRows, cometCols, 0.0F);

  const qreal headRadiusPx = kOrganicGazeHeadRadiusPx * displayScale * rasterScale;
  for (std::size_t index = 0; index < centers.size(); ++index) {
    const MetaballCenter &center = centers[index];
    const QPointF previous =
        rasterCenters[index == 0 ? 0 : index - 1];
    const QPointF following =
        rasterCenters[index + 1 >= rasterCenters.size()
                          ? rasterCenters.size() - 1
                          : index + 1];
    const QPointF rasterCenter = rasterCenters[index];
    QPointF tangent = following - previous;
    const qreal tangentLength = std::hypot(tangent.x(), tangent.y());
    if (tangentLength <= 1.0e-6) {
      tangent = headForwardDir;
    } else {
      tangent /= tangentLength;
    }
    const QPointF normal(-tangent.y(), tangent.x());

    const qreal progress = std::clamp<qreal>(center.progress, 0.0, 1.0);
    const float freshness = std::clamp(center.freshness, 0.0F, 1.0F);
    const qreal spatialWobble =
        1.0 + 0.042 * std::sin(center.sourcePoint.x() * 0.021 +
                               center.sourcePoint.y() * 0.015);

    // 1) Main hollow bubble envelope: head + recent 55% of motion creates a
    //    natural organic oval/teardrop shape when moving, and relaxes smoothly at rest.
    const bool isHead = (index + 1 == centers.size());
    const float bubbleFresh =
        isHead ? 1.0F : organic_gaze_detail::smoothstep(0.05F, 0.45F, freshness);
    const bool contributesToBubble =
        isHead || (hasMotionTrail && progress >= 0.45 && bubbleFresh > 0.01F);
    if (contributesToBubble) {
      const qreal localBubbleP =
          hasMotionTrail ? std::clamp((progress - 0.45) / 0.55, 0.0, 1.0) : 1.0;
      const qreal bubbleRadius =
          kOrganicGazeHeadRadiusPx * (0.64 + 0.36 * std::pow(localBubbleP, 0.65));
      const qreal baseSigma =
          bubbleRadius * spatialWobble * displayScale * rasterScale / 1.32;
      const qreal sigmaParallel = std::max<qreal>(
          1.2, baseSigma * (1.02 + 0.16 * motionFactor));
      const qreal sigmaPerp = std::max<qreal>(
          1.2, baseSigma * (0.97 - 0.05 * motionFactor));
      const qreal kernelExtent =
          std::ceil(3.4 * std::max(sigmaParallel, sigmaPerp));
      const int firstRow = std::clamp(
          static_cast<int>(std::floor(rasterCenter.y() - kernelExtent)),
          0, bubbleField.rows);
      const int lastRow = std::clamp(
          static_cast<int>(std::ceil(rasterCenter.y() + kernelExtent)) + 1,
          0, bubbleField.rows);
      const int firstColumn = std::clamp(
          static_cast<int>(std::floor(rasterCenter.x() - kernelExtent)),
          0, bubbleField.cols);
      const int lastColumn = std::clamp(
          static_cast<int>(std::ceil(rasterCenter.x() + kernelExtent)) + 1,
          0, bubbleField.cols);
      const qreal inv2SigParSq = 0.5 / (sigmaParallel * sigmaParallel);
      const qreal inv2SigPerpSq = 0.5 / (sigmaPerp * sigmaPerp);
      for (int row = firstRow; row < lastRow; ++row) {
        float *bRow = bubbleField.ptr<float>(row);
        const qreal dy = row - rasterCenter.y();
        for (int column = firstColumn; column < lastColumn; ++column) {
          const qreal dx = column - rasterCenter.x();
          const qreal par = dx * tangent.x() + dy * tangent.y();
          const qreal perp = dx * normal.x() + dy * normal.y();
          const float k = static_cast<float>(
              std::exp(-(par * par * inv2SigParSq + perp * perp * inv2SigPerpSq))) *
              bubbleFresh;
          bRow[column] = 1.0F - (1.0F - bRow[column]) * (1.0F - k);
        }
      }
    }

    // 2) Directional comet wake (half-res): older samples fan wider and decay
    //    smoothly over both arc progress and sample age.
    if (hasMotionTrail && progress < 0.96 && freshness > 0.01F) {
      const float recency = static_cast<float>(std::pow(progress, 0.85));
      const float tailBoost = static_cast<float>(std::pow(1.0 - progress, 0.55));
      const float timeDecay =
          organic_gaze_detail::smoothstep(0.0F, 0.55F, freshness);
      const float wakeIntensity =
          (0.28F + 0.72F * recency) * (0.45F + 0.55F * tailBoost) * timeDecay;

      const QPointF wakeCenter(
          (rasterCenter.x() - tangent.x() * (headRadiusPx * 0.24 * (1.0 - 0.5 * progress))) *
              cometScaleX,
          (rasterCenter.y() - tangent.y() * (headRadiusPx * 0.24 * (1.0 - 0.5 * progress))) *
              cometScaleY);
      const qreal nearRadius =
          organic_gaze_detail::radiusAtProgress(0.35 + 0.65 * progress) *
          displayScale * rasterScale * cometScale;
      const qreal nearSigPar = std::max<qreal>(1.2, nearRadius * 0.72);
      const qreal nearSigPerp =
          std::max<qreal>(1.2, nearRadius * (0.54 + 0.20 * (1.0 - progress)));
      const qreal farSigPar =
          std::max<qreal>(1.8, nearRadius * (0.98 + 0.24 * (1.0 - progress)));
      const qreal farSigPerp =
          std::max<qreal>(1.8, nearRadius * (0.76 + 0.28 * (1.0 - progress)));

      const qreal extent = std::ceil(2.8 * std::max(farSigPar, farSigPerp));
      const int firstRow = std::clamp(
          static_cast<int>(std::floor(wakeCenter.y() - extent)),
          0, cometFarSeedHalf.rows);
      const int lastRow = std::clamp(
          static_cast<int>(std::ceil(wakeCenter.y() + extent)) + 1,
          0, cometFarSeedHalf.rows);
      const int firstColumn = std::clamp(
          static_cast<int>(std::floor(wakeCenter.x() - extent)),
          0, cometFarSeedHalf.cols);
      const int lastColumn = std::clamp(
          static_cast<int>(std::ceil(wakeCenter.x() + extent)) + 1,
          0, cometFarSeedHalf.cols);
      const qreal invNearPar = 0.5 / (nearSigPar * nearSigPar);
      const qreal invNearPerp = 0.5 / (nearSigPerp * nearSigPerp);
      const qreal invFarPar = 0.5 / (farSigPar * farSigPar);
      const qreal invFarPerp = 0.5 / (farSigPerp * farSigPerp);
      const float nearWeight = wakeIntensity * (0.42F + 0.58F * recency);
      const float farWeight = wakeIntensity * 0.74F;

      for (int row = firstRow; row < lastRow; ++row) {
        float *nRow = cometNearSeedHalf.ptr<float>(row);
        float *fRow = cometFarSeedHalf.ptr<float>(row);
        const qreal dy = row - wakeCenter.y();
        for (int column = firstColumn; column < lastColumn; ++column) {
          const qreal dx = column - wakeCenter.x();
          const qreal par = dx * tangent.x() + dy * tangent.y();
          const qreal perp = dx * normal.x() + dy * normal.y();
          const qreal parSq = par * par;
          const qreal perpSq = perp * perp;
          const float kn =
              static_cast<float>(std::exp(-(parSq * invNearPar + perpSq * invNearPerp))) *
              nearWeight;
          const float kf =
              static_cast<float>(std::exp(-(parSq * invFarPar + perpSq * invFarPerp))) *
              farWeight;
          nRow[column] = std::max(nRow[column], kn);
          fRow[column] = 1.0F - (1.0F - fRow[column]) * (1.0F - kf * 0.65F);
        }
      }
    }
  }

  const double geometrySigma =
      std::max(0.45, 2.2 * displayScale * rasterScale);
  cv::GaussianBlur(bubbleField, bubbleField, cv::Size(), geometrySigma,
                   geometrySigma);

  // Build signed distance field to the organic bubble contour (d == 0 is the ring),
  // with smooth Gaussian filtering to eliminate diagonal quantization faceting.
  cv::Mat1b core;
  cv::compare(bubbleField, 0.43F, core, cv::CMP_GE);
  cv::Mat1b outsideCore;
  cv::bitwise_not(core, outsideCore);
  cv::Mat1f inside;
  cv::Mat1f outside;
  cv::distanceTransform(core, inside, cv::DIST_L2, 5);
  cv::distanceTransform(outsideCore, outside, cv::DIST_L2, 5);
  const float pixelUnit = static_cast<float>(std::max<qreal>(0.65, rasterScale));
  const double sdfSigma = std::max(1.1, 1.45 * static_cast<double>(pixelUnit));
  cv::Mat1f signedDistance = inside - outside;
  cv::GaussianBlur(signedDistance, signedDistance, cv::Size(), sdfSigma, sdfSigma);

  // Delicate, refined stroke when stationary; slightly tapered & lush crescent rear when moving.
  const float restRimHalfWidth = 1.25F * pixelUnit;
  const float movingRearRimHalfWidth = 2.65F * pixelUnit;
  const float innerCutWidth = 1.85F * pixelUnit;
  const float outerGlowWidth = 4.2F * pixelUnit;
  const float shadowInteriorCutWidth = innerCutWidth * 1.45F;

  const QPointF headRasterCenter = rasterCenters.back();
  cv::Mat1f ringCore(bubbleField.rows, bubbleField.cols);
  cv::Mat1f outerHaloSeed(bubbleField.rows, bubbleField.cols);
  cv::Mat1f shadowSeed(bubbleField.rows, bubbleField.cols);
  cv::Mat1f hollowGuard(bubbleField.rows, bubbleField.cols);
  cv::Mat1f shadowInteriorGuard(bubbleField.rows, bubbleField.cols);

  const float headDirX = static_cast<float>(headForwardDir.x());
  const float headDirY = static_cast<float>(headForwardDir.y());
  const float headCenterX = static_cast<float>(headRasterCenter.x());
  const float headCenterY = static_cast<float>(headRasterCenter.y());

  for (int row = 0; row < bubbleField.rows; ++row) {
    const float *distanceRow = signedDistance.ptr<float>(row);
    float *ringRow = ringCore.ptr<float>(row);
    float *haloRow = outerHaloSeed.ptr<float>(row);
    float *shadowRow = shadowSeed.ptr<float>(row);
    float *guardRow = hollowGuard.ptr<float>(row);
    float *shGuardRow = shadowInteriorGuard.ptr<float>(row);
    const float ry = static_cast<float>(row) - headCenterY;
    for (int column = 0; column < bubbleField.cols; ++column) {
      const float d = distanceRow[column];
      const float rx = static_cast<float>(column) - headCenterX;

      float trailingSide = 0.0F;
      if (hasMotionTrail) {
        const float rLen = std::hypot(rx, ry);
        if (rLen > 1.0e-4F) {
          const float dotForward = (rx * headDirX + ry * headDirY) / rLen;
          trailingSide = std::clamp(0.5F * (1.0F - dotForward), 0.0F, 1.0F);
        }
      }
      const float rearGlowFactor = motionFactor * std::pow(trailingSide, 1.35F);

      const float insideDepth = std::max(0.0F, d);
      const float innerAttenuation =
          std::exp(-0.5F * (insideDepth / innerCutWidth) *
                   (insideDepth / innerCutWidth));
      guardRow[column] = innerAttenuation;
      shGuardRow[column] =
          std::exp(-0.5F * (insideDepth / shadowInteriorCutWidth) *
                   (insideDepth / shadowInteriorCutWidth));

      const float localHalfWidth =
          restRimHalfWidth + (movingRearRimHalfWidth - restRimHalfWidth) * rearGlowFactor;
      const float dShifted = d + 0.55F * rearGlowFactor * pixelUnit;
      const float normDist = std::clamp(dShifted / localHalfWidth, -24.0F, 24.0F);
      const float organicAngleMod =
          0.94F + 0.06F * std::sin(rx * 0.09F - ry * 0.07F);
      ringRow[column] =
          std::exp(-0.5F * normDist * normDist) * organicAngleMod *
          (0.95F + 0.05F * (1.0F - rearGlowFactor * 0.25F));

      const float localGlowWidth = outerGlowWidth * (1.0F + 0.85F * rearGlowFactor);
      const float outerNorm =
          std::clamp((d + 0.6F * pixelUnit) / localGlowWidth, -24.0F, 24.0F);
      haloRow[column] =
          std::exp(-0.5F * outerNorm * outerNorm) * innerAttenuation *
          (0.68F + 0.55F * rearGlowFactor);

      // Tobii-style soft dark drop shadow seed hugging the hollow contour so
      // bright/white rings remain clearly legible over daylight skies & documents.
      const float shadowHalfWidth =
          (restRimHalfWidth + 1.35F * pixelUnit) +
          (movingRearRimHalfWidth - restRimHalfWidth) * 0.55F * rearGlowFactor;
      const float shadowNorm = std::clamp(dShifted / shadowHalfWidth, -24.0F, 24.0F);
      shadowRow[column] = std::exp(-0.5F * shadowNorm * shadowNorm);
    }
  }

  // Offset a copy of shadowSeed slightly downward (+1.4 px) for floating depth.
  const int shadowShiftY = std::max(1, qRound(1.4 * static_cast<double>(pixelUnit)));
  cv::Mat1f shadowCombined(bubbleField.rows, bubbleField.cols, 0.0F);
  for (int row = 0; row < bubbleField.rows; ++row) {
    const float *srcRow = shadowSeed.ptr<float>(row);
    const float *shiftedSrcRow =
        row >= shadowShiftY ? shadowSeed.ptr<float>(row - shadowShiftY) : nullptr;
    float *dstRow = shadowCombined.ptr<float>(row);
    for (int col = 0; col < bubbleField.cols; ++col) {
      const float base = srcRow[col] * 0.82F;
      const float shifted = shiftedSrcRow != nullptr ? shiftedSrcRow[col] : 0.0F;
      dstRow[col] = std::max(base, shifted);
    }
  }
  cv::Mat1f shadowBlur;
  const double shadowBlurSigma = std::max(1.2, 2.6 * static_cast<double>(pixelUnit));
  cv::GaussianBlur(shadowCombined, shadowBlur, cv::Size(), shadowBlurSigma, shadowBlurSigma);

  cv::Mat1f outerHalo;
  cv::GaussianBlur(
      outerHaloSeed, outerHalo, cv::Size(),
      std::max(0.7, 3.2 * static_cast<double>(pixelUnit)),
      std::max(0.7, 3.2 * static_cast<double>(pixelUnit)));
  cv::Mat1f cometNear;
  cv::Mat1f cometFar;
  if (hasMotionTrail) {
    cv::Mat1f cometNearHalf;
    cv::Mat1f cometFarHalf;
    cv::GaussianBlur(
        cometNearSeedHalf, cometNearHalf, cv::Size(),
        std::max(0.6, 4.0 * static_cast<double>(pixelUnit) * cometScale),
        std::max(0.6, 4.0 * static_cast<double>(pixelUnit) * cometScale));
    cv::GaussianBlur(
        cometFarSeedHalf, cometFarHalf, cv::Size(),
        std::max(0.9, 8.2 * static_cast<double>(pixelUnit) * cometScale),
        std::max(0.9, 8.2 * static_cast<double>(pixelUnit) * cometScale));
    cv::resize(cometNearHalf, cometNear,
               cv::Size(bubbleField.cols, bubbleField.rows), 0.0, 0.0,
               cv::INTER_LINEAR);
    cv::resize(cometFarHalf, cometFar,
               cv::Size(bubbleField.cols, bubbleField.rows), 0.0, 0.0,
               cv::INTER_LINEAR);
  } else {
    cometNear = cv::Mat1f::zeros(bubbleField.rows, bubbleField.cols);
    cometFar = cv::Mat1f::zeros(bubbleField.rows, bubbleField.cols);
  }

  const float baseR = static_cast<float>(resolvedColor.red());
  const float baseG = static_cast<float>(resolvedColor.green());
  const float baseB = static_cast<float>(resolvedColor.blue());
  const float effectiveOpacity =
      static_cast<float>(std::clamp(opacity, 0.0, 1.0));
  constexpr float kShadowR = 8.0F;
  constexpr float kShadowG = 10.0F;
  constexpr float kShadowB = 14.0F;

  QImage overlay(rasterSize, QImage::Format_ARGB32);
  overlay.fill(Qt::transparent);
  for (int row = 0; row < overlay.height(); ++row) {
    QRgb *pixelRow =
        reinterpret_cast<QRgb *>(overlay.scanLine(row));
    const float *ringRow = ringCore.ptr<float>(row);
    const float *haloRow = outerHalo.ptr<float>(row);
    const float *nearRow = cometNear.ptr<float>(row);
    const float *farRow = cometFar.ptr<float>(row);
    const float *guardRow = hollowGuard.ptr<float>(row);
    const float *shRow = shadowBlur.ptr<float>(row);
    const float *shGuardRow = shadowInteriorGuard.ptr<float>(row);
    for (int column = 0; column < overlay.width(); ++column) {
      const float rVal = std::clamp(ringRow[column], 0.0F, 1.0F);
      const float guard = guardRow[column];
      const float hVal = haloRow[column] * (0.06F + 0.94F * guard);
      const float nearTail = nearRow[column] * (0.04F + 0.96F * guard);
      const float farTail = farRow[column] * (0.05F + 0.95F * guard);

      const float fgAlpha = std::clamp(
          (0.96F * rVal + 0.25F * hVal + 0.44F * nearTail + 0.36F * farTail) *
              effectiveOpacity,
          0.0F, static_cast<float>(kOrganicGazeMaximumAlpha));
      const float shadowAlpha = std::clamp(
          shRow[column] * (0.04F + 0.96F * shGuardRow[column]) * 0.56F *
              effectiveOpacity,
          0.0F, 0.54F);

      // Porter-Duff source-over: luminous colored ring OVER soft dark drop shadow.
      const float invFg = 1.0F - fgAlpha;
      const float outAlpha = std::clamp(fgAlpha + shadowAlpha * invFg, 0.0F, 0.94F);
      const int alphaByte = std::clamp(qRound(outAlpha * 255.0F), 0, 255);
      if (alphaByte <= 0) {
        pixelRow[column] = 0;
        continue;
      }
      const float highlight = std::clamp(rVal * 0.14F, 0.0F, 0.14F);
      const float fgR = baseR + (255.0F - baseR) * highlight;
      const float fgG = baseG + (255.0F - baseG) * highlight;
      const float fgB = baseB + (255.0F - baseB) * highlight;
      const float safeAlpha = std::max(outAlpha, 1.0e-6F);
      const int red = std::clamp(
          qRound((fgR * fgAlpha + kShadowR * shadowAlpha * invFg) / safeAlpha),
          0, 255);
      const int green = std::clamp(
          qRound((fgG * fgAlpha + kShadowG * shadowAlpha * invFg) / safeAlpha),
          0, 255);
      const int blue = std::clamp(
          qRound((fgB * fgAlpha + kShadowB * shadowAlpha * invFg) / safeAlpha),
          0, 255);
      pixelRow[column] = qRgba(red, green, blue, alphaByte);
    }
  }

  if (cache != nullptr) {
    cache->store(imageRect, visibleViewport, sourceSize, trailGeneration,
                 heatSourcePoint, quantizedOpacity, gazeColorRgb,
                 freshnessBucket, roi, std::move(overlay));
    cache->paint(painter);
  } else {
    painter.save();
    painter.setClipRect(visibleViewport, Qt::IntersectClip);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.drawImage(QRectF(roi), overlay,
                      QRectF(QPointF(0.0, 0.0), overlay.size()));
    painter.restore();
  }
}

} // namespace etcap
