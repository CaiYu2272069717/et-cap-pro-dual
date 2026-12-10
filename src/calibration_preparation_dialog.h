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

enum class CalibrationMode {
  Screen,
  RealWorld,
};

// Owns the calibration mode selection & preparation dialog that appears
// immediately after entering the subject ID. The calibration workflow itself
// remains in AcquisitionPage.
class CalibrationPreparationDialog final : public QDialog {
public:
  explicit CalibrationPreparationDialog(QWidget *parent = nullptr);

  void setStartHandler(std::function<bool(CalibrationMode)> handler);
  [[nodiscard]] CalibrationMode selectedMode() const noexcept;
  void setSelectedMode(CalibrationMode mode);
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
  void updateModePresentation();

  std::function<bool(CalibrationMode)> startHandler_;
  CalibrationMode selectedMode_ = CalibrationMode::Screen;
  QPushButton *screenModeButton_ = nullptr;
  QPushButton *realWorldModeButton_ = nullptr;
  QQuickWidget *animation_ = nullptr;
  QLabel *instruction_ = nullptr;
  QPushButton *startButton_ = nullptr;
  int windowChromeApplicationCount_ = 0;
};
