#include "calibration_preparation_dialog.h"

#include "window_chrome.h"

#include <QtCore/QEvent>
#include <QtCore/QUrl>
#include <QtGui/QColor>
#include <QtGui/QFont>
#include <QtGui/QHideEvent>
#include <QtGui/QShowEvent>
#include <QtQuick/QQuickItem>
#include <QtQuickWidgets/QQuickWidget>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QVBoxLayout>

namespace {

constexpr auto kScreenPointSource = "qrc:/calibration-guide/ScreenPointPreparation.qml";
constexpr auto kScreenPreparationInstruction = "注视屏幕上出现的圆点中心，直到圆点消失。";
constexpr auto kRealWorldPreparationInstruction =
    "让被试注视真实世界中的标定圆点卡片；单点完成后由实验人员确认进入下一点或手动结束校准（至少 6 点）。";

QFont calibrationDialogFont() {
  QFont font(QStringLiteral("Noto Sans CJK SC"));
  font.setStyleHint(QFont::SansSerif);
  font.setPixelSize(15);
  return font;
}

}  // namespace

CalibrationPreparationDialog::CalibrationPreparationDialog(QWidget *parent)
    : QDialog(parent),
      screenModeButton_(new QPushButton(QStringLiteral("屏幕校准"), this)),
      realWorldModeButton_(new QPushButton(QStringLiteral("真实世界校准"), this)),
      animation_(new QQuickWidget(this)),
      instruction_(new QLabel(QString::fromUtf8(kScreenPreparationInstruction), this)),
      startButton_(new QPushButton(QStringLiteral("开始"), this)) {
  setWindowTitle(QStringLiteral("校准模式选择"));
  setModal(true);
  setWindowModality(Qt::WindowModal);
  setWindowFlags(Qt::Window | Qt::WindowTitleHint | Qt::WindowMinMaxButtonsHint |
                 Qt::WindowCloseButtonHint);
  setFont(calibrationDialogFont());
  setFixedSize(624, 434);
  setStyleSheet(
      "QDialog, QLabel, QPushButton {"
      " font-family: 'Noto Sans CJK SC', 'Microsoft YaHei UI', 'Segoe UI'; }"
      "QDialog { background: #101010; }"
      "QLabel { color: #F2F2F2; }"
      "QPushButton#calibrationModeButton {"
      " background: #1B1B1F; border: 1px solid #38383E; border-radius: 0px;"
      " color: #C8C8CE; font-size: 14px; font-weight: 500; }"
      "QPushButton#calibrationModeButton:hover {"
      " background: #24242A; color: #FFFFFF; }"
      "QPushButton#calibrationModeButton:checked {"
      " background: #2A1416; border: 1px solid #D52B31; color: #FFFFFF; font-weight: 600; }"
      "QPushButton#calibrationStartButton {"
      " background: #D52B31; border: none; border-radius: 0px;"
      " color: #FFFFFF; font-size: 15px; font-weight: 600; }"
      "QPushButton#calibrationStartButton:hover { background: #E23A40; }"
      "QPushButton#calibrationStartButton:pressed { background: #B51F25; }");

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(24, 14, 24, 16);
  layout->setSpacing(10);

  auto *modeRow = new QHBoxLayout();
  modeRow->setSpacing(12);
  screenModeButton_->setObjectName(QStringLiteral("calibrationModeButton"));
  screenModeButton_->setCheckable(true);
  screenModeButton_->setFixedHeight(38);
  realWorldModeButton_->setObjectName(QStringLiteral("calibrationModeButton"));
  realWorldModeButton_->setCheckable(true);
  realWorldModeButton_->setFixedHeight(38);
  modeRow->addWidget(screenModeButton_, 1);
  modeRow->addWidget(realWorldModeButton_, 1);
  layout->addLayout(modeRow);

  connect(screenModeButton_, &QPushButton::clicked, this, [this] {
    setSelectedMode(CalibrationMode::Screen);
  });
  connect(realWorldModeButton_, &QPushButton::clicked, this, [this] {
    setSelectedMode(CalibrationMode::RealWorld);
  });

  animation_->setResizeMode(QQuickWidget::SizeRootObjectToView);
  animation_->setClearColor(QColor(QStringLiteral("#101010")));
  animation_->setFixedSize(448, 252);
  layout->addWidget(animation_, 0, Qt::AlignHCenter);

  instruction_->setAlignment(Qt::AlignHCenter | Qt::AlignVCenter);
  instruction_->setWordWrap(true);
  instruction_->setFixedHeight(44);
  instruction_->setStyleSheet(
      "font-size: 13px; background: transparent; border: none; padding: 0;");
  layout->addWidget(instruction_);

  startButton_->setObjectName(QStringLiteral("calibrationStartButton"));
  startButton_->setFixedSize(240, 40);
  layout->addWidget(startButton_, 0, Qt::AlignHCenter);
  connect(startButton_, &QPushButton::clicked, this, [this] {
    if (startHandler_ && startHandler_(selectedMode_)) {
      accept();
    }
  });

  showScreenCalibrationPhase();
  updateModePresentation();
}

