#include "dialog_theme.h"

#include "window_chrome.h"

#include <QtCore/QDir>
#include <QtCore/QEvent>
#include <QtCore/QFileInfo>
#include <QtCore/QObject>
#include <QtGui/QFont>
#include <QtWidgets/QApplication>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDialog>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QLineEdit>

namespace {

constexpr auto kThemeInstalledProperty = "_etcap_dialog_theme_installed";
constexpr auto kThemeAppliedProperty = "_etcap_dialog_theme_applied";
constexpr auto kChromeAppliedProperty = "_etcap_dark_window_chrome_applied";
constexpr auto kApplyingChromeProperty = "_etcap_applying_dialog_chrome";
constexpr int kDialogFontPixelSize = 15;

QString sharedDialogStyleSheet() {
  return QStringLiteral(R"(
    QDialog, QMessageBox, QFileDialog {
      background-color: #101011;
      color: #ededee;
    }
    QDialog QWidget {
      background-color: #101011;
      color: #ededee;
      font-size: 15px;
    }
    QDialog QLabel, QMessageBox QLabel, QFileDialog QLabel {
      background: transparent;
      color: #ededee;
      font-size: 15px;
    }
    QDialogButtonBox {
      background: transparent;
    }
    QPushButton {
      min-width: 72px;
      min-height: 32px;
      padding: 0 16px;
      background-color: #262629;
      color: #ededee;
      border: 1px solid #4a4a4f;
      border-radius: 0px;
      font-size: 15px;
      font-weight: 500;
    }
    QPushButton:hover, QPushButton:default {
      background-color: #ee2631;
      border-color: #ee2631;
      color: #ffffff;
    }
    QPushButton:pressed {
      background-color: #bd1e27;
      border-color: #bd1e27;
    }
    QPushButton:disabled {
      background-color: #1b1b1d;
      border-color: #303034;
      color: #77777c;
    }
    QToolButton {
      min-width: 28px;
      min-height: 28px;
      padding: 2px;
      background-color: transparent;
      color: #ededee;
      border: 1px solid transparent;
      border-radius: 0px;
    }
    QToolButton:hover, QToolButton:checked {
      background-color: #ee2631;
      border-color: #ee2631;
      color: #ffffff;
    }
    QLineEdit, QComboBox, QAbstractSpinBox {
      min-height: 32px;
      padding: 0 8px;
      background-color: #171719;
      color: #ededee;
      border: 1px solid #3b3b3f;
      border-radius: 0px;
      font-size: 15px;
      selection-background-color: #ee2631;
      selection-color: #ffffff;
    }
    QComboBox::drop-down {
      width: 28px;
      border: none;
    }
    QComboBox QAbstractItemView {
      background-color: #171719;
      color: #ededee;
      border: 1px solid #3b3b3f;
      selection-background-color: #ee2631;
      selection-color: #ffffff;
      outline: none;
    }
    QMenu {
      padding: 4px;
      background-color: #171719;
      color: #ededee;
      border: 1px solid #3b3b3f;
    }
    QMenu::item {
      padding: 7px 24px 7px 10px;
    }
    QMenu::item:selected {
      background-color: #ee2631;
      color: #ffffff;
    }
    QListView, QTreeView, QTableView {
      background-color: #171719;
      alternate-background-color: #1d1d20;
      color: #ededee;
      border: 1px solid #3b3b3f;
      border-radius: 0px;
      selection-background-color: #ee2631;
      selection-color: #ffffff;
      outline: none;
    }
    QHeaderView::section {
      min-height: 28px;
      padding: 0 8px;
      background-color: #262629;
      color: #ededee;
      border: none;
      border-right: 1px solid #3b3b3f;
      border-bottom: 1px solid #3b3b3f;
    }
    QScrollBar:vertical, QScrollBar:horizontal {
      background-color: #171719;
      border: none;
      margin: 0;
    }
    QScrollBar:vertical {
      width: 10px;
    }
    QScrollBar:horizontal {
      height: 10px;
    }
    QScrollBar::handle:vertical, QScrollBar::handle:horizontal {
      min-height: 24px;
      min-width: 24px;
      background-color: #4a4a4f;
      border-radius: 5px;
    }
    QScrollBar::handle:vertical:hover, QScrollBar::handle:horizontal:hover {
      background-color: #ee2631;
    }
    QScrollBar::add-line, QScrollBar::sub-line,
    QScrollBar::add-page, QScrollBar::sub-page {
      width: 0;
      height: 0;
      background: transparent;
      border: none;
    }
    QToolTip {
      padding: 5px 8px;
      background-color: #262629;
      color: #ededee;
      border: 1px solid #4a4a4f;
    }
  )");
}

void applyDialogChrome(QDialog *dialog) {
  if (dialog == nullptr || dialog->property(kApplyingChromeProperty).toBool()) {
    return;
  }
  dialog->setProperty(kApplyingChromeProperty, true);
  applyDarkRedWindowChrome(dialog);
  dialog->setProperty(kChromeAppliedProperty, true);
  dialog->setProperty(kApplyingChromeProperty, false);
}

class DialogThemeEventFilter final : public QObject {
public:
  explicit DialogThemeEventFilter(QObject *parent) : QObject(parent) {}

protected:
  bool eventFilter(QObject *watched, QEvent *event) override {
    auto *dialog = qobject_cast<QDialog *>(watched);
    if (dialog == nullptr) {
      return QObject::eventFilter(watched, event);
    }

    switch (event->type()) {
    case QEvent::Polish:
      applyApplicationDialogTheme(dialog);
      break;
    case QEvent::Show:
      applyApplicationDialogTheme(dialog);
      applyDialogChrome(dialog);
      break;
    case QEvent::WinIdChange:
    case QEvent::WindowStateChange:
      applyDialogChrome(dialog);
      break;
    default:
      break;
    }
    return QObject::eventFilter(watched, event);
  }
};

} // namespace

