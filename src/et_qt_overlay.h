#pragma once

#include <QtCore/QRectF>
#include <QtGui/QColor>
#include <QtGui/QPainter>
#include <QtCore/QPointF>

#include <algorithm>
#include <cmath>
#include <optional>

namespace etcap {

inline bool nearEyeOverlayGeometryValid(const QRectF &sourceRect, const QRectF &previewRect) {
  return sourceRect.width() > 0.0 && sourceRect.height() > 0.0 &&
         previewRect.width() > 0.0 && previewRect.height() > 0.0;
}

inline bool nearEyeOverlayVisible(bool previewEnabled, bool overlayEnabled) {
  return previewEnabled && overlayEnabled;
}

inline void clipNearEyeOverlayToPreview(QPainter &painter, const QRectF &previewRect) {
  painter.setClipRect(previewRect, Qt::IntersectClip);
}

inline QPointF mapNearEyeSourcePoint(const QRectF &sourceRect,
                                     const QRectF &previewRect,
                                     const QPointF &sourcePoint) {
  if (!nearEyeOverlayGeometryValid(sourceRect, previewRect) ||
      !std::isfinite(sourcePoint.x()) || !std::isfinite(sourcePoint.y())) {
    return {};
  }
  const qreal x = previewRect.left() +
                  (sourcePoint.x() - sourceRect.left()) * previewRect.width() / sourceRect.width();
  const qreal y = previewRect.top() +
                  (sourcePoint.y() - sourceRect.top()) * previewRect.height() / sourceRect.height();
  return QPointF(x, y);
}

inline constexpr char kNearEyePupilOverlayColorHex[] = "#2eff6a";
inline constexpr qreal kNearEyePupilRoiPenWidth = 1.5;
inline constexpr qreal kNearEyePupilEllipsePreviewWidth = 2.8;

[[nodiscard]] inline QPen nearEyePupilOverlayPen(const QColor &color,
                                                 const QRectF &sourceRect,
                                                 const QRectF &previewRect,
                                                 qreal targetPreviewWidth = kNearEyePupilEllipsePreviewWidth,
                                                 qreal minSourceWidth = 1.5) {
  qreal sourceWidth = minSourceWidth;
  if (nearEyeOverlayGeometryValid(sourceRect, previewRect) &&
      std::isfinite(targetPreviewWidth) && targetPreviewWidth > 0.0) {
    const qreal minScale = std::min(previewRect.width() / sourceRect.width(),
                                    previewRect.height() / sourceRect.height());
    if (minScale > 0.0) {
      sourceWidth = std::max(minSourceWidth, targetPreviewWidth / minScale);
    }
  }
  return QPen(color, sourceWidth, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
}

inline void drawNearEyeSourceEllipse(QPainter &painter,
                                     const QRectF &sourceRect,
                                     const QRectF &previewRect,
                                     bool valid,
                                     double cx,
                                     double cy,
                                     double majorRadius,
                                     double minorRadius,
                                     double thetaRadians,
                                     const QPen &pen) {
  if (!valid || !nearEyeOverlayGeometryValid(sourceRect, previewRect) ||
      !std::isfinite(cx) || !std::isfinite(cy) || !std::isfinite(majorRadius) ||
      !std::isfinite(minorRadius) || !std::isfinite(thetaRadians) ||
      majorRadius <= 0.0 || minorRadius <= 0.0) {
    return;
  }

  const QPointF center = mapNearEyeSourcePoint(sourceRect, previewRect, QPointF(cx, cy));
  const qreal scaleX = previewRect.width() / sourceRect.width();
  const qreal scaleY = previewRect.height() / sourceRect.height();
  painter.save();
  painter.translate(center);
  painter.scale(scaleX, scaleY);
  painter.rotate(thetaRadians * 180.0 / 3.14159265358979323846);
  painter.setPen(pen);
  painter.setBrush(Qt::NoBrush);
  painter.drawEllipse(QPointF(), majorRadius, minorRadius);
  painter.restore();
}

inline void drawFilledMarkerPreservingPainterState(QPainter &painter,
                                                   const QPointF &center,
                                                   double radius,
                                                   const QColor &outlineColor,
                                                   const QColor &fillColor,
                                                   int outlineWidth) {
  painter.save();
  painter.setPen(QPen(outlineColor, outlineWidth));
  painter.setBrush(fillColor);
  painter.drawEllipse(center, radius, radius);
  painter.restore();
}

inline void drawHighVisibilityGazeMarker(QPainter &painter,
                                         const QPointF &center,
                                         qreal radius = 13.0) {
  if (!std::isfinite(center.x()) || !std::isfinite(center.y()) ||
      !std::isfinite(radius) || radius <= 0.0) {
    return;
  }

  painter.save();
  painter.setRenderHint(QPainter::Antialiasing, true);

  const QColor markerRed(238, 38, 49);
  painter.setPen(
      QPen(markerRed, 4.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  painter.setBrush(
      QColor(markerRed.red(), markerRed.green(), markerRed.blue(), 84));
  painter.drawEllipse(center, radius, radius);
  painter.restore();
}

[[nodiscard]] inline qreal highVisibilityGazeMarkerPaintExtent(
    qreal radius = 13.0) {
  // Ring half-width plus antialiasing coverage.
  return radius + 3.0;
}

[[nodiscard]] inline std::optional<QPointF> mappedHighVisibilityGazeMarkerCenter(
    const QRectF &imageRect,
    const QRectF &visibleViewport,
    const QSize &sourceSize,
    const QPointF &sourcePoint,
    qreal radius = 13.0) {
  if (imageRect.isEmpty() || visibleViewport.isEmpty() ||
      sourceSize.width() <= 0 || sourceSize.height() <= 0 ||
      !std::isfinite(sourcePoint.x()) || !std::isfinite(sourcePoint.y()) ||
      !std::isfinite(radius) || radius <= 0.0) {
    return std::nullopt;
  }
  const QRectF visibleImageRect = imageRect.intersected(visibleViewport);
  if (visibleImageRect.isEmpty()) {
    return std::nullopt;
  }

  const QPointF projected(
      imageRect.left() + sourcePoint.x() * imageRect.width() / sourceSize.width(),
      imageRect.top() + sourcePoint.y() * imageRect.height() / sourceSize.height());
  const qreal extent = highVisibilityGazeMarkerPaintExtent(radius);
  const auto clampAxis = [extent](qreal value, qreal low, qreal high) {
    const qreal insetLow = low + extent;
    const qreal insetHigh = high - extent;
    return insetLow <= insetHigh ? std::clamp(value, insetLow, insetHigh)
                                 : (low + high) * 0.5;
  };
  return QPointF(clampAxis(projected.x(), visibleImageRect.left(), visibleImageRect.right()),
                 clampAxis(projected.y(), visibleImageRect.top(), visibleImageRect.bottom()));
}

inline void drawMappedHighVisibilityGazeMarker(
    QPainter &painter,
    const QRectF &imageRect,
    const QRectF &visibleViewport,
    const QSize &sourceSize,
    const QPointF &sourcePoint,
    qreal radius = 13.0) {
  const std::optional<QPointF> center = mappedHighVisibilityGazeMarkerCenter(
      imageRect, visibleViewport, sourceSize, sourcePoint, radius);
  if (center) {
    drawHighVisibilityGazeMarker(painter, *center, radius);
  }
}

} // namespace etcap
