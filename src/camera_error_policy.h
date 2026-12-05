#pragma once

#include <QtCore/QRegularExpression>
#include <QtCore/QString>

#include <string>

namespace etcap {

enum class CameraErrorCategory {
  None,
  NotFound,
  InUseOrAccessDenied,
  FormatUnsupported,
  FirstFrameTimeout,
  Disconnected,
  BackendFailure,
};

struct CameraErrorSummary {
  CameraErrorCategory category = CameraErrorCategory::None;
  QString shortText;
  QString rawText;

  [[nodiscard]] bool hasError() const noexcept {
    return category != CameraErrorCategory::None && !shortText.isEmpty();
  }

  [[nodiscard]] bool isActionableDetail() const noexcept {
    return category != CameraErrorCategory::None &&
           category != CameraErrorCategory::NotFound;
  }
};

inline QString extractHresultCode(const QString &raw) {
  static const QRegularExpression kHexRegex(
      QStringLiteral("0x[0-9a-fA-F]{8}"),
      QRegularExpression::CaseInsensitiveOption);
  const QRegularExpressionMatch match = kHexRegex.match(raw);
  return match.hasMatch() ? match.captured(0).toLower() : QString();
}

inline CameraErrorSummary summarizeCameraError(const std::string &rawError) {
  CameraErrorSummary summary;
  const QString raw = QString::fromUtf8(rawError.data(), static_cast<qsizetype>(rawError.size())).trimmed();
  if (raw.isEmpty() || raw.compare(QStringLiteral("DEMO MODE"), Qt::CaseInsensitive) == 0) {
    return summary;
  }
  summary.rawText = raw;
  const QString lower = raw.toLower();
  const QString hresult = extractHresultCode(lower);

  if (lower.contains(QStringLiteral("first-frame self-check timeout")) ||
      lower.contains(QStringLiteral("first-frame")) && lower.contains(QStringLiteral("timeout"))) {
    summary.category = CameraErrorCategory::FirstFrameTimeout;
    summary.shortText = QStringLiteral("首帧超时，正在重连");
    return summary;
  }

  if (lower.contains(QStringLiteral("no matching mjpg capture mode")) ||
      lower.contains(QStringLiteral("non-matching capture mode")) ||
      lower.contains(QStringLiteral("invalid capture capabilities")) ||
      lower.contains(QStringLiteral("setformat(mjpg)"))) {
    summary.category = CameraErrorCategory::FormatUnsupported;
    summary.shortText = hresult.isEmpty()
                            ? QStringLiteral("不支持所需的 MJPG 格式")
                            : QStringLiteral("MJPG 格式协商失败 (%1)").arg(hresult);
    return summary;
  }

  if (hresult == QStringLiteral("0x8007001f") ||
      hresult == QStringLiteral("0x800700aa") ||
      hresult == QStringLiteral("0x80070020") ||
      hresult == QStringLiteral("0x80070005") ||
      hresult == QStringLiteral("0xc00d3704") ||
      lower.contains(QStringLiteral("access denied")) ||
      lower.contains(QStringLiteral("busy")) ||
      lower.contains(QStringLiteral("in use"))) {
    summary.category = CameraErrorCategory::InUseOrAccessDenied;
    summary.shortText = QStringLiteral("被其他程序占用或无权限");
    return summary;
  }

  if (lower.contains(QStringLiteral("camera disconnected")) ||
      lower.contains(QStringLiteral("disconnected"))) {
    summary.category = CameraErrorCategory::Disconnected;
    summary.shortText = QStringLiteral("画面中断，正在重连");
    return summary;
  }

  if (lower.contains(QStringLiteral("camera not found")) ||
      lower.contains(QStringLiteral("no matching directshow device")) ||
      lower.contains(QStringLiteral("not found")) ||
      hresult == QStringLiteral("0x80070490") ||
      hresult == QStringLiteral("0x80040275")) {
    summary.category = CameraErrorCategory::NotFound;
    summary.shortText = QStringLiteral("未找到设备");
    return summary;
  }

  summary.category = CameraErrorCategory::BackendFailure;
  if (!hresult.isEmpty()) {
    summary.shortText = QStringLiteral("开流失败 (%1)").arg(hresult);
  } else {
    summary.shortText = QStringLiteral("开流失败");
  }
  return summary;
}

} // namespace etcap
