#pragma once

#include <QtCore/QPointF>
#include <QtCore/QRectF>
#include <QtCore/QSize>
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
inline constexpr qreal kOrganicGazeHeadRadiusPx = 37.0;
inline constexpr qreal kOrganicGazeEdgeSoftnessPx = 8.5;
inline constexpr qreal kOrganicGazeMaximumAlpha = 0.86;
inline constexpr qreal kOrganicGazeRasterScale = 0.5;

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
                             qreal opacity) const noexcept {
    return valid_ && imageRect_ == imageRect &&
           visibleViewport_ == visibleViewport && sourceSize_ == sourceSize &&
           trailGeneration_ == trailGeneration &&
           currentSourcePoint_ == currentSourcePoint && opacity_ == opacity;
  }

  void store(const QRectF &imageRect, const QRectF &visibleViewport,
             const QSize &sourceSize, std::uint64_t trailGeneration,
             const QPointF &currentSourcePoint, qreal opacity,
             const QRect &roi, QImage overlay) {
    imageRect_ = imageRect;
    visibleViewport_ = visibleViewport;
    sourceSize_ = sourceSize;
    trailGeneration_ = trailGeneration;
    currentSourcePoint_ = currentSourcePoint;
    opacity_ = opacity;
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
    qreal opacity = 1.0) {
  if (imageRect.isEmpty() || visibleViewport.isEmpty() ||
      sourceSize.width() <= 0 || sourceSize.height() <= 0 ||
      sourcePoints.empty() || !std::isfinite(opacity) || opacity <= 0.0) {
    if (cache != nullptr) {
      cache->clear();
    }
    return;
  }
  QPointF heatSourcePoint =
      currentSourcePoint.value_or(sourcePoints.back());
  if (!std::isfinite(heatSourcePoint.x()) ||
      !std::isfinite(heatSourcePoint.y())) {
    heatSourcePoint = sourcePoints.back();
  }

  if (cache != nullptr &&
      cache->matches(imageRect, visibleViewport, sourceSize,
                     trailGeneration, heatSourcePoint, opacity)) {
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
  const qreal displayScale = (scaleX + scaleY) * 0.5;
  if (!std::isfinite(displayScale) || displayScale <= 0.0) {
    return;
  }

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
                 kOrganicGazeEdgeSoftnessPx * 3.5 + 10.0) *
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

  const QSize rasterSize(
      std::max(1, qCeil(roi.width() * kOrganicGazeRasterScale)),
      std::max(1, qCeil(roi.height() * kOrganicGazeRasterScale)));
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

  cv::Mat1f field(rasterSize.height(), rasterSize.width(), 0.0F);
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
    const qreal tangentLength =
        std::hypot(tangent.x(), tangent.y());
    if (tangentLength <= 1.0e-6) {
      tangent = QPointF(1.0, 0.0);
    } else {
      tangent /= tangentLength;
    }
    const QPointF normal(-tangent.y(), tangent.x());

    const qreal radius =
        organic_gaze_detail::radiusAtProgress(center.progress);
    const qreal spatialWobble =
        1.0 + 0.035 *
                  std::sin(center.sourcePoint.x() * 0.019 +
                           center.sourcePoint.y() * 0.013);
    const qreal baseSigma =
        radius * spatialWobble * displayScale * rasterScale / 1.30;
    const qreal sigmaParallel =
        std::max<qreal>(
            1.0, baseSigma * (1.10 + 0.08 * center.progress));
    const qreal sigmaPerpendicular =
        std::max<qreal>(1.0, baseSigma * 0.94);

    // At 4.5 sigma the kernel contributes less than 0.004% opacity. Limiting
    // each metaball to that local support preserves the rendered contour while
    // preventing fast gaze sweeps from multiplying the full-ROI cost by every
    // interpolated center.
    const qreal kernelExtent =
        std::ceil(4.5 * std::max(sigmaParallel, sigmaPerpendicular));
    const int firstRow = std::clamp(
        static_cast<int>(std::floor(rasterCenter.y() - kernelExtent)),
        0, field.rows);
    const int lastRow = std::clamp(
        static_cast<int>(std::ceil(rasterCenter.y() + kernelExtent)) + 1,
        0, field.rows);
    const int firstColumn = std::clamp(
        static_cast<int>(std::floor(rasterCenter.x() - kernelExtent)),
        0, field.cols);
    const int lastColumn = std::clamp(
        static_cast<int>(std::ceil(rasterCenter.x() + kernelExtent)) + 1,
        0, field.cols);
    for (int row = firstRow; row < lastRow; ++row) {
      float *fieldRow = field.ptr<float>(row);
      const qreal y = row;
      for (int column = firstColumn; column < lastColumn; ++column) {
        const qreal x = column;
        const qreal dx = x - rasterCenter.x();
        const qreal dy = y - rasterCenter.y();
        const qreal parallel =
            dx * tangent.x() + dy * tangent.y();
        const qreal perpendicular =
            dx * normal.x() + dy * normal.y();
        const qreal normalizedParallel = parallel / sigmaParallel;
        const qreal normalizedPerpendicular =
            perpendicular / sigmaPerpendicular;
        const qreal exponent =
            -0.5 * (normalizedParallel * normalizedParallel +
                    normalizedPerpendicular * normalizedPerpendicular);
        const float kernel =
            static_cast<float>(std::exp(exponent));
        fieldRow[column] =
            1.0F - (1.0F - fieldRow[column]) * (1.0F - kernel);
      }
    }
  }

  const double geometrySigma =
      std::max(0.35, kOrganicGazeEdgeSoftnessPx * 0.28 *
                         displayScale * rasterScale);
  cv::GaussianBlur(field, field, cv::Size(), geometrySigma,
                   geometrySigma);

  cv::Mat1b core;
  cv::compare(field, 0.43F, core, cv::CMP_GE);
  cv::Mat1b outsideCore;
  cv::bitwise_not(core, outsideCore);
  cv::Mat1f inside;
  cv::Mat1f outside;
  cv::distanceTransform(core, inside, cv::DIST_L2, 5);
  cv::distanceTransform(outsideCore, outside, cv::DIST_L2, 5);
  const cv::Mat1f signedDistance = inside - outside;

  const float edgeSoftness = static_cast<float>(
      std::max<qreal>(0.5, kOrganicGazeEdgeSoftnessPx *
                               displayScale * rasterScale));
  const float rimWidth =
      static_cast<float>(
          std::max<qreal>(0.5, 2.2 * displayScale * rasterScale));
  cv::Mat1f fillShape(field.rows, field.cols);
  cv::Mat1f rim(field.rows, field.cols);
  cv::Mat1f trailHeat(field.rows, field.cols);
  const float trailHeatRadius = static_cast<float>(
      std::max<qreal>(1.0, kOrganicGazeHeadRadiusPx * 0.82 *
                               displayScale * rasterScale));
  for (int row = 0; row < field.rows; ++row) {
    const float *distanceRow = signedDistance.ptr<float>(row);
    const float *insideRow = inside.ptr<float>(row);
    float *fillRow = fillShape.ptr<float>(row);
    float *rimRow = rim.ptr<float>(row);
    float *trailHeatRow = trailHeat.ptr<float>(row);
    for (int column = 0; column < field.cols; ++column) {
      const float distance = distanceRow[column];
      fillRow[column] = organic_gaze_detail::smoothstep(
          -edgeSoftness, std::max(1.0F, edgeSoftness * 0.35F),
          distance);
      const float normalized =
          std::clamp(distance / rimWidth, -24.0F, 24.0F);
      rimRow[column] =
          std::exp(-0.5F * normalized * normalized);
      trailHeatRow[column] = organic_gaze_detail::smoothstep(
          0.0F, 1.0F,
          std::clamp(insideRow[column] / trailHeatRadius, 0.0F,
                     1.0F));
    }
  }

  cv::GaussianBlur(
      rim, rim, cv::Size(),
      std::max(0.35, 0.9 * displayScale * rasterScale),
      std::max(0.35, 0.9 * displayScale * rasterScale));
  cv::Mat1f softBody;
  cv::Mat1f broadGlow;
  cv::GaussianBlur(
      fillShape, softBody, cv::Size(),
      std::max(0.40, 2.6 * displayScale * rasterScale),
      std::max(0.40, 2.6 * displayScale * rasterScale));
  cv::GaussianBlur(
      fillShape, broadGlow, cv::Size(),
      std::max(0.80, 11.5 * displayScale * rasterScale),
      std::max(0.80, 11.5 * displayScale * rasterScale));

  const QPointF currentCenter(
      (heatDisplayPoint.x() - roi.left()) * rasterScaleX,
      (heatDisplayPoint.y() - roi.top()) * rasterScaleY);
  const qreal headSigma =
      std::max<qreal>(
          1.0, kOrganicGazeHeadRadiusPx * 0.72 * displayScale *
                   rasterScale);
  const float effectiveOpacity =
      static_cast<float>(std::clamp(opacity, 0.0, 1.0));
  QImage overlay(rasterSize, QImage::Format_ARGB32);
  overlay.fill(Qt::transparent);
  for (int row = 0; row < overlay.height(); ++row) {
    QRgb *pixelRow =
        reinterpret_cast<QRgb *>(overlay.scanLine(row));
    const float *bodyRow = softBody.ptr<float>(row);
    const float *glowRow = broadGlow.ptr<float>(row);
    const float *trailRow = trailHeat.ptr<float>(row);
    const float *rimRow = rim.ptr<float>(row);
    const qreal y = row;
    for (int column = 0; column < overlay.width(); ++column) {
      const qreal x = column;
      const qreal dx = (x - currentCenter.x()) / headSigma;
      const qreal dy = (y - currentCenter.y()) / headSigma;
      const float currentCenterHeat =
          static_cast<float>(std::exp(-0.5 * (dx * dx + dy * dy)));
      const float alpha = std::clamp(
          (0.10F * glowRow[column] +
           0.16F * bodyRow[column] +
           0.11F * trailRow[column] +
           0.56F * currentCenterHeat +
           0.07F * rimRow[column]) *
              effectiveOpacity,
          0.0F, static_cast<float>(kOrganicGazeMaximumAlpha));
      const int alphaByte =
          std::clamp(qRound(alpha * 255.0F), 0, 255);
      pixelRow[column] = qRgba(238, 38, 49, alphaByte);
    }
  }

  if (cache != nullptr) {
    cache->store(imageRect, visibleViewport, sourceSize, trailGeneration,
                 heatSourcePoint, opacity, roi, std::move(overlay));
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
