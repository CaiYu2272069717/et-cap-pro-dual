#pragma once

#include <QtCore/QRectF>
#include <QtCore/QString>
#include <QtGui/QColor>
#include <QtWidgets/QWidget>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>

class QCloseEvent;
class QEvent;
class QKeyEvent;
class QMouseEvent;
class QPaintEvent;
class QShowEvent;

namespace etcap {

class RecordingPlaybackWindow final : public QWidget {
public:
  using OpenCompletion = std::function<void(bool, const QString &)>;

  explicit RecordingPlaybackWindow(QWidget *parent = nullptr,
                                   bool embedded = false);
  ~RecordingPlaybackWindow() override;

  RecordingPlaybackWindow(const RecordingPlaybackWindow &) = delete;
  RecordingPlaybackWindow &operator=(const RecordingPlaybackWindow &) = delete;

  [[nodiscard]] bool openRecording(const std::filesystem::path &path, QString *error = nullptr);
  [[nodiscard]] bool openRecordingAsync(const std::filesystem::path &path,
                                        OpenCompletion completion = {});

  void setExitRequestedHandler(std::function<void()> handler);
  void setGazeColor(const QColor &color);
  void pause();
  void cancelPendingOpen();
  [[nodiscard]] bool embeddedForTest() const noexcept;
  [[nodiscard]] double currentTimeForTest() const noexcept;
  [[nodiscard]] bool isPlayingForTest() const noexcept;
  [[nodiscard]] QRectF sceneRectForTest() const;
  [[nodiscard]] QRectF eyeRectForTest() const;
  [[nodiscard]] QRectF rightEyeRectForTest() const;
  [[nodiscard]] QRectF progressRectForTest() const;
  [[nodiscard]] QRectF progressStripRectForTest() const;
  [[nodiscard]] QRectF playPauseButtonRectForTest() const;
  [[nodiscard]] QString playPauseIconNameForTest() const;
  [[nodiscard]] bool darkWindowChromeAppliedForTest() const noexcept;
  [[nodiscard]] bool frameLoadInFlightForTest() const noexcept;
  [[nodiscard]] std::uint32_t sceneSequenceForTest() const noexcept;
  void advancePlaybackForTest(std::int64_t elapsedMilliseconds);

protected:
  void changeEvent(QEvent *event) override;
  void paintEvent(QPaintEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void mouseReleaseEvent(QMouseEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;
  void closeEvent(QCloseEvent *event) override;
  void showEvent(QShowEvent *event) override;

private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace etcap
