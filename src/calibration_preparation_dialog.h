#pragma once

#include <functional>

#include <QtCore/QString>
#include <QtWidgets/QDialog>

class QEvent;
class QHideEvent;
class QLabel;
class QPushButton;
class QQuickWidget;
class QShowEvent;

// Owns only the presentation that appears immediately before screen-point
// calibration. The calibration workflow itself remains in AcquisitionPage.
class CalibrationPreparationDialog final : public QDialog {
public:
  explicit CalibrationPreparationDialog(QWidget *parent = nullptr);

  void setStartHandler(std::function<bool()> handler);
  [[nodiscard]] bool animationReady() const;
  void warmUp();
  void showScreenCalibrationPhaseForTest();
  [[nodiscard]] QString instructionForTest() const;
  [[nodiscard]] int windowChromeApplicationCountForTest() const noexcept;

protected:
  void changeEvent(QEvent *event) override;
  void hideEvent(QHideEvent *event) override;
  void showEvent(QShowEvent *event) override;

private:
  void applyWindowChrome();
  void setAnimationRunning(bool running, bool resetTimeline = false);
  void showScreenCalibrationPhase();

  std::function<bool()> startHandler_;
  QQuickWidget *animation_ = nullptr;
  QLabel *instruction_ = nullptr;
  QPushButton *startButton_ = nullptr;
  int windowChromeApplicationCount_ = 0;
};
