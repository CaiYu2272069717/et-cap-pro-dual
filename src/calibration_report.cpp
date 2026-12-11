#include "calibration_report.h"

#include "recording_artifacts.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <set>

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>
#include <QtGui/QFont>
#include <QtGui/QImage>
#include <QtGui/QPainter>
#include <QtGui/QPen>

namespace etcap {
namespace {

enum class ReportMappingMode {
  Monocular,
  PupilLabsGeometry,
  CyclopeanQuadratic,
  CxCy2UvQuadratic,
};

struct PlottedSample {
  int pointIndex = 0;
  QPointF target;
  QPointF prediction;
  double errorPx = 0.0;
};

void setError(QString *error, const QString &message) {
  if (error != nullptr) {
    *error = message;
  }
}

[[nodiscard]] bool finitePoint(const QPointF &point) {
  return std::isfinite(point.x()) && std::isfinite(point.y());
}

[[nodiscard]] const ModelReport *reportForModel(
    CalibrationModel model, const ModelComparison &comparison) {
  switch (model) {
  case CalibrationModel::MapT6:
    return &comparison.mapT6.report;
  case CalibrationModel::GazeAnglesQuadratic:
    return &comparison.quadratic.report;
  case CalibrationModel::None:
    return nullptr;
  }
  return nullptr;
}

[[nodiscard]] QString modelDisplayName(CalibrationModel model) {
  switch (model) {
  case CalibrationModel::MapT6:
    return QStringLiteral("MapT6");
  case CalibrationModel::GazeAnglesQuadratic:
    return QStringLiteral("注视角二次");
  case CalibrationModel::None:
    return QStringLiteral("未激活");
  }
  return QStringLiteral("未激活");
}

[[nodiscard]] QSize sceneSizeForModel(CalibrationModel model,
                                      const ModelComparison &comparison) {
  switch (model) {
  case CalibrationModel::MapT6:
    return QSize(comparison.mapT6.intrinsics.imageWidth,
                 comparison.mapT6.intrinsics.imageHeight);
  case CalibrationModel::GazeAnglesQuadratic:
    return QSize(comparison.quadratic.imageWidth,
                 comparison.quadratic.imageHeight);
  case CalibrationModel::None:
    return {};
  }
  return {};
}

[[nodiscard]] double percentile95(std::vector<double> values) {
  if (values.empty()) {
    return 0.0;
  }
  std::sort(values.begin(), values.end());
  const std::size_t index = static_cast<std::size_t>(
      std::ceil(static_cast<double>(values.size()) * 0.95) - 1.0);
  return values[std::min(index, values.size() - 1)];
}

[[nodiscard]] QString formattedMetric(double value, const QString &unit) {
  if (!std::isfinite(value)) {
    return QStringLiteral("--");
  }
  return unit.isEmpty() ? QString::number(value, 'f', 3)
                        : QStringLiteral("%1 %2").arg(value, 0, 'f', 2).arg(unit);
}

[[nodiscard]] QPointF plotPoint(const QPointF &scenePoint, const QRectF &plot,
                                const QSize &sceneSize) {
  return QPointF(plot.left() + scenePoint.x() / sceneSize.width() * plot.width(),
                 plot.top() + scenePoint.y() / sceneSize.height() * plot.height());
}

} // namespace

bool writeCalibrationMappingReport(
    const std::filesystem::path &directory, CalibrationModel activeModel,
    const std::vector<NinePointSample> &samples, const ModelComparison &comparison,
    const CalibrationMappingReportContext &context, QString *error) {
  if (error != nullptr) {
    error->clear();
  }
  if (samples.empty()) {
    setError(error, QStringLiteral("没有可用于生成校准映射报告的校准样本"));
    return false;
  }

  const bool cxCyRequested = context.cxCy2UvModel != nullptr && context.cxCy2UvModel->valid();
  const bool geometryRequested = !cxCyRequested && context.binocularModel != nullptr;
  const bool cyclopeanRequested = !cxCyRequested && context.cyclopeanModel != nullptr;
  const bool binocularContextRequested =
      !cxCyRequested &&
      (context.binocularSamples != nullptr || context.sceneIntrinsics != nullptr ||
       geometryRequested || cyclopeanRequested);
  if (geometryRequested && cyclopeanRequested) {
    setError(error, QStringLiteral("校准映射报告只能使用一个双目主映射模型"));
    return false;
  }

  ReportMappingMode mode = ReportMappingMode::Monocular;
  if (cxCyRequested) {
    mode = ReportMappingMode::CxCy2UvQuadratic;
  } else if (binocularContextRequested) {
    if (context.binocularSamples == nullptr || context.sceneIntrinsics == nullptr ||
        context.binocularSamples->size() != samples.size() ||
        !context.sceneIntrinsics->valid) {
      setError(error, QStringLiteral("双目校准样本或场景内参不可用于生成报告"));
      return false;
    }
    if (geometryRequested && context.binocularModel->valid) {
      mode = ReportMappingMode::PupilLabsGeometry;
    } else if (cyclopeanRequested && context.cyclopeanModel->valid &&
               context.cyclopeanModel->mapping.report.valid) {
      mode = ReportMappingMode::CyclopeanQuadratic;
    } else {
      setError(error, QStringLiteral("双目主映射模型不可用于生成报告"));
      return false;
    }
  }

  const ModelReport *validationReport = nullptr;
  if (mode == ReportMappingMode::CxCy2UvQuadratic) {
    validationReport = context.cxCy2UvModel->leftEye.valid
                           ? &context.cxCy2UvModel->leftEye.validationReport
                           : &context.cxCy2UvModel->rightEye.validationReport;
  } else if (mode == ReportMappingMode::Monocular) {
    validationReport = reportForModel(activeModel, comparison);
  } else if (mode == ReportMappingMode::CyclopeanQuadratic) {
    validationReport = &context.cyclopeanModel->mapping.report;
  }
  const QSize sceneSize =
      mode == ReportMappingMode::CxCy2UvQuadratic
          ? (context.sceneIntrinsics != nullptr && context.sceneIntrinsics->valid
                 ? QSize(context.sceneIntrinsics->imageWidth, context.sceneIntrinsics->imageHeight)
                 : QSize(context.cxCy2UvModel->leftEye.valid ? context.cxCy2UvModel->leftEye.imageWidth : 1920,
                         context.cxCy2UvModel->leftEye.valid ? context.cxCy2UvModel->leftEye.imageHeight : 1080))
          : (mode == ReportMappingMode::Monocular
                 ? sceneSizeForModel(activeModel, comparison)
                 : QSize(context.sceneIntrinsics->imageWidth,
                         context.sceneIntrinsics->imageHeight));
  if ((mode == ReportMappingMode::Monocular &&
       (validationReport == nullptr || !validationReport->valid)) ||
      sceneSize.width() <= 0 || sceneSize.height() <= 0) {
    setError(error, QStringLiteral("当前映射模型不可用于生成校准映射报告"));
    return false;
  }

  std::vector<PlottedSample> plottedSamples;
  std::vector<double> fitErrors;
  plottedSamples.reserve(samples.size());
  fitErrors.reserve(samples.size());
  for (std::size_t index = 0; index < samples.size(); ++index) {
    const NinePointSample &sample = samples[index];
    QPointF prediction;
    bool predicted = false;
    if (mode == ReportMappingMode::PupilLabsGeometry) {
      const BinocularCalibrationSample &binocularSample =
          (*context.binocularSamples)[index];
      const BinocularGazeResult gaze = mapPupilLabsBinocularGaze(
          *context.binocularModel, binocularSample.eye0, binocularSample.eye1);
      const cv::Mat cameraMatrix(context.sceneIntrinsics->K);
      const cv::Mat distortion = context.sceneIntrinsics->D.empty()
                                     ? cv::Mat()
                                     : cv::Mat(context.sceneIntrinsics->D).reshape(1, 1);
      cv::Point2d pixel;
      predicted = projectBinocularGazeToScene(gaze, cameraMatrix, distortion, &pixel);
      prediction = QPointF(pixel.x, pixel.y);
    } else if (mode == ReportMappingMode::CxCy2UvQuadratic) {
      const bool hasLeft = sample.leftPupilValid ||
                           (std::isfinite(sample.pupilCenterPx.x()) &&
                            std::isfinite(sample.pupilCenterPx.y()) &&
                            (sample.pupilCenterPx.x() != 0.0 || sample.pupilCenterPx.y() != 0.0));
      const bool hasRight = context.cxCy2UvBinocular && sample.rightPupilValid;
      predicted = context.cxCy2UvModel->predictLive(
          hasLeft, sample.pupilCenterPx.x(), sample.pupilCenterPx.y(),
          hasRight, sample.rightPupilCenterPx.x(), sample.rightPupilCenterPx.y(),
          &prediction);
    } else if (mode == ReportMappingMode::CyclopeanQuadratic) {
      const BinocularCalibrationSample &binocularSample =
          (*context.binocularSamples)[index];
      CyclopeanObservation observation;
      predicted = makeCyclopeanObservation(
                      context.cyclopeanModel->rig, binocularSample.eye0,
                      binocularSample.eye1, &observation) &&
                  context.cyclopeanModel->mapping.predict(
                      observation.phiRadians, observation.thetaRadians, &prediction);
    } else {
      predicted = comparison.predict(
          activeModel, sample.sphereCenterEye, sample.circleNormalEye,
          sample.phiRadians, sample.thetaRadians, &prediction);
    }
    if (!predicted || !finitePoint(sample.targetPx) || !finitePoint(prediction)) {
      continue;
    }
    const double errorPx = std::hypot(prediction.x() - sample.targetPx.x(),
                                      prediction.y() - sample.targetPx.y());
    plottedSamples.push_back(
        PlottedSample{sample.pointIndex, sample.targetPx, prediction, errorPx});
    fitErrors.push_back(errorPx);
  }
  if (plottedSamples.size() != samples.size()) {
    setError(error, QStringLiteral("校准映射报告仅生成了 %1 / %2 个模型映射点")
                        .arg(plottedSamples.size())
                        .arg(samples.size()));
    return false;
  }

  const double fitMeanError =
      std::accumulate(fitErrors.begin(), fitErrors.end(), 0.0) /
      static_cast<double>(fitErrors.size());
  double sumSqError = 0.0;
  for (double e : fitErrors) {
    sumSqError += e * e;
  }
  const double fitRmsError = std::sqrt(sumSqError / static_cast<double>(fitErrors.size()));
  const double fitP95Error = percentile95(fitErrors);
  const double fitMaxError = *std::max_element(fitErrors.begin(), fitErrors.end());
  const QString modelName =
      mode == ReportMappingMode::CxCy2UvQuadratic
          ? QStringLiteral("2D 瞳孔中心二次 (cxcy2uv)")
          : mode == ReportMappingMode::PupilLabsGeometry
                ? QStringLiteral("Pupil Labs 双目 3D")
                : mode == ReportMappingMode::CyclopeanQuadratic
                      ? QStringLiteral("双目融合二次")
                      : modelDisplayName(activeModel);
  const QString modelId =
      mode == ReportMappingMode::CxCy2UvQuadratic
          ? QStringLiteral("cxcy2uv_quadratic")
          : mode == ReportMappingMode::PupilLabsGeometry
                ? QStringLiteral("pupil_labs_binocular_3d")
                : mode == ReportMappingMode::CyclopeanQuadratic
                      ? QStringLiteral("cyclopean_quadratic")
                      : calibrationModelName(activeModel);

  QImage image(kCalibrationMappingReportWidth, kCalibrationMappingReportHeight,
               QImage::Format_ARGB32_Premultiplied);
  image.fill(QColor(QStringLiteral("#101010")));
  image.setText(QStringLiteral("etcap.report_type"),
                QStringLiteral("calibration_mapping_error"));
  image.setText(QStringLiteral("etcap.model"), modelId);
  image.setText(QStringLiteral("etcap.sample_count"),
                QString::number(static_cast<int>(plottedSamples.size())));

  QPainter painter(&image);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const QColor primaryText(QStringLiteral("#ededee"));
  const QColor secondaryText(QStringLiteral("#85858a"));
  const QColor mutedText(QStringLiteral("#6e6e71"));
  const QColor panel(QStringLiteral("#131314"));
  const QColor plotBackground(QStringLiteral("#0d0d0e"));
  const QColor border(255, 255, 255, 36);
  const QColor grid(255, 255, 255, 20);
  const QColor targetColor(QStringLiteral("#39d46a"));
  const QColor predictionColor(QStringLiteral("#ee2631"));
  const QColor residualColor(210, 210, 214, 105);

  QFont labelFont(QStringLiteral("Courier New"));
  labelFont.setPixelSize(13);
  labelFont.setLetterSpacing(QFont::AbsoluteSpacing, 1.2);
  painter.setFont(labelFont);
  painter.setPen(mutedText);
  painter.drawText(QRectF(64, 30, 900, 24), Qt::AlignLeft | Qt::AlignVCenter,
                   QStringLiteral("XDCLAB / EYE TRACKING / CALIBRATION MAPPING REPORT"));
  painter.setPen(Qt::NoPen);
  painter.setBrush(predictionColor);
  painter.drawRect(QRectF(50, 61, 4, 54));

  QFont titleFont(QStringLiteral("Microsoft YaHei UI"));
  titleFont.setPixelSize(29);
  titleFont.setBold(true);
  painter.setFont(titleFont);
  painter.setPen(primaryText);
  painter.drawText(QRectF(66, 56, 900, 44), Qt::AlignLeft | Qt::AlignVCenter,
                   QStringLiteral("校准映射误差报告"));
  QFont subtitleFont(QStringLiteral("Microsoft YaHei UI"));
  subtitleFont.setPixelSize(15);
  painter.setFont(subtitleFont);
  painter.setPen(secondaryText);
  painter.drawText(QRectF(67, 99, 1480, 28), Qt::AlignLeft | Qt::AlignVCenter,
                   QStringLiteral("模型  %1     样本  %2     场景  %3 × %4 px")
                       .arg(modelName)
                       .arg(plottedSamples.size())
                       .arg(sceneSize.width())
                       .arg(sceneSize.height()));

  const QRectF chartPanel(50, 145, 1010, 795);
  const QRectF metricsPanel(1080, 145, 470, 795);
  painter.setPen(QPen(border, 1.0));
  painter.setBrush(panel);
  painter.drawRect(chartPanel);
  painter.drawRect(metricsPanel);
  painter.setPen(Qt::NoPen);
  painter.setBrush(predictionColor);
  painter.drawRect(QRectF(chartPanel.left(), chartPanel.top(), chartPanel.width(), 2));
  painter.drawRect(QRectF(metricsPanel.left(), metricsPanel.top(), metricsPanel.width(), 2));

  const QRectF plot(82, 225, 946, 532);
  painter.setBrush(plotBackground);
  painter.setPen(QPen(border, 1.0));
  painter.drawRect(plot);
  painter.setPen(QPen(grid, 1.0));
  for (int index = 1; index < 3; ++index) {
    const qreal x = plot.left() + plot.width() * index / 3.0;
    const qreal y = plot.top() + plot.height() * index / 3.0;
    painter.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
    painter.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
  }

  QFont sectionFont(QStringLiteral("Microsoft YaHei UI"));
  sectionFont.setPixelSize(18);
  sectionFont.setBold(true);
  painter.setFont(sectionFont);
  painter.setPen(primaryText);
  painter.drawText(QRectF(82, 170, 600, 30), Qt::AlignLeft | Qt::AlignVCenter,
                   QStringLiteral("校准目标 / 最终模型映射点"));
  painter.setFont(labelFont);
  painter.setPen(mutedText);
  painter.drawText(QRectF(690, 170, 338, 30), Qt::AlignRight | Qt::AlignVCenter,
                   QStringLiteral("SCENE COORDINATES / PX"));
  painter.setPen(QPen(border, 1.0));
  painter.drawLine(QPointF(82, 210), QPointF(1028, 210));

  painter.save();
  painter.setClipRect(plot.adjusted(-1, -1, 1, 1));
  for (const PlottedSample &sample : plottedSamples) {
    const QPointF target = plotPoint(sample.target, plot, sceneSize);
    const QPointF prediction = plotPoint(sample.prediction, plot, sceneSize);
    painter.setPen(QPen(residualColor, 1.25));
    painter.drawLine(target, prediction);
    painter.setPen(Qt::NoPen);
    painter.setBrush(predictionColor);
    painter.drawEllipse(prediction, 4.5, 4.5);
  }
  painter.restore();

  std::set<int> drawnTargetIds;
  QFont pointFont(QStringLiteral("Courier New"));
  pointFont.setPixelSize(13);
  pointFont.setBold(true);
  painter.setFont(pointFont);
  for (const PlottedSample &sample : plottedSamples) {
    if (sample.pointIndex < 1 || !drawnTargetIds.insert(sample.pointIndex).second) {
      continue;
    }
    const QPointF target = plotPoint(sample.target, plot, sceneSize);
    painter.setPen(QPen(targetColor, 2.0));
    painter.setBrush(Qt::NoBrush);
    painter.drawEllipse(target, 9.0, 9.0);
    painter.setPen(targetColor);
    painter.drawText(QRectF(target.x() + 13, target.y() - 18, 40, 24),
                     Qt::AlignLeft | Qt::AlignVCenter,
                     QString::number(sample.pointIndex));
  }

  painter.setFont(labelFont);
  painter.setPen(targetColor);
  painter.setBrush(Qt::NoBrush);
  painter.drawEllipse(QPointF(93, 798), 7, 7);
  painter.setPen(primaryText);
  painter.drawText(QRectF(110, 783, 190, 30), Qt::AlignLeft | Qt::AlignVCenter,
                   QStringLiteral("TARGET / 校准目标"));
  painter.setPen(Qt::NoPen);
  painter.setBrush(predictionColor);
  painter.drawEllipse(QPointF(347, 798), 5, 5);
  painter.setPen(primaryText);
  painter.drawText(QRectF(362, 783, 260, 30), Qt::AlignLeft | Qt::AlignVCenter,
                   QStringLiteral("MAPPED / 模型映射点"));
  painter.setPen(QPen(residualColor, 1.25));
  painter.drawLine(QPointF(655, 798), QPointF(691, 798));
  painter.setPen(primaryText);
  painter.drawText(QRectF(705, 783, 300, 30), Qt::AlignLeft | Qt::AlignVCenter,
                   QStringLiteral("RESIDUAL / 拟合误差"));

  QFont noteFont(subtitleFont);
  noteFont.setPixelSize(14);
  painter.setFont(noteFont);
  painter.setPen(secondaryText);
  const QString note =
      mode == ReportMappingMode::PupilLabsGeometry
          ? QStringLiteral("连线长度表示双目几何主映射模型的样本拟合偏差；右侧列出像素误差、角误差与优化残差。")
          : mode == ReportMappingMode::CyclopeanQuadratic
                ? QStringLiteral("连线长度表示双目融合二次模型的样本拟合偏差；右侧留点验证误差反映模型泛化表现。")
                : QStringLiteral("连线长度表示最终模型的样本拟合偏差；右侧留点验证误差反映模型对未参与训练点的预测表现。");
  painter.drawText(QRectF(82, 840, 930, 56),
                   Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, note);

  painter.setFont(sectionFont);
  painter.setPen(primaryText);
  painter.drawText(QRectF(1115, 170, 250, 30), Qt::AlignLeft | Qt::AlignVCenter,
                   QStringLiteral("误差汇总"));
  painter.setFont(labelFont);
  painter.setPen(mutedText);
  painter.drawText(QRectF(1365, 170, 145, 30), Qt::AlignRight | Qt::AlignVCenter,
                   QStringLiteral("ERROR DATA"));
  painter.setPen(QPen(border, 1.0));
  painter.drawLine(QPointF(1116, 210), QPointF(1510, 210));

  auto drawMetric = [&](qreal y, const QString &label, const QString &value) {
    painter.setPen(QPen(border, 1.0));
    painter.drawLine(QPointF(1116, y), QPointF(1510, y));
    painter.setFont(noteFont);
    painter.setPen(secondaryText);
    painter.drawText(QRectF(1116, y + 9, 395, 22), Qt::AlignLeft | Qt::AlignVCenter,
                     label);
    QFont valueFont(QStringLiteral("Courier New"));
    valueFont.setPixelSize(23);
    valueFont.setBold(true);
    painter.setFont(valueFont);
    painter.setPen(primaryText);
    painter.drawText(QRectF(1116, y + 32, 395, 34), Qt::AlignLeft | Qt::AlignVCenter,
                     value);
  };

  painter.setFont(labelFont);
  painter.setPen(predictionColor);
  painter.drawText(QRectF(1116, 222, 395, 24), Qt::AlignLeft | Qt::AlignVCenter,
                   QStringLiteral("MODEL FIT / PX"));
  drawMetric(254, QStringLiteral("平均像素误差  MEAN"),
             formattedMetric(fitMeanError, QStringLiteral("px")));
  drawMetric(328, QStringLiteral("P95 像素误差  P95"),
             formattedMetric(fitP95Error, QStringLiteral("px")));
  drawMetric(402, QStringLiteral("最大像素误差  MAX"),
             formattedMetric(fitMaxError, QStringLiteral("px")));

  painter.setPen(QPen(border, 1.0));
  painter.drawLine(QPointF(1116, 489), QPointF(1510, 489));
  painter.setFont(labelFont);
  painter.setPen(targetColor);
  painter.drawText(QRectF(1116, 508, 395, 24), Qt::AlignLeft | Qt::AlignVCenter,
                   mode == ReportMappingMode::PupilLabsGeometry
                       ? QStringLiteral("BINOCULAR TRAINING")
                       : QStringLiteral("LEAVE-ONE-POINT-OUT VALIDATION"));
  if (mode == ReportMappingMode::PupilLabsGeometry) {
    drawMetric(540, QStringLiteral("像素误差  MEAN / P95"),
               QStringLiteral("%1 / %2")
                   .arg(formattedMetric(context.binocularModel->meanPixelErrorPx,
                                        QStringLiteral("px")),
                        formattedMetric(context.binocularModel->p95PixelErrorPx,
                                        QStringLiteral("px"))));
    drawMetric(626, QStringLiteral("角误差 / 优化残差"),
               QStringLiteral("%1 / %2")
                   .arg(formattedMetric(context.binocularModel->meanAngularErrorDeg,
                                        QStringLiteral("°")),
                        formattedMetric(context.binocularModel->residualCost,
                                        QString())));
    drawMetric(712, QStringLiteral("训练样本数  SAMPLES"),
               QString::number(context.binocularModel->sampleCount));
  } else {
    drawMetric(540, QStringLiteral("像素误差  MEAN / P95"),
               QStringLiteral("%1 / %2")
                   .arg(formattedMetric(validationReport->validationMeanErrorPx,
                                        QStringLiteral("px")),
                        formattedMetric(validationReport->validationP95ErrorPx,
                                        QStringLiteral("px"))));
    drawMetric(626, QStringLiteral("角误差  MEAN / P95"),
               QStringLiteral("%1 / %2")
                   .arg(formattedMetric(
                            validationReport->validationMeanAngularErrorDeg,
                            QStringLiteral("°")),
                        formattedMetric(
                            validationReport->validationP95AngularErrorDeg,
                            QStringLiteral("°"))));
    drawMetric(712, QStringLiteral("验证折数 / 样本数  FOLDS / N"),
               QStringLiteral("%1 / %2")
                   .arg(validationReport->validationFoldCount)
                   .arg(validationReport->validationCount));
  }

  painter.setPen(QPen(border, 1.0));
  painter.drawLine(QPointF(1116, 814), QPointF(1510, 814));
  painter.setFont(labelFont);
  painter.setPen(mutedText);
  painter.drawText(QRectF(1116, 835, 395, 24), Qt::AlignLeft | Qt::AlignVCenter,
                   QStringLiteral("OUTPUT / RECORDING SESSION"));
  painter.setFont(noteFont);
  painter.setPen(secondaryText);
  painter.drawText(QRectF(1116, 865, 395, 32), Qt::AlignLeft | Qt::AlignVCenter,
                   QStringLiteral("校准报告随本次录制输出保存"));
  painter.end();

  std::error_code directoryError;
  if (directory.empty() ||
      (!std::filesystem::exists(directory, directoryError) &&
       !std::filesystem::create_directories(directory, directoryError)) ||
      directoryError) {
    setError(error, QStringLiteral("无法创建校准映射报告目录：%1")
                        .arg(QString::fromStdWString(directory.wstring())));
    return false;
  }
  const std::filesystem::path output = directory / kCalibrationMappingReportFileName;
  QSaveFile file(QString::fromStdWString(output.wstring()));
  if (!file.open(QIODevice::WriteOnly) || !image.save(&file, "PNG") ||
      !file.commit()) {
    setError(error, QStringLiteral("无法保存校准映射报告：%1")
                        .arg(QString::fromStdWString(output.wstring())));
    return false;
  }

  // Also emit machine-readable calibration_report.json (RMS / Mean / P95 / Max / LOOCV / per-point).
  {
    std::map<int, std::vector<double>> errorsByPoint;
    for (const PlottedSample &sample : plottedSamples) {
      errorsByPoint[sample.pointIndex].push_back(sample.errorPx);
    }
    QJsonArray perPointArray;
    for (const auto &[ptIdx, errs] : errorsByPoint) {
      double ptSum = 0.0;
      double ptSumSq = 0.0;
      double ptMax = 0.0;
      for (double e : errs) {
        ptSum += e;
        ptSumSq += e * e;
        ptMax = std::max(ptMax, e);
      }
      const double n = static_cast<double>(errs.size());
      QJsonObject ptObj;
      ptObj.insert(QStringLiteral("point_index"), ptIdx);
      ptObj.insert(QStringLiteral("sample_count"), static_cast<int>(errs.size()));
      ptObj.insert(QStringLiteral("mean_error_px"), ptSum / n);
      ptObj.insert(QStringLiteral("rms_error_px"), std::sqrt(ptSumSq / n));
      ptObj.insert(QStringLiteral("max_error_px"), ptMax);
      perPointArray.push_back(ptObj);
    }

    QJsonObject json;
    json.insert(QStringLiteral("schema_version"), 1);
    json.insert(QStringLiteral("model_id"), modelId);
    json.insert(QStringLiteral("model_name"), modelName);
    json.insert(QStringLiteral("sample_count"), static_cast<int>(plottedSamples.size()));
    json.insert(QStringLiteral("target_count"), static_cast<int>(errorsByPoint.size()));
    json.insert(QStringLiteral("scene_width_px"), sceneSize.width());
    json.insert(QStringLiteral("scene_height_px"), sceneSize.height());
    json.insert(QStringLiteral("fit_mean_error_px"), fitMeanError);
    json.insert(QStringLiteral("fit_rms_error_px"), fitRmsError);
    json.insert(QStringLiteral("fit_p95_error_px"), fitP95Error);
    json.insert(QStringLiteral("fit_max_error_px"), fitMaxError);
    if (validationReport != nullptr && validationReport->validationCount > 0) {
      QJsonObject loocv;
      loocv.insert(QStringLiteral("folds"), validationReport->validationFoldCount);
      loocv.insert(QStringLiteral("sample_count"), validationReport->validationCount);
      loocv.insert(QStringLiteral("mean_error_px"), validationReport->validationMeanErrorPx);
      loocv.insert(QStringLiteral("p95_error_px"), validationReport->validationP95ErrorPx);
      if (std::isfinite(validationReport->validationMeanAngularErrorDeg)) {
        loocv.insert(QStringLiteral("mean_angular_error_deg"),
                     validationReport->validationMeanAngularErrorDeg);
      }
      if (std::isfinite(validationReport->validationP95AngularErrorDeg)) {
        loocv.insert(QStringLiteral("p95_angular_error_deg"),
                     validationReport->validationP95AngularErrorDeg);
      }
      json.insert(QStringLiteral("loocv"), loocv);
    }
    json.insert(QStringLiteral("per_point"), perPointArray);

    const std::filesystem::path jsonOutput = directory / "calibration_report.json";
    QSaveFile jsonFile(QString::fromStdWString(jsonOutput.wstring()));
    if (jsonFile.open(QIODevice::WriteOnly)) {
      jsonFile.write(QJsonDocument(json).toJson(QJsonDocument::Indented));
      (void)jsonFile.commit();
    }
  }
  return true;
}

} // namespace etcap
