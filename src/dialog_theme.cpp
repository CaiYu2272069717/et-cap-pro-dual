#include "dialog_theme.h"

#include "window_chrome.h"

#include <QtCore/QDir>
#include <QtCore/QEvent>
#include <QtCore/QFileInfo>
#include <QtCore/QObject>
#include <QtGui/QFont>
#include <QtGui/QIcon>
#include <QtGui/QKeySequence>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPixmap>
#include <QtGui/QShortcut>
#include <QtWidgets/QApplication>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDialog>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QToolButton>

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
      min-width: 30px;
      min-height: 30px;
      padding: 3px;
      background-color: #1c1c20;
      color: #ededee;
      border: 1px solid #35353c;
      border-radius: 2px;
    }
    QToolButton:hover, QToolButton:checked {
      background-color: #ee2631;
      border-color: #ee2631;
      color: #ffffff;
    }
    QToolButton:disabled {
      background-color: #141416;
      border-color: #252529;
      color: #55555b;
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

enum class FileDialogNavIcon {
  Back,
  Forward,
  ToParent,
  NewFolder,
  ListMode,
  DetailMode,
};

QPixmap renderFileDialogNavPixmap(FileDialogNavIcon kind, const QColor &strokeColor) {
  constexpr int kSize = 36;
  QPixmap pixmap(kSize, kSize);
  pixmap.setDevicePixelRatio(2.0);
  pixmap.fill(Qt::transparent);

  QPainter painter(&pixmap);
  painter.setRenderHint(QPainter::Antialiasing, true);
  QPen pen(strokeColor, 1.75, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
  painter.setPen(pen);
  painter.setBrush(Qt::NoBrush);

  switch (kind) {
  case FileDialogNavIcon::Back: {
    painter.drawLine(QPointF(14.0, 9.0), QPointF(4.5, 9.0));
    QPainterPath head;
    head.moveTo(8.5, 5.0);
    head.lineTo(4.2, 9.0);
    head.lineTo(8.5, 13.0);
    painter.drawPath(head);
    break;
  }
  case FileDialogNavIcon::Forward: {
    painter.drawLine(QPointF(4.0, 9.0), QPointF(13.5, 9.0));
    QPainterPath head;
    head.moveTo(9.5, 5.0);
    head.lineTo(13.8, 9.0);
    head.lineTo(9.5, 13.0);
    painter.drawPath(head);
    break;
  }
  case FileDialogNavIcon::ToParent: {
    painter.drawLine(QPointF(9.0, 14.0), QPointF(9.0, 4.5));
    QPainterPath head;
    head.moveTo(5.0, 8.5);
    head.lineTo(9.0, 4.2);
    head.lineTo(13.0, 8.5);
    painter.drawPath(head);
    break;
  }
  case FileDialogNavIcon::NewFolder: {
    QPainterPath folder;
    folder.moveTo(2.5, 5.0);
    folder.lineTo(7.0, 5.0);
    folder.lineTo(8.5, 6.8);
    folder.lineTo(15.5, 6.8);
    folder.lineTo(15.5, 13.5);
    folder.lineTo(2.5, 13.5);
    folder.closeSubpath();
    painter.drawPath(folder);
    painter.drawLine(QPointF(9.0, 8.4), QPointF(9.0, 12.0));
    painter.drawLine(QPointF(7.2, 10.2), QPointF(10.8, 10.2));
    break;
  }
  case FileDialogNavIcon::ListMode: {
    for (qreal y : {5.2, 9.0, 12.8}) {
      painter.drawPoint(QPointF(4.0, y));
      painter.drawLine(QPointF(6.8, y), QPointF(14.5, y));
    }
    break;
  }
  case FileDialogNavIcon::DetailMode: {
    painter.drawRect(QRectF(3.2, 4.0, 11.6, 10.0));
    painter.drawLine(QPointF(3.2, 7.2), QPointF(14.8, 7.2));
    painter.drawLine(QPointF(3.2, 10.6), QPointF(14.8, 10.6));
    painter.drawLine(QPointF(8.2, 4.0), QPointF(8.2, 14.0));
    break;
  }
  }
  return pixmap;
}

QIcon createFileDialogNavIcon(FileDialogNavIcon kind) {
  QIcon icon;
  icon.addPixmap(renderFileDialogNavPixmap(kind, QColor("#ededee")),
                 QIcon::Normal, QIcon::Off);
  icon.addPixmap(renderFileDialogNavPixmap(kind, QColor("#ffffff")),
                 QIcon::Active, QIcon::Off);
  icon.addPixmap(renderFileDialogNavPixmap(kind, QColor("#ffffff")),
                 QIcon::Normal, QIcon::On);
  icon.addPixmap(renderFileDialogNavPixmap(kind, QColor("#55555b")),
                 QIcon::Disabled, QIcon::Off);
  return icon;
}

void enhanceFileDialogNavigationButtons(QFileDialog *dialog) {
  if (dialog == nullptr ||
      dialog->property("_etcap_file_dialog_nav_enhanced").toBool()) {
    return;
  }
  dialog->setProperty("_etcap_file_dialog_nav_enhanced", true);

  auto *backBtn = dialog->findChild<QToolButton *>(QStringLiteral("backButton"));
  auto *forwardBtn = dialog->findChild<QToolButton *>(QStringLiteral("forwardButton"));
  auto *upBtn = dialog->findChild<QToolButton *>(QStringLiteral("toParentButton"));
  auto *newFolderBtn = dialog->findChild<QToolButton *>(QStringLiteral("newFolderButton"));
  auto *listBtn = dialog->findChild<QToolButton *>(QStringLiteral("listModeButton"));
  auto *detailBtn = dialog->findChild<QToolButton *>(QStringLiteral("detailModeButton"));

  const auto configureBtn = [](QToolButton *btn, FileDialogNavIcon kind,
                               const QString &tooltip) {
    if (btn == nullptr) {
      return;
    }
    btn->setIcon(createFileDialogNavIcon(kind));
    btn->setIconSize(QSize(18, 18));
    btn->setToolTip(tooltip);
    btn->setCursor(Qt::PointingHandCursor);
    btn->setVisible(true);
  };

  configureBtn(backBtn, FileDialogNavIcon::Back, QStringLiteral("后退 (Alt+←)"));
  configureBtn(forwardBtn, FileDialogNavIcon::Forward, QStringLiteral("前进 (Alt+→)"));
  configureBtn(upBtn, FileDialogNavIcon::ToParent, QStringLiteral("返回上一级 (Alt+↑)"));
  configureBtn(newFolderBtn, FileDialogNavIcon::NewFolder, QStringLiteral("新建文件夹"));
  configureBtn(listBtn, FileDialogNavIcon::ListMode, QStringLiteral("列表视图"));
  configureBtn(detailBtn, FileDialogNavIcon::DetailMode, QStringLiteral("详细信息"));

  // Move Back / Forward / Up-to-Parent to the top-left of the dialog (before "位置：")
  // matching standard Windows File Explorer navigation layout.
  if (auto *grid = qobject_cast<QGridLayout *>(dialog->layout());
      grid != nullptr && (backBtn != nullptr || upBtn != nullptr)) {
    auto *lookInLabel = dialog->findChild<QLabel *>(QStringLiteral("lookInLabel"));
    if (lookInLabel != nullptr) {
      int labelRow = -1;
      int labelCol = -1;
      int rowSpan = 1;
      int colSpan = 1;
      const int labelIndex = grid->indexOf(lookInLabel);
      if (labelIndex >= 0) {
        grid->getItemPosition(labelIndex, &labelRow, &labelCol, &rowSpan, &colSpan);
        grid->takeAt(labelIndex);
        auto *topLeftNav = new QHBoxLayout();
        topLeftNav->setContentsMargins(0, 0, 6, 0);
        topLeftNav->setSpacing(4);
        if (backBtn != nullptr) {
          topLeftNav->addWidget(backBtn);
        }
        if (forwardBtn != nullptr) {
          topLeftNav->addWidget(forwardBtn);
        }
        if (upBtn != nullptr) {
          topLeftNav->addWidget(upBtn);
        }
        topLeftNav->addSpacing(6);
        topLeftNav->addWidget(lookInLabel);
        grid->addLayout(topLeftNav, labelRow, labelCol, rowSpan, colSpan);
      }
    }
  }

  // Standard keyboard navigation shortcuts (Alt+Up / Alt+Left / Alt+Right).
  if (upBtn != nullptr) {
    auto *upShortcut = new QShortcut(QKeySequence(Qt::ALT | Qt::Key_Up), dialog);
    QObject::connect(upShortcut, &QShortcut::activated, upBtn, [upBtn] {
      if (upBtn->isEnabled()) {
        upBtn->click();
      }
    });
  }
  if (backBtn != nullptr) {
    auto *backShortcut = new QShortcut(QKeySequence(Qt::ALT | Qt::Key_Left), dialog);
    QObject::connect(backShortcut, &QShortcut::activated, backBtn, [backBtn] {
      if (backBtn->isEnabled()) {
        backBtn->click();
      }
    });
  }
  if (forwardBtn != nullptr) {
    auto *fwdShortcut = new QShortcut(QKeySequence(Qt::ALT | Qt::Key_Right), dialog);
    QObject::connect(fwdShortcut, &QShortcut::activated, forwardBtn, [forwardBtn] {
      if (forwardBtn->isEnabled()) {
        forwardBtn->click();
      }
    });
  }
}

void applyApplicationFileDialogTheme(QFileDialog *dialog) {
  if (dialog == nullptr) {
    return;
  }
  dialog->setOption(QFileDialog::DontUseNativeDialog, true);
  applyApplicationDialogTheme(dialog);
  enhanceFileDialogNavigationButtons(dialog);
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
