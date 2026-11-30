#include "scene_gaze_export.h"

#include <cmath>
#include <cstdlib>
#include <iostream>

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QStringList>
#include <QtCore/QTemporaryDir>

namespace {

void require(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

void writeFile(const QString &path, const QByteArray &bytes) {
  QFile file(path);
  require(file.open(QIODevice::WriteOnly), "fixture file must open");
  require(file.write(bytes) == bytes.size(), "fixture file must write");
}

QStringList parseCsvRow(const QByteArray &line) {
  QStringList fields;
  QByteArray field;
  bool quoted = false;
  for (qsizetype index = 0; index < line.size(); ++index) {
    const char character = line.at(index);
    if (quoted) {
      if (character == '"') {
        if (index + 1 < line.size() && line.at(index + 1) == '"') {
          field.push_back('"');
          ++index;
        } else {
          quoted = false;
        }
      } else {
        field.push_back(character);
      }
    } else if (character == '"' && field.isEmpty()) {
      quoted = true;
    } else if (character == ',') {
      fields.push_back(QString::fromUtf8(field));
      field.clear();
    } else if (character != '\r' && character != '\n') {
      field.push_back(character);
    }
  }
  fields.push_back(QString::fromUtf8(field));
  return fields;
}

void testAlignsEverySceneFrameToLatestCausalGaze() {
  QTemporaryDir root;
  require(root.isValid(), "temporary directory must be valid");
  writeFile(root.filePath(QStringLiteral("Scene_timestamps.csv")),
            "frame_index,callback_steady_seconds,wall_time_seconds,uvc_capture_time_seconds,sequence,"
            "sequence_delta,callback_dt_ms,capture_dt_ms,width,height,bytes,writer_queue_dropped_total\n"
            "0,9.900000,1,0,100,0,0,0,1920,1080,3,0\n"
            "1,10.000000,1,0,101,1,100,0,1920,1080,3,0\n"
            "2,10.050000,1,0,102,1,50,0,1920,1080,3,0\n"
            "3,10.120000,1,0,103,1,70,0,1920,1080,3,0\n"
            "4,10.190000,1,0,104,1,70,0,1920,1080,3,0\n"
            "5,10.250000,1,0,105,1,60,0,1920,1080,3,0\n");
  writeFile(root.filePath(QStringLiteral("eye_tracking.csv")),
            "eye_sequence,eye_steady_seconds,mapped_gaze_valid,mapped_gaze_u_px,"
            "mapped_gaze_v_px,mapping_source\n"
            "7,9.980000,1,100.5,200.25,pupil_labs_geometry\n"
            "8,10.080000,1,120,220,\"cyclopean,quadratic\"\n"
            "9,10.200000,0,,,none\n");

  const etcap::SceneGazeExportResult result = etcap::writeSceneGazeCsv(
      std::filesystem::path(root.path().toStdWString()));
  require(result.ok, "valid source CSVs must export");
  require(result.sceneFrameCount == 6, "all scene frames must be exported");
  require(result.validGazeCount == 3, "only fresh valid gaze rows must count");
  require(result.dataCsvPath.filename() == L"data.csv", "export file name must be stable");

  QFile output(QString::fromStdWString(result.dataCsvPath.wstring()));
  require(output.open(QIODevice::ReadOnly), "gaze output must open");
  const QList<QByteArray> lines = output.readAll().split('\n');
  require(lines.size() == 8 && lines.back().isEmpty(),
          "output must have a header, one row per scene frame, and a final newline");
  require(lines.at(0) ==
              "scene_frame_index,scene_sequence,scene_steady_seconds,scene_capture_time_seconds,"
              "scene_width_px,scene_height_px,gaze_sample_eye_sequence,gaze_sample_steady_seconds,"
              "gaze_sample_eye_capture_time_seconds,gaze_age_ms,"
              "mapping_source,mapped_gaze_valid,mapped_gaze_u_px,mapped_gaze_v_px",
          "gaze header must be stable");

  const QStringList noEarlierGaze = parseCsvRow(lines.at(1));
  require(noEarlierGaze.size() == 14 && noEarlierGaze.at(0) == QStringLiteral("0") &&
              noEarlierGaze.at(6).isEmpty() && noEarlierGaze.at(10) == QStringLiteral("none") &&
              noEarlierGaze.at(11) == QStringLiteral("0") && noEarlierGaze.at(12).isEmpty(),
          "a scene frame before the first gaze sample must have an explicit invalid row");

  const QStringList firstFresh = parseCsvRow(lines.at(2));
  require(firstFresh.at(0) == QStringLiteral("1") && firstFresh.at(1) == QStringLiteral("101") &&
              firstFresh.at(6) == QStringLiteral("7") && firstFresh.at(10) == QStringLiteral("pupil_labs_geometry") &&
              firstFresh.at(11) == QStringLiteral("1") && firstFresh.at(12) == QStringLiteral("100.5") &&
              std::abs(firstFresh.at(9).toDouble() - 20.0) < 1e-6,
          "fresh gaze must be joined to the corresponding scene frame");

  const QStringList futureNotSelected = parseCsvRow(lines.at(3));
  require(futureNotSelected.at(6) == QStringLiteral("7") &&
              futureNotSelected.at(12) == QStringLiteral("100.5"),
          "a future gaze sample must not be selected");

  const QStringList quotedSource = parseCsvRow(lines.at(4));
  require(quotedSource.at(6) == QStringLiteral("8") &&
              quotedSource.at(10) == QStringLiteral("cyclopean,quadratic") &&
              quotedSource.at(11) == QStringLiteral("1"),
          "quoted source text must survive CSV parsing and writing");

  const QStringList stale = parseCsvRow(lines.at(5));
  require(stale.at(6) == QStringLiteral("8") && stale.at(11) == QStringLiteral("0") &&
              stale.at(12).isEmpty() && stale.at(13).isEmpty() &&
              std::abs(stale.at(9).toDouble() - 110.0) < 1e-6,
          "gaze older than 100 ms must retain identity but have empty coordinates");

  const QStringList invalid = parseCsvRow(lines.at(6));
  require(invalid.at(6) == QStringLiteral("9") && invalid.at(10) == QStringLiteral("none") &&
              invalid.at(11) == QStringLiteral("0") && invalid.at(12).isEmpty(),
          "an invalid source gaze row must stay invalid");
}

void testMalformedInputDoesNotReplaceExistingExport() {
  QTemporaryDir root;
  require(root.isValid(), "temporary directory must be valid");
  writeFile(root.filePath(QStringLiteral("Scene_timestamps.csv")),
            "frame_index,callback_steady_seconds,sequence,width,height\n"
            "not-an-index,1.0,1,1920,1080\n");
  writeFile(root.filePath(QStringLiteral("eye_tracking.csv")),
            "eye_sequence,eye_steady_seconds,mapped_gaze_valid,mapped_gaze_u_px,"
            "mapped_gaze_v_px,mapping_source\n");
  writeFile(root.filePath(QStringLiteral("data.csv")), "keep-me");

  const etcap::SceneGazeExportResult result = etcap::writeSceneGazeCsv(
      std::filesystem::path(root.path().toStdWString()));
  require(!result.ok && !result.error.isEmpty(), "malformed input must report an error");
  QFile output(root.filePath(QStringLiteral("data.csv")));
  require(output.open(QIODevice::ReadOnly) && output.readAll() == QByteArrayLiteral("keep-me"),
          "a failed export must not replace an existing completed file");
  require(!QFile::exists(root.filePath(QStringLiteral("data.csv.partial"))),
          "a failed export must clean its known partial file");
}

} // namespace

int main() {
  testAlignsEverySceneFrameToLatestCausalGaze();
  testMalformedInputDoesNotReplaceExistingExport();
  std::cout << "scene gaze export tests passed\n";
  return 0;
}
