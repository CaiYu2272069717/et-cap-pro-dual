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
        timestampMs < 0 || !std::isfinite(rawPoint.x()) ||
        !std::isfinite(rawPoint.y()) || rawPoint.x() < 0.0 ||
        rawPoint.x() >= sourceSize.width() || rawPoint.y() < 0.0 ||
        rawPoint.y() >= sourceSize.height()) {
      clear();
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
    const std::vector<QPointF> &sourcePoints) {
  std::vector<QPointF> control;
  control.reserve(sourcePoints.size());
  for (const QPointF &point : sourcePoints) {
    if (std::isfinite(point.x()) && std::isfinite(point.y())) {
      control.push_back(point);
    }
  }
  if (control.empty()) {
    return {};
  }
  if (control.size() == 1) {
    return {{control.front(),
             projectSourcePoint(imageRect, sourceSize, control.front()),
             1.0F}};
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
             1.0F}};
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
       progress.front()});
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
      result.push_back(
          {sourcePoint,
           projectSourcePoint(imageRect, sourceSize, sourcePoint), along});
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
                             QRgb gazeColorRgb) const noexcept {
    return valid_ && imageRect_ == imageRect &&
           visibleViewport_ == visibleViewport && sourceSize_ == sourceSize &&
           trailGeneration_ == trailGeneration &&
           currentSourcePoint_ == currentSourcePoint && opacity_ == opacity &&
           gazeColorRgb_ == gazeColorRgb;
  }

  void store(const QRectF &imageRect, const QRectF &visibleViewport,
             const QSize &sourceSize, std::uint64_t trailGeneration,
             const QPointF &currentSourcePoint, qreal opacity,
             QRgb gazeColorRgb, const QRect &roi, QImage overlay) {
    imageRect_ = imageRect;
    visibleViewport_ = visibleViewport;
    sourceSize_ = sourceSize;
    trailGeneration_ = trailGeneration;
    currentSourcePoint_ = currentSourcePoint;
    opacity_ = opacity;
    gazeColorRgb_ = gazeColorRgb;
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
    const QColor &gazeColor = defaultOrganicGazeColor()) {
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

  if (cache != nullptr &&
      cache->matches(imageRect, visibleViewport, sourceSize,
                     trailGeneration, heatSourcePoint, opacity,
                     gazeColorRgb)) {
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
          imageRect, sourceSize, sourcePoints);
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
  const QPointF heatDisplayPoint =
      organic_gaze_detail::projectSourcePoint(
          imageRect, sourceSize, heatSourcePoint);
  minimumX = std::min(minimumX, heatDisplayPoint.x());
  minimumY = std::min(minimumY, heatDisplayPoint.y());
  maximumX = std::max(maximumX, heatDisplayPoint.x());
  maximumY = std::max(maximumY, heatDisplayPoint.y());

  const qreal padding =
      std::ceil((kOrganicGazeHeadRadiusPx +
                 kOrganicGazeEdgeSoftnessPx * 4.2 + 18.0) *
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

  // Compute display-space motion length to distinguish crisp resting rings
  // from dynamic teardrop/comet trails.
  qreal displayMotionLength = 0.0;
  for (std::size_t i = 1; i < centers.size(); ++i) {
    displayMotionLength +=
        std::hypot(centers[i].displayPoint.x() - centers[i - 1].displayPoint.x(),
                   centers[i].displayPoint.y() - centers[i - 1].displayPoint.y());
  }
  const float motionFactor = organic_gaze_detail::smoothstep(
      4.0F, 48.0F, static_cast<float>(displayMotionLength));
  const bool hasMotionTrail = centers.size() > 1 && displayMotionLength > 2.0;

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
  //   1) bubbleField: head + recent half of trail -> keeps a refined organic
  //      teardrop/oval hollow bubble rather than an overly long sausage.
  //   2) cometField : full historical wake -> fans out softly behind the bubble
  //      with directional fade-out and ecological blending into the scene.
  cv::Mat1f bubbleField(rasterSize.height(), rasterSize.width(), 0.0F);
  cv::Mat1f cometNearSeed(rasterSize.height(), rasterSize.width(), 0.0F);
  cv::Mat1f cometFarSeed(rasterSize.height(), rasterSize.width(), 0.0F);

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
    const qreal spatialWobble =
        1.0 + 0.042 * std::sin(center.sourcePoint.x() * 0.021 +
                               center.sourcePoint.y() * 0.015);

    // 1) Main hollow bubble envelope: head + recent 55% of motion creates a
    //    natural organic oval/teardrop shape when moving, and a delicate ring at rest.
    const bool contributesToBubble =
        !hasMotionTrail || progress >= 0.45 || index + 1 == centers.size();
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
          std::ceil(3.6 * std::max(sigmaParallel, sigmaPerp));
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
              std::exp(-(par * par * inv2SigParSq + perp * perp * inv2SigPerpSq)));
          bRow[column] = 1.0F - (1.0F - bRow[column]) * (1.0F - k);
        }
      }
    }

    // 2) Directional comet wake: older samples fan wider and fade exponentially
    //    behind the moving ring for a lush, ecological glowing tail.
    if (hasMotionTrail && progress < 0.96) {
      const float recency = static_cast<float>(std::pow(progress, 0.85));
      const float tailBoost = static_cast<float>(std::pow(1.0 - progress, 0.55));
      const float wakeIntensity = (0.28F + 0.72F * recency) * (0.45F + 0.55F * tailBoost);

      // Shift wake center slightly backward along -tangent so the glow trails behind the rim.
      const QPointF wakeCenter =
          rasterCenter - tangent * (headRadiusPx * 0.28 * (1.0 - 0.5 * progress));
      const qreal nearRadius =
          organic_gaze_detail::radiusAtProgress(0.35 + 0.65 * progress) *
          displayScale * rasterScale;
      const qreal nearSigPar = std::max<qreal>(2.0, nearRadius * 0.78);
      const qreal nearSigPerp = std::max<qreal>(2.0, nearRadius * (0.58 + 0.24 * (1.0 - progress)));
      const qreal farSigPar = std::max<qreal>(3.0, nearRadius * (1.18 + 0.35 * (1.0 - progress)));
      const qreal farSigPerp = std::max<qreal>(3.0, nearRadius * (0.90 + 0.42 * (1.0 - progress)));

      const qreal extent = std::ceil(3.0 * std::max(farSigPar, farSigPerp));
      const int firstRow = std::clamp(
          static_cast<int>(std::floor(wakeCenter.y() - extent)),
          0, cometFarSeed.rows);
      const int lastRow = std::clamp(
          static_cast<int>(std::ceil(wakeCenter.y() + extent)) + 1,
          0, cometFarSeed.rows);
      const int firstColumn = std::clamp(
          static_cast<int>(std::floor(wakeCenter.x() - extent)),
          0, cometFarSeed.cols);
      const int lastColumn = std::clamp(
          static_cast<int>(std::ceil(wakeCenter.x() + extent)) + 1,
          0, cometFarSeed.cols);
      const qreal invNearPar = 0.5 / (nearSigPar * nearSigPar);
      const qreal invNearPerp = 0.5 / (nearSigPerp * nearSigPerp);
      const qreal invFarPar = 0.5 / (farSigPar * farSigPar);
      const qreal invFarPerp = 0.5 / (farSigPerp * farSigPerp);
      const float nearWeight = wakeIntensity * (0.40F + 0.60F * recency);
      const float farWeight = wakeIntensity * 0.78F;

      for (int row = firstRow; row < lastRow; ++row) {
        float *nRow = cometNearSeed.ptr<float>(row);
        float *fRow = cometFarSeed.ptr<float>(row);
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
  // then apply sub-pixel Gaussian smoothing to eliminate binary quantization jaggies.
  cv::Mat1b core;
  cv::compare(bubbleField, 0.43F, core, cv::CMP_GE);
  cv::Mat1b outsideCore;
  cv::bitwise_not(core, outsideCore);
  cv::Mat1f inside;
  cv::Mat1f outside;
  cv::distanceTransform(core, inside, cv::DIST_L2, 5);
  cv::distanceTransform(outsideCore, outside, cv::DIST_L2, 5);
  cv::Mat1f signedDistance = inside - outside;
  cv::GaussianBlur(signedDistance, signedDistance, cv::Size(), 0.85, 0.85);

  // Delicate, refined stroke when stationary; slightly tapered & lush crescent rear when moving.
  const float pixelUnit = static_cast<float>(std::max<qreal>(0.65, rasterScale));
  const float restRimHalfWidth = 1.15F * pixelUnit;
  const float movingRearRimHalfWidth = 2.65F * pixelUnit;
  const float innerCutWidth = 1.85F * pixelUnit;
  const float outerGlowWidth = 4.2F * pixelUnit;

  const QPointF headRasterCenter = rasterCenters.back();
  cv::Mat1f ringCore(bubbleField.rows, bubbleField.cols);
  cv::Mat1f outerHaloSeed(bubbleField.rows, bubbleField.cols);
  cv::Mat1f hollowGuard(bubbleField.rows, bubbleField.cols);

  const float headDirX = static_cast<float>(headForwardDir.x());
  const float headDirY = static_cast<float>(headForwardDir.y());
  const float headCenterX = static_cast<float>(headRasterCenter.x());
  const float headCenterY = static_cast<float>(headRasterCenter.y());

  for (int row = 0; row < bubbleField.rows; ++row) {
    const float *distanceRow = signedDistance.ptr<float>(row);
    float *ringRow = ringCore.ptr<float>(row);
    float *haloRow = outerHaloSeed.ptr<float>(row);
    float *guardRow = hollowGuard.ptr<float>(row);
    const float ry = static_cast<float>(row) - headCenterY;
    for (int column = 0; column < bubbleField.cols; ++column) {
      const float d = distanceRow[column];
      const float rx = static_cast<float>(column) - headCenterX;

      // Directional alignment around the bubble: +1 at leading edge, -1 at trailing rear.
      float trailingSide = 0.0F;
      if (hasMotionTrail) {
        const float rLen = std::hypot(rx, ry);
        if (rLen > 1.0e-4F) {
          const float dotForward = (rx * headDirX + ry * headDirY) / rLen;
          trailingSide = std::clamp(0.5F * (1.0F - dotForward), 0.0F, 1.0F);
        }
      }
      const float rearGlowFactor = motionFactor * std::pow(trailingSide, 1.35F);

      // Crystal-clear hollow center: rapidly fades to zero inside the ring.
      const float insideDepth = std::max(0.0F, d);
      const float innerAttenuation =
          std::exp(-0.5F * (insideDepth / innerCutWidth) *
                   (insideDepth / innerCutWidth));
      guardRow[column] = innerAttenuation;

      // Fine organic contour stroke:
      //  - At rest / leading edge: delicate 1.15 px crisp luminous ring.
      //  - At trailing edge during movement: gently thickens into a soft crescent glow.
      const float localHalfWidth =
          restRimHalfWidth + (movingRearRimHalfWidth - restRimHalfWidth) * rearGlowFactor;
      // Bias trailing crescent slightly outward (negative d) so inner edge stays sharp.
      const float dShifted = d + 0.55F * rearGlowFactor * pixelUnit;
      const float normDist = std::clamp(dShifted / localHalfWidth, -24.0F, 24.0F);
      const float organicAngleMod =
          0.93F + 0.07F * std::sin(rx * 0.09F - ry * 0.07F);
      ringRow[column] =
          std::exp(-0.5F * normDist * normDist) * organicAngleMod *
          (0.95F + 0.05F * (1.0F - rearGlowFactor * 0.25F));

      // Ecological soft bloom hugging the exterior of the ring (stronger on trailing rear).
      const float localGlowWidth = outerGlowWidth * (1.0F + 0.90F * rearGlowFactor);
      const float outerNorm =
          std::clamp((d + 0.6F * pixelUnit) / localGlowWidth, -24.0F, 24.0F);
      haloRow[column] =
          std::exp(-0.5F * outerNorm * outerNorm) * innerAttenuation *
          (0.70F + 0.60F * rearGlowFactor);
    }
  }

  cv::Mat1f outerHalo;
  cv::GaussianBlur(
      outerHaloSeed, outerHalo, cv::Size(),
      std::max(0.7, 3.4 * pixelUnit),
      std::max(0.7, 3.4 * pixelUnit));
  cv::Mat1f cometNear;
  cv::Mat1f cometFar;
  if (hasMotionTrail) {
    cv::GaussianBlur(
        cometNearSeed, cometNear, cv::Size(),
        std::max(0.8, 4.2 * pixelUnit),
        std::max(0.8, 4.2 * pixelUnit));
    cv::GaussianBlur(
        cometFarSeed, cometFar, cv::Size(),
        std::max(1.2, 10.5 * pixelUnit),
        std::max(1.2, 10.5 * pixelUnit));
  } else {
    cometNear = cv::Mat1f::zeros(bubbleField.rows, bubbleField.cols);
    cometFar = cv::Mat1f::zeros(bubbleField.rows, bubbleField.cols);
  }

  const float baseR = static_cast<float>(resolvedColor.red());
  const float baseG = static_cast<float>(resolvedColor.green());
  const float baseB = static_cast<float>(resolvedColor.blue());
  const float effectiveOpacity =
      static_cast<float>(std::clamp(opacity, 0.0, 1.0));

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
    for (int column = 0; column < overlay.width(); ++column) {
      const float rVal = std::clamp(ringRow[column], 0.0F, 1.0F);
      const float guard = guardRow[column];
      const float hVal = haloRow[column] * (0.06F + 0.94F * guard);
      // Keep the entire bubble interior crystal clear while the comet wake flows freely outside.
      const float nearTail = nearRow[column] * (0.04F + 0.96F * guard);
      const float farTail = farRow[column] * (0.05F + 0.95F * guard);

      const float alpha = std::clamp(
          (0.96F * rVal + 0.26F * hVal + 0.44F * nearTail + 0.38F * farTail) *
              effectiveOpacity,
          0.0F, static_cast<float>(kOrganicGazeMaximumAlpha));
      const int alphaByte =
          std::clamp(qRound(alpha * 255.0F), 0, 255);
      if (alphaByte <= 0) {
        pixelRow[column] = 0;
        continue;
      }
      // Subtle luminous core along the delicate ring ridge; pure user hue in halo and comet tail.
      const float highlight = std::clamp(rVal * 0.14F, 0.0F, 0.14F);
      const int red = std::clamp(
          qRound(baseR + (255.0F - baseR) * highlight), 0, 255);
      const int green = std::clamp(
          qRound(baseG + (255.0F - baseG) * highlight), 0, 255);
      const int blue = std::clamp(
          qRound(baseB + (255.0F - baseB) * highlight), 0, 255);
      pixelRow[column] = qRgba(red, green, blue, alphaByte);
    }
  }

  if (cache != nullptr) {
    cache->store(imageRect, visibleViewport, sourceSize, trailGeneration,
                 heatSourcePoint, opacity, gazeColorRgb, roi,
                 std::move(overlay));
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