void installApplicationDialogTheme(QApplication &application) {
  if (application.property(kThemeInstalledProperty).toBool()) {
    return;
  }
  application.setProperty(kThemeInstalledProperty, true);
  application.installEventFilter(new DialogThemeEventFilter(&application));
}

void applyApplicationDialogTheme(QDialog *dialog) {
  if (dialog == nullptr || dialog->property(kThemeAppliedProperty).toBool()) {
    return;
  }
  dialog->setProperty(kThemeAppliedProperty, true);

  QFont font = QApplication::font();
  font.setPixelSize(kDialogFontPixelSize);
  dialog->setFont(font);

  if (dialog->styleSheet().trimmed().isEmpty()) {
    dialog->setStyleSheet(sharedDialogStyleSheet());
  }
}

void enableEditableLookInPath(QFileDialog *dialog, bool allowDirectFileSelect) {
  if (dialog == nullptr) {
    return;
  }
  auto *lookInCombo = dialog->findChild<QComboBox *>(QStringLiteral("lookInCombo"));
  if (lookInCombo == nullptr) {
    return;
  }
  lookInCombo->setEditable(true);
  lookInCombo->setInsertPolicy(QComboBox::NoInsert);
  lookInCombo->setFont(dialog->font());
  QLineEdit *edit = lookInCombo->lineEdit();
  if (edit == nullptr) {
    return;
  }
  edit->setFont(dialog->font());
  edit->setStyleSheet(QStringLiteral(
      "QLineEdit { font-size: 15px; padding: 0 6px; background: #171719; color: #ededee; border: none; }"));
  edit->setPlaceholderText(QStringLiteral("可自由输入或粘贴文件夹路径后按回车跳转"));
  edit->setText(QDir::toNativeSeparators(dialog->directory().absolutePath()));
  QObject::connect(dialog, &QFileDialog::directoryEntered, edit,
                   [edit](const QString &dir) {
                     edit->setText(QDir::toNativeSeparators(dir));
                   });
  QObject::connect(edit, &QLineEdit::returnPressed, dialog,
                   [dialog, edit, allowDirectFileSelect] {
                     QString raw = edit->text().trimmed();
                     if (raw.size() >= 2 && raw.startsWith(QLatin1Char('"')) &&
                         raw.endsWith(QLatin1Char('"'))) {
                       raw = raw.mid(1, raw.size() - 2).trimmed();
                     }
                     if (raw.isEmpty()) {
                       return;
                     }
                     const QFileInfo info(raw);
                     if (info.exists() && info.isDir()) {
                       dialog->setDirectory(info.absoluteFilePath());
                       edit->setText(QDir::toNativeSeparators(info.absoluteFilePath()));
                     } else if (allowDirectFileSelect && info.exists() && info.isFile()) {
                       dialog->setDirectory(info.absolutePath());
                       dialog->selectFile(info.fileName());
                       static_cast<QDialog *>(dialog)->accept();
                     }
                   });
}

void applyApplicationFileDialogTheme(QFileDialog *dialog) {
  if (dialog == nullptr) {
    return;
  }
  dialog->setOption(QFileDialog::DontUseNativeDialog, true);
  applyApplicationDialogTheme(dialog);
}

QString chooseApplicationDirectory(QWidget *parent, const QString &title,
                                   const QString &directory) {
  QFileDialog dialog(parent);
  applyApplicationFileDialogTheme(&dialog);
  dialog.setWindowTitle(title);
  dialog.setDirectory(directory);
  dialog.setAcceptMode(QFileDialog::AcceptOpen);
  dialog.setFileMode(QFileDialog::Directory);
  dialog.setOption(QFileDialog::ShowDirsOnly, true);
  dialog.setLabelText(QFileDialog::LookIn, QStringLiteral("位置："));
  dialog.setLabelText(QFileDialog::FileName, QStringLiteral("文件夹："));
  dialog.setLabelText(QFileDialog::FileType, QStringLiteral("类型："));
  dialog.setLabelText(QFileDialog::Accept, QStringLiteral("选择"));
  dialog.setLabelText(QFileDialog::Reject, QStringLiteral("取消"));
  enableEditableLookInPath(&dialog, false);
  if (dialog.exec() != QDialog::Accepted) {
    return {};
  }
  const QStringList selected = dialog.selectedFiles();
  return selected.isEmpty() ? QString() : selected.front();
}

QString chooseApplicationOpenFile(QWidget *parent, const QString &title,
                                  const QString &directory,
                                  const QString &nameFilter) {
  QFileDialog dialog(parent);
  applyApplicationFileDialogTheme(&dialog);
  dialog.setWindowTitle(title);
  dialog.setDirectory(directory);
  dialog.setNameFilter(nameFilter);
  dialog.setAcceptMode(QFileDialog::AcceptOpen);
  dialog.setFileMode(QFileDialog::ExistingFile);
  dialog.setLabelText(QFileDialog::LookIn, QStringLiteral("位置："));
  dialog.setLabelText(QFileDialog::FileName, QStringLiteral("文件名："));
  dialog.setLabelText(QFileDialog::FileType, QStringLiteral("文件类型："));
  dialog.setLabelText(QFileDialog::Accept, QStringLiteral("打开"));
  dialog.setLabelText(QFileDialog::Reject, QStringLiteral("取消"));
  enableEditableLookInPath(&dialog, true);
  if (dialog.exec() != QDialog::Accepted) {
    return {};
  }
  const QStringList selected = dialog.selectedFiles();
  return selected.isEmpty() ? QString() : selected.front();
}
