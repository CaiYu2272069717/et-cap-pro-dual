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
#include <QtWidgets/QLabel>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QVBoxLayout>

namespace {

constexpr auto kScreenPointSource = "qrc:/calibration-guide/ScreenPointPreparation.qml";
constexpr auto kPreparationInstruction = "注视屏幕上出现的圆点中心，直到圆点消失。";

QFont calibrationDialogFont() {
  QFont font(QStringLiteral("Noto Sans CJK SC"));
  font.setStyleHint(QFont::SansSerif);
  font.setPixelSize(15);
  return font;
}

}  // namespace

CalibrationPreparationDialog::CalibrationPreparationDialog(QWidget *parent)
    : QDialog(parent),
      animation_(new QQuickWidget(this)),
      instruction_(new QLabel(QString::fromUtf8(kPreparationInstruction), this)),
      startButton_(new QPushButton(QStringLiteral("开始"), this)) {
  setWindowTitle(QStringLiteral("校准准备"));
  setModal(true);
  setWindowModality(Qt::WindowModal);
  setWindowFlags(Qt::Window | Qt::WindowTitleHint | Qt::WindowMinMaxButtonsHint |
                 Qt::WindowCloseButtonHint);
  setFont(calibrationDialogFont());
  setFixedSize(608, 370);
  setStyleSheet(
      "QDialog, QLabel, QPushButton {"
      " font-family: 'Noto Sans CJK SC', 'Microsoft YaHei UI', 'Segoe UI'; }"
      "QDialog { background: #101010; }"
      "QLabel { color: #F2F2F2; }"
      "QPushButton { background: #D52B31; border: none; border-radius: 0px;"
      " color: #FFFFFF; font-size: 15px; font-weight: 600; }"
      "QPushButton:hover { background: #E23A40; }"
      "QPushButton:pressed { background: #B51F25; }");

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(20, 10, 20, 10);
  layout->setSpacing(8);

  animation_->setResizeMode(QQuickWidget::SizeRootObjectToView);
  animation_->setClearColor(QColor(QStringLiteral("#101010")));
  animation_->setFixedSize(448, 252);
  layout->addWidget(animation_, 0, Qt::AlignHCenter);

  instruction_->setAlignment(Qt::AlignHCenter);
  instruction_->setWordWrap(true);
  instruction_->setFixedHeight(34);
  instruction_->setStyleSheet(
      "font-size: 14px; background: transparent; border: none; padding: 0;");
  layout->addWidget(instruction_);

  startButton_->setObjectName(QStringLiteral("calibrationStartButton"));
  startButton_->setFixedSize(240, 40);
  layout->addWidget(startButton_, 0, Qt::AlignHCenter);
  connect(startButton_, &QPushButton::clicked, this, [this] {
    if (startHandler_ && startHandler_()) {
      accept();
    }
  });

  showScreenCalibrationPhase();
}

void CalibrationPreparationDialog::setStartHandler(std::function<bool()> handler) {
  startHandler_ = std::move(handler);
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
