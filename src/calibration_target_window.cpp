#include "calibration_target_window.h"

#include "calibration_targets.h"

#include <algorithm>

#include <QtGui/QCloseEvent>
#include <QtGui/QKeyEvent>
#include <QtGui/QPainter>
#include <QtGui/QScreen>
#include <QtGui/QWindow>

CalibrationTargetWindow::CalibrationTargetWindow(QWidget *parent) : QWidget(parent) {
  setWindowTitle(QStringLiteral("XDCLAB Eye Tracking Screen Calibration"));
  setFocusPolicy(Qt::StrongFocus);
}

void CalibrationTargetWindow::begin(QScreen *screen) {
  pointVisible_ = false;
  if (screen != nullptr) {
    winId();
    if (windowHandle() != nullptr) {
      windowHandle()->setScreen(screen);
    }
    setGeometry(screen->geometry());
  }
  showFullScreen();
  raise();
  activateWindow();
}

void CalibrationTargetWindow::showPoint(int pointIndex, const QPointF &normalized) {
  pointIndex_ = std::clamp(pointIndex, 1, etcap::kCalibrationPointCount);
  normalizedPoint_ = QPointF(std::clamp(normalized.x(), 0.0, 1.0),
                             std::clamp(normalized.y(), 0.0, 1.0));
  pointVisible_ = true;
  update();
}

void CalibrationTargetWindow::showGap() {
  pointVisible_ = false;
  update();
}

void CalibrationTargetWindow::showProgress(int completedCount) {
  completedCount_ = std::clamp(completedCount, 0, etcap::kCalibrationPointCount);
  update();
}

void CalibrationTargetWindow::finish() {
  suppressCancelledCallback_ = true;
  close();
  suppressCancelledCallback_ = false;
}

void CalibrationTargetWindow::setCancelledCallback(std::function<void()> callback) {
  cancelledCallback_ = std::move(callback);
}

void CalibrationTargetWindow::closeEvent(QCloseEvent *event) {
  QWidget::closeEvent(event);
  if (!suppressCancelledCallback_ && cancelledCallback_) {
    cancelledCallback_();
  }
}

void CalibrationTargetWindow::keyPressEvent(QKeyEvent *event) {
  if (event->key() == Qt::Key_Escape) {
    close();
    return;
  }
  if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
    event->accept();
    return;
  }
  QWidget::keyPressEvent(event);
}

void CalibrationTargetWindow::paintEvent(QPaintEvent *) {
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.fillRect(rect(), QColor(etcap::kCalibrationMarkerBackgroundColor));
  if (!pointVisible_) {
    return;
  }
  const QPointF center(normalizedPoint_.x() * width(), normalizedPoint_.y() * height());
  const double baseRadius =
      etcap::kCalibrationMarkerBaseRadiusScreenScale * std::min(width(), height());
  painter.setPen(Qt::NoPen);
  painter.setBrush(QColor(etcap::kCalibrationMarkerRingColor));
  painter.drawEllipse(center, baseRadius * etcap::kCalibrationMarkerOuterRadiusScale,
                      baseRadius * etcap::kCalibrationMarkerOuterRadiusScale);
  painter.setBrush(QColor(etcap::kCalibrationMarkerBackgroundColor));
  painter.drawEllipse(center, baseRadius * etcap::kCalibrationMarkerCutoutRadiusScale,
                      baseRadius * etcap::kCalibrationMarkerCutoutRadiusScale);
  painter.setBrush(QColor(etcap::kCalibrationMarkerCenterColor));
  painter.drawEllipse(center, baseRadius * etcap::kCalibrationMarkerDotRadiusScale,
                      baseRadius * etcap::kCalibrationMarkerDotRadiusScale);
}
