#include "dialog_theme.h"

#include <QtGui/QFont>
#include <QtWidgets/QApplication>
#include <QtWidgets/QDialog>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QToolButton>

#include <cstdlib>
#include <iostream>

namespace {

void require(bool condition, const char *message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}

void showAndProcess(QDialog *dialog) {
  dialog->show();
  QApplication::processEvents();
}

} // namespace

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  QFont appFont(QStringLiteral("Noto Sans CJK SC"));
  appFont.setPixelSize(24);
  app.setFont(appFont);
  installApplicationDialogTheme(app);

  QMessageBox message(QMessageBox::Information, QStringLiteral("提示"),
                      QStringLiteral("测试消息"), QMessageBox::Ok);
  showAndProcess(&message);
  require(message.property("_etcap_dialog_theme_applied").toBool(),
          "message box must receive the shared dialog theme");
  require(message.property("_etcap_dark_window_chrome_applied").toBool(),
          "message box must receive the shared native title bar");
  require(message.font().family() == app.font().family(),
          "dialog font family must match the application font");
  require(message.font().pixelSize() == 15,
          "dialog font must use the compact 15 px interface size");
  require(message.styleSheet().contains(QStringLiteral("#101011")) &&
              message.styleSheet().contains(QStringLiteral("#ee2631")),
          "message box must use the dark surface and red accent");
  message.close();

  QFileDialog fileDialog;
  applyApplicationFileDialogTheme(&fileDialog);
  showAndProcess(&fileDialog);
  require(fileDialog.testOption(QFileDialog::DontUseNativeDialog),
          "file dialogs must stay inside the application chrome");
  require(fileDialog.property("_etcap_dialog_theme_applied").toBool(),
          "file dialog must receive the shared dialog theme");
  require(fileDialog.property("_etcap_dark_window_chrome_applied").toBool(),
          "file dialog must receive the shared native title bar");
  const auto *fileDialogToolButton = fileDialog.findChild<QToolButton *>();
  require(fileDialogToolButton != nullptr && fileDialogToolButton->font().pixelSize() == 15,
          "file dialog child controls must use the compact interface font size");
  const auto *backBtn = fileDialog.findChild<QToolButton *>(QStringLiteral("backButton"));
  const auto *upBtn = fileDialog.findChild<QToolButton *>(QStringLiteral("toParentButton"));
  require(backBtn != nullptr && !backBtn->icon().isNull() && backBtn->isVisible(),
          "file dialog must expose a visible high-contrast Back arrow button");
  require(upBtn != nullptr && !upBtn->icon().isNull() && upBtn->isVisible(),
          "file dialog must expose a visible high-contrast Up-to-Parent arrow button");
  require(upBtn->geometry().left() < fileDialog.width() / 2,
          "Up-to-Parent navigation arrow must sit on the top-left toolbar side");
  fileDialog.close();

  QDialog customDialog;
  const QString customStyle = QStringLiteral("QDialog { background: #123456; }");
  customDialog.setStyleSheet(customStyle);
  showAndProcess(&customDialog);
  require(customDialog.styleSheet() == customStyle,
          "a custom dialog must keep its specialized body style");
  require(customDialog.property("_etcap_dark_window_chrome_applied").toBool(),
          "a custom dialog must still receive the shared native title bar");
  customDialog.close();
  return 0;
}
