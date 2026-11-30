#pragma once

#include <functional>

#include <QtCore/QPointF>
#include <QtWidgets/QWidget>

class QScreen;
class QCloseEvent;
class QKeyEvent;
class QPaintEvent;

class CalibrationTargetWindow final : public QWidget {
public:
  explicit CalibrationTargetWindow(QWidget *parent = nullptr);

  void begin(QScreen *screen);
  void showPoint(int pointIndex, const QPointF &normalized);
  void showGap();
  void showProgress(int completedCount);
  void finish();
  void setCancelledCallback(std::function<void()> callback);

protected:
  void closeEvent(QCloseEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;
  void paintEvent(QPaintEvent *event) override;

private:
  std::function<void()> cancelledCallback_;
  QPointF normalizedPoint_{0.5, 0.5};
  int pointIndex_ = 1;
  int completedCount_ = 0;
  bool pointVisible_ = false;
  bool suppressCancelledCallback_ = false;
};