void CalibrationPreparationDialog::setStartHandler(
    std::function<bool(CalibrationMode)> handler) {
  startHandler_ = std::move(handler);
}

CalibrationMode CalibrationPreparationDialog::selectedMode() const noexcept {
  return selectedMode_;
}

void CalibrationPreparationDialog::setSelectedMode(CalibrationMode mode) {
  selectedMode_ = mode;
  updateModePresentation();
}

bool CalibrationPreparationDialog::animationReady() const {
  return animation_->status() == QQuickWidget::Ready;
}

void CalibrationPreparationDialog::warmUp() {
  winId();
  animation_->grabFramebuffer();
  applyWindowChrome();
}

void CalibrationPreparationDialog::showScreenCalibrationPhaseForTest() {
  setSelectedMode(CalibrationMode::Screen);
  showScreenCalibrationPhase();
}

QString CalibrationPreparationDialog::instructionForTest() const {
  return instruction_->text();
}

int CalibrationPreparationDialog::windowChromeApplicationCountForTest() const noexcept {
  return windowChromeApplicationCount_;
}

void CalibrationPreparationDialog::changeEvent(QEvent *event) {
  QDialog::changeEvent(event);
  if (event->type() == QEvent::WindowStateChange) {
    applyWindowChrome();
  }
}

void CalibrationPreparationDialog::hideEvent(QHideEvent *event) {
  setAnimationRunning(false);
  QDialog::hideEvent(event);
}

void CalibrationPreparationDialog::showEvent(QShowEvent *event) {
  QDialog::showEvent(event);
  applyWindowChrome();
  QMetaObject::invokeMethod(this, [this] { applyWindowChrome(); },
                            Qt::QueuedConnection);
  showScreenCalibrationPhase();
  updateModePresentation();
  setAnimationRunning(true, true);
}

void CalibrationPreparationDialog::applyWindowChrome() {
  applyDarkRedWindowChrome(this);
  ++windowChromeApplicationCount_;
}

void CalibrationPreparationDialog::setAnimationRunning(bool running,
                                                       bool resetTimeline) {
  QQuickItem *root = animation_->rootObject();
  if (root == nullptr) {
    return;
  }
  if (resetTimeline) {
    root->setProperty("animationRunning", false);
    root->setProperty("timelineMs", 0.0);
  }
  root->setProperty("animationRunning", running);
}

void CalibrationPreparationDialog::showScreenCalibrationPhase() {
  animation_->setSource(QUrl(QString::fromLatin1(kScreenPointSource)));
}

void CalibrationPreparationDialog::updateModePresentation() {
  const bool screenMode = selectedMode_ == CalibrationMode::Screen;
  screenModeButton_->setChecked(screenMode);
  realWorldModeButton_->setChecked(!screenMode);
  instruction_->setText(QString::fromUtf8(
      screenMode ? kScreenPreparationInstruction
                 : kRealWorldPreparationInstruction));
  startButton_->setText(screenMode ? QStringLiteral("开始屏幕校准")
                                   : QStringLiteral("开始真实世界校准"));
}
