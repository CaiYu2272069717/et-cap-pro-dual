#pragma once

#include <vector>

#include <QtCore/QEvent>
#include <QtCore/QFileInfo>
#include <QtCore/QString>
#include <QtCore/QUrl>
#include <QtGui/QDesktopServices>
#include <QtGui/QGuiApplication>
#include <QtGui/QImage>
#include <QtGui/QPixmap>
#include <QtGui/QScreen>
#include <QtGui/QTextDocument>
#include <QtGui/QTextOption>
#include <QtWidgets/QDialog>
#include <QtWidgets/QFrame>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QVBoxLayout>

namespace etcap {

struct RecordedChannelSummary {
  QString label;
  quint64 frames = 0;
};

struct RecordingCompletionSummary {
  qint64 durationMs = 0;
  std::vector<RecordedChannelSummary> channels;
  QString savedPath;
  QString folderPath;
  bool incomplete = false;
  QString warningSummary;
};

namespace session_completion_detail {

inline QDialog *makeDialog(QWidget *parent, const QString &title,
                           const QString &name) {
  auto *dialog = new QDialog(parent, Qt::Dialog | Qt::WindowTitleHint |
                                        Qt::WindowSystemMenuHint | Qt::WindowCloseButtonHint);
  dialog->setObjectName(name);
  dialog->setWindowTitle(title + QStringLiteral(" - XDCLAB Eye Tracking"));
  dialog->setAccessibleName(title);
  dialog->setWindowModality(Qt::NonModal);
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  dialog->setAttribute(Qt::WA_ShowWithoutActivating);
  dialog->setStyleSheet(QStringLiteral(R"(
    QDialog { background-color: #171719; }
    QWidget {
      background-color: #171719; color: #ededee;
      font-family: "Noto Sans CJK SC", "Microsoft YaHei UI"; font-size: 15px;
    }
    QLabel, QWidget#recordingFrameCounts { background: transparent; }
    QLabel[reportRole="title"] { color: #f2f2f5; font-size: 24px; font-weight: 600; }
    QLabel[reportRole="caption"] { color: #b9b9c0; font-size: 13px; }
    QLabel[reportRole="duration"], QLabel[reportRole="count"] { font-family: "Consolas"; }
    QLabel[reportRole="duration"] { color: #f7f7fa; font-size: 34px; }
    QLabel[reportRole="count"] { font-size: 16px; }
    QLabel[reportRole="error"] { color: #ff9ba0; font-size: 13px; }
    QLabel[reportRole="incompleteTitle"] { color: #ff7b82; font-size: 24px; font-weight: 600; }
    QFrame#recordingIncompleteBanner {
      background-color: #2c191c; border: 1px solid #b53a44; border-radius: 6px;
    }
    QLabel#recordingIncompleteWarning { color: #ffd4d7; font-size: 13px; }
    QFrame#recordingMetrics { background-color: #202023; border: 1px solid #3b3b3f; border-radius: 6px; }
    QFrame#reportTitleAccent { background-color: #ee2631; }
    QFrame#reportMetricRule { background-color: #3b3b3f; }
    QScrollArea#calibrationReportViewport {
      background-color: #101010; border: 1px solid #38383d; border-radius: 2px;
    }
    QScrollArea#calibrationReportViewport:focus { border-color: #d7d7df; }
    QLabel#calibrationReportImage, QWidget#calibrationReportCanvas { background-color: #101010; }
    QWidget#recordingReportContent { background: transparent; }
    QScrollArea#recordingReportBody { border: 1px solid transparent; }
    QScrollArea#recordingReportBody:focus { border-color: #909097; }
    QPlainTextEdit#recordingSavedPath {
      background-color: #111113; border: 1px solid #3b3b3f; border-radius: 3px;
      font-size: 14px; padding: 8px 10px;
      selection-background-color: #a92331; selection-color: #ffffff;
    }
    QPlainTextEdit#recordingSavedPath:focus { border-color: #d7d7df; }
    QPushButton {
      background-color: #262629; border: 1px solid #4a4a4f; border-radius: 3px;
      min-width: 64px; min-height: 34px; padding: 0 16px;
    }
    QPushButton:hover, QPushButton:checked { background-color: #35353a; }
    QPushButton:pressed { background-color: #1a1a1d; }
    QPushButton#recordingOpenFolderButton { background-color: #ad2732; border-color: #cf444f; color: #ffffff; }
    QPushButton#recordingOpenFolderButton:hover { background-color: #bf303d; }
    QPushButton#recordingOpenFolderButton:pressed { background-color: #8f1f29; }
    QPushButton#recordingOpenFolderButton:disabled { background-color: #232326; border-color: #3b3b3f; color: #9a9aa1; }
    QPushButton:focus, QPushButton#recordingOpenFolderButton:focus { border-color: #f2f2f5; }
    QScrollBar:vertical { width: 10px; }
    QScrollBar:horizontal { height: 10px; }
    QScrollBar:vertical, QScrollBar:horizontal { background-color: #171719; border: none; margin: 0; }
    QScrollBar::handle { background-color: #626269; min-width: 24px; min-height: 24px; border-radius: 5px; }
    QScrollBar::handle:hover { background-color: #b6b6be; }
    QScrollBar::add-line, QScrollBar::sub-line, QScrollBar::add-page, QScrollBar::sub-page {
      width: 0; height: 0; background: transparent; border: none;
    }
  )"));
  return dialog;
}

inline QLabel *textLabel(QWidget *parent, const QString &text, const char *role = nullptr) {
  auto *label = new QLabel(text, parent);
  label->setTextFormat(Qt::PlainText);
  if (role != nullptr) {
    label->setProperty("reportRole", QString::fromLatin1(role));
  }
  return label;
}

inline QPushButton *actionButton(QDialog *dialog, const QString &text, const QString &name) {
  auto *button = new QPushButton(text, dialog);
  button->setObjectName(name);
  button->setCursor(Qt::PointingHandCursor);
  return button;
}

inline QPushButton *closeButton(QDialog *dialog) {
  auto *button = actionButton(dialog, QStringLiteral("关闭"), QStringLiteral("reportCloseButton"));
  QObject::connect(button, &QPushButton::clicked, dialog, &QDialog::reject);
  return button;
}

inline QRect reportWorkArea(QWidget *parent) {
  const QScreen *screen = parent != nullptr ? parent->window()->screen() : QGuiApplication::primaryScreen();
  const QRect available = screen != nullptr ? screen->availableGeometry() : QRect(0, 0, 1024, 768);
  // Leave room for the native title bar, resize frame and taskbar.
  return available.adjusted(12, 12, -24, -52);
}

inline void placeReport(QDialog *dialog, QWidget *parent, const QRect &area,
                        const QSize &preferred) {
  dialog->resize(preferred.boundedTo(area.size()));
  const QPoint center = parent != nullptr && parent->isVisible()
                            ? parent->window()->frameGeometry().center()
                            : area.center();
  const int lastX = qMax(area.left(), area.right() + 1 - dialog->width());
  const int lastY = qMax(area.top(), area.bottom() + 1 - dialog->height());
  dialog->move(qBound(area.left(), center.x() - dialog->width() / 2, lastX),
               qBound(area.top(), center.y() - dialog->height() / 2, lastY));
}

class ReportImageLabel final : public QLabel {
public:
  ReportImageLabel(const QImage &image, QWidget *parent)
      : QLabel(parent), original_(QPixmap::fromImage(image)) {
    setObjectName(QStringLiteral("calibrationReportImage"));
    setAccessibleName(QStringLiteral("校准映射误差报告图"));
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    setMinimumSize(1, 1);
    setAlignment(Qt::AlignCenter);
    setTextFormat(Qt::PlainText);
    if (original_.isNull()) {
      setText(QStringLiteral("校准报告图无法显示。"));
      setAccessibleName(text());
    } else {
      setPixmap(original_);
    }
  }

  QSize originalSize() const { return original_.deviceIndependentSize().toSize(); }

  void showOriginal(bool enabled) {
    showOriginal_ = enabled;
    if (enabled) {
      resize(originalSize());
      setPixmap(original_);
    } else {
      updateFit();
    }
  }

protected:
  void resizeEvent(QResizeEvent *event) override {
    QLabel::resizeEvent(event);
    updateFit();
  }

#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
  bool event(QEvent *event) override {
    const bool handled = QLabel::event(event);
    if (event->type() == QEvent::DevicePixelRatioChange) {
      updateFit();
    }
    return handled;
  }
#endif

private:
  void updateFit() {
    if (showOriginal_ || original_.isNull()) {
      return;
    }
    const qreal dpr = devicePixelRatioF();
    const QSize bounds = contentsRect().size().boundedTo(originalSize());
    const QSize pixelBounds(qMax(1, static_cast<int>(bounds.width() * dpr)),
                            qMax(1, static_cast<int>(bounds.height() * dpr)));
    const QSize target = original_.size().scaled(pixelBounds, Qt::KeepAspectRatio);
    const QPixmap current = pixmap();
    if (current.size() != target || current.devicePixelRatio() != dpr) {
      QPixmap fitted = original_.scaled(target, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
      fitted.setDevicePixelRatio(dpr);
      setPixmap(fitted);
    }
  }

  QPixmap original_;
  bool showOriginal_ = false;
};

inline QString formattedDuration(qint64 durationMs) {
  const qint64 elapsed = qMax<qint64>(0, durationMs);
  const qint64 seconds = elapsed / 1000;
  QString text = QStringLiteral("%1:%2:%3")
                     .arg(seconds / 3600, 2, 10, QLatin1Char('0'))
                     .arg(seconds / 60 % 60, 2, 10, QLatin1Char('0'))
                     .arg(seconds % 60, 2, 10, QLatin1Char('0'));
  if (elapsed % 1000 != 0) {
    text += QStringLiteral(".%1").arg(elapsed % 1000, 3, 10, QLatin1Char('0'));
  }
  return text;
}

} // namespace session_completion_detail

inline QDialog *createCalibrationCompletionDialog(QWidget *parent, const QImage &image) {
  using namespace session_completion_detail;
  auto *dialog = makeDialog(parent, QStringLiteral("校准报告"),
                            QStringLiteral("calibrationCompletionDialog"));
  auto *layout = new QVBoxLayout(dialog);
  layout->setContentsMargins(12, 12, 12, 12);
  layout->setSpacing(12);

  auto *viewer = new QScrollArea(dialog);
  viewer->setObjectName(QStringLiteral("calibrationReportViewport"));
  viewer->viewport()->setObjectName(QStringLiteral("calibrationReportCanvas"));
  viewer->setAccessibleName(QStringLiteral("校准报告查看区"));
  viewer->setAccessibleDescription(QStringLiteral("在原始大小下，使用方向键查看图中其他部分。"));
  viewer->setAlignment(Qt::AlignCenter);
  viewer->setWidgetResizable(true);
  viewer->setFocusPolicy(Qt::NoFocus);
  auto *reportImage = new ReportImageLabel(image, viewer);
  viewer->setWidget(reportImage);
  layout->addWidget(viewer, 1);

  auto *actions = new QHBoxLayout();
  actions->setSpacing(8);
  actions->addStretch();
  auto *zoom = actionButton(dialog, QStringLiteral("原始大小"), QStringLiteral("calibrationZoomButton"));
  zoom->setCheckable(true);
  zoom->setVisible(!image.isNull());
  actions->addWidget(zoom);
  auto *close = closeButton(dialog);
  actions->addWidget(close);
  layout->addLayout(actions);
  QWidget::setTabOrder(zoom, close);
  QObject::connect(zoom, &QPushButton::toggled, dialog,
                   [viewer, reportImage, zoom, close](bool original) {
                     viewer->setWidgetResizable(!original);
                     reportImage->showOriginal(original);
                     viewer->setFocusPolicy(original ? Qt::StrongFocus : Qt::NoFocus);
                     if (original) {
                       QWidget::setTabOrder(zoom, viewer);
                       QWidget::setTabOrder(viewer, close);
                     }
                     zoom->setText(original ? QStringLiteral("适应窗口") : QStringLiteral("原始大小"));
                   });

  dialog->ensurePolished();
  const QRect area = reportWorkArea(parent);
  const QSize chrome(26, 38 + actions->sizeHint().height());
  const QSize fittedSize = image.isNull() ? QSize(376, 180) : reportImage->originalSize().scaled(
      (area.size() - chrome).expandedTo(QSize(1, 1)).boundedTo(reportImage->originalSize()),
      Qt::KeepAspectRatio);
  placeReport(dialog, parent, area, (fittedSize + chrome).expandedTo(QSize(390, 245)));
  return dialog;
}

inline QDialog *createRecordingCompletionDialog(QWidget *parent,
                                                const RecordingCompletionSummary &summary) {
  using namespace session_completion_detail;
  const QString dialogTitle = summary.incomplete ? QStringLiteral("采集报告（未完整保存）")
                                                 : QStringLiteral("采集报告");
  auto *dialog = makeDialog(parent, dialogTitle,
                            QStringLiteral("recordingCompletionDialog"));
  auto *layout = new QVBoxLayout(dialog);
  layout->setContentsMargins(24, 20, 24, 20);
  layout->setSpacing(16);

  auto *scroller = new QScrollArea(dialog);
  scroller->setObjectName(QStringLiteral("recordingReportBody"));
  scroller->setAccessibleName(QStringLiteral("采集报告内容"));
  scroller->setWidgetResizable(true);
  scroller->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  scroller->setFocusPolicy(Qt::NoFocus);
  scroller->setMinimumHeight(90);
  auto *content = new QWidget(scroller);
  content->setObjectName(QStringLiteral("recordingReportContent"));
  auto *body = new QVBoxLayout(content);
  body->setContentsMargins(0, 0, 0, 0);
  body->setSpacing(16);

  auto *heading = new QHBoxLayout();
  heading->setSpacing(10);
  auto *accent = new QFrame(content);
  accent->setObjectName(QStringLiteral("reportTitleAccent"));
  accent->setFixedSize(3, 22);
  heading->addWidget(accent, 0, Qt::AlignVCenter);
  heading->addWidget(
      textLabel(content,
                summary.incomplete ? QStringLiteral("录像未完整保存")
                                   : QStringLiteral("录制已保存"),
                summary.incomplete ? "incompleteTitle" : "title"),
      1);
  body->addLayout(heading);

  if (summary.incomplete) {
    auto *warningBox = new QFrame(content);
    warningBox->setObjectName(QStringLiteral("recordingIncompleteBanner"));
    auto *warningLayout = new QVBoxLayout(warningBox);
    warningLayout->setContentsMargins(14, 10, 14, 10);
    auto *warningLabel = textLabel(
        warningBox,
        summary.warningSummary.isEmpty()
            ? QStringLiteral("录制过程中发生异常，已写入的原始文件与质量报告已保留。")
            : summary.warningSummary);
    warningLabel->setObjectName(QStringLiteral("recordingIncompleteWarning"));
    warningLabel->setWordWrap(true);
    warningLayout->addWidget(warningLabel);
    body->addWidget(warningBox);
  }

  auto *metrics = new QFrame(content);
  metrics->setObjectName(QStringLiteral("recordingMetrics"));
  auto *metricLayout = new QVBoxLayout(metrics);
  metricLayout->setContentsMargins(16, 12, 16, 13);
  metricLayout->setSpacing(6);
  metricLayout->addWidget(textLabel(metrics, QStringLiteral("录制时长"), "caption"));
  auto *duration = textLabel(metrics, formattedDuration(summary.durationMs), "duration");
  duration->setObjectName(QStringLiteral("recordingDuration"));
  duration->setAccessibleName(QStringLiteral("录制时长：%1").arg(duration->text()));
  metricLayout->addWidget(duration);
  metricLayout->addSpacing(4);
  auto *rule = new QFrame(metrics);
  rule->setObjectName(QStringLiteral("reportMetricRule"));
  rule->setFixedHeight(1);
  metricLayout->addWidget(rule);
  metricLayout->addSpacing(4);

  auto *frameCounts = new QWidget(metrics);
  frameCounts->setObjectName(QStringLiteral("recordingFrameCounts"));
  auto *table = new QGridLayout(frameCounts);
  table->setContentsMargins(0, 0, 0, 0);
  table->setHorizontalSpacing(16);
  table->setVerticalSpacing(6);
  table->setColumnStretch(0, 1);
  table->addWidget(textLabel(frameCounts, QStringLiteral("相机"), "caption"), 0, 0);
  auto *countCaption = textLabel(frameCounts, QStringLiteral("已写入帧数"), "caption");
  countCaption->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  table->addWidget(countCaption, 0, 1);
  int row = 1;
  for (const auto &channel : summary.channels) {
    auto *label = textLabel(frameCounts, channel.label);
    label->setObjectName(QStringLiteral("recordingChannelLabel%1").arg(row - 1));
    label->setWordWrap(true);
    auto *count = textLabel(frameCounts, QString::number(channel.frames), "count");
    count->setObjectName(QStringLiteral("recordingFrameCount%1").arg(row - 1));
    count->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    count->setAccessibleName(QStringLiteral("%1：%2 帧").arg(channel.label, count->text()));
    table->addWidget(label, row, 0);
    table->addWidget(count, row, 1);
    ++row;
  }
  if (summary.channels.empty()) {
    table->addWidget(textLabel(frameCounts, QStringLiteral("暂无相机帧数")), 1, 0, 1, 2);
  }
  metricLayout->addWidget(frameCounts);
  body->addWidget(metrics);

  auto *pathGroup = new QVBoxLayout();
  pathGroup->setSpacing(6);
  auto *pathHeader = new QHBoxLayout();
  pathHeader->addWidget(textLabel(content, QStringLiteral("保存路径"), "caption"));
  pathHeader->addStretch();
  pathHeader->addWidget(textLabel(content, QStringLiteral("可复制"), "caption"));
  pathGroup->addLayout(pathHeader);
  auto *path = new QPlainTextEdit(content);
  path->setObjectName(QStringLiteral("recordingSavedPath"));
  path->setAccessibleName(QStringLiteral("保存路径"));
  path->setAccessibleDescription(QStringLiteral("可选择并复制完整路径。"));
  path->setReadOnly(true);
  path->setTabChangesFocus(true);
  path->setLineWrapMode(QPlainTextEdit::WidgetWidth);
  path->setWordWrapMode(QTextOption::WrapAnywhere);
  path->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  path->document()->setDocumentMargin(0);
  path->setPlainText(summary.savedPath);
  path->setFixedHeight(74);
  pathGroup->addWidget(path);
  body->addLayout(pathGroup);
  body->addStretch();
  scroller->setWidget(content);
  layout->addWidget(scroller, 1);

  auto *folderError = textLabel(dialog, QStringLiteral("无法打开文件夹，请复制保存路径后手动查看。"), "error");
  folderError->setObjectName(QStringLiteral("recordingOpenFolderError"));
  folderError->setWordWrap(true);
  folderError->hide();
  layout->addWidget(folderError);
  auto *actions = new QHBoxLayout();
  actions->setSpacing(8);
  actions->addStretch();
  auto *open = actionButton(dialog, QStringLiteral("打开所在文件夹"), QStringLiteral("recordingOpenFolderButton"));
  open->setEnabled(!summary.folderPath.isEmpty());
  actions->addWidget(open);
  auto *close = closeButton(dialog);
  actions->addWidget(close);
  layout->addLayout(actions);
  QWidget::setTabOrder(path, open);
  QWidget::setTabOrder(open, close);
  QObject::connect(scroller->verticalScrollBar(), &QScrollBar::rangeChanged, scroller,
                   [scroller, path, open, close](int lower, int upper) {
                     const bool canScroll = upper > lower;
                     scroller->setFocusPolicy(canScroll ? Qt::StrongFocus : Qt::NoFocus);
                     if (canScroll) {
                       QWidget::setTabOrder(scroller, path);
                       QWidget::setTabOrder(path, open);
                       QWidget::setTabOrder(open, close);
                     }
                   });
  QObject::connect(open, &QPushButton::clicked, dialog,
                   [folderPath = summary.folderPath, folderError] {
                     const bool opened = QFileInfo(folderPath).isDir() &&
                                         QDesktopServices::openUrl(QUrl::fromLocalFile(folderPath));
                     folderError->setVisible(!opened);
                   });

  dialog->ensurePolished();
  const int height = body->sizeHint().height() + actions->sizeHint().height() + 58;
  placeReport(dialog, parent, reportWorkArea(parent), QSize(544, height));
  return dialog;
}

} // namespace etcap
