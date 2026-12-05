#include "recording_packager.h"

#include "recording_artifacts.h"
#include "xdc_container.h"

#include <cstdlib>
#include <filesystem>
#include <iostream>

#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QDir>
#include <QtCore/QTemporaryDir>
#include <QtGui/QImage>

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

void writeReport(const QString &path) {
  QImage image(etcap::kCalibrationMappingReportWidth,
               etcap::kCalibrationMappingReportHeight, QImage::Format_RGB32);
  image.fill(Qt::black);
  require(image.save(path, "PNG"), "report fixture must save as PNG");
}

std::filesystem::path createSession(QTemporaryDir &root, const QString &name,
                                    bool rawInSubfolder = true) {
  const QString directory = root.filePath(name);
  const QString rawDirectory =
      rawInSubfolder ? (directory + QStringLiteral("/") +
                        QString::fromLatin1(etcap::kRawStreamsDirectoryName))
                     : directory;
  require(QDir().mkpath(rawDirectory), "session raw directory must be created");
  writeFile(rawDirectory + "/Scene.mjpeg", "scene");
  writeFile(rawDirectory + "/Scene_timestamps.csv",
            "frame_index,callback_steady_seconds,wall_time_seconds,uvc_capture_time_seconds,sequence,"
            "sequence_delta,callback_dt_ms,capture_dt_ms,width,height,bytes,writer_queue_dropped_total\n"
            "0,10.000000,1,0,100,0,0,0,1920,1080,5,0\n");
  writeFile(rawDirectory + "/Left Eye.mjpeg", "eye");
  writeFile(rawDirectory + "/Left Eye_timestamps.csv", "frame_index,bytes\n0,3\n");
  writeFile(rawDirectory + "/Right Eye.mjpeg", "right");
  writeFile(rawDirectory + "/Right Eye_timestamps.csv", "frame_index,bytes\n0,5\n");
  writeFile(directory + "/eye_tracking.csv",
            "eye_sequence,eye_steady_seconds,mapped_gaze_valid,mapped_gaze_u_px,"
            "mapped_gaze_v_px,mapping_source\n"
            "1,9.980000,1,320.5,240.25,pupil_labs_geometry\n");
  writeFile(directory + "/right_eye_tracking.csv", "eye_sequence\n2\n");
  writeFile(directory + "/active_mapping.json", "{}");
  writeFile(directory + "/calibration_report.json", "{\"model_id\":\"map_t6\"}");
  writeFile(directory + "/quality_report.json", "{\"overall_grade\":\"PASS\"}");
  writeFile(directory + "/quality_report.html", "<html><body>PASS</body></html>");
  writeFile(directory + "/session_meta.json", "{\"kit\":\"pro-v1\"}");
  writeReport(directory + "/calibration_mapping_report.png");
  return std::filesystem::path(directory.toStdWString());
}

void verifyPackagedSessionLayout(const std::filesystem::path &session,
                                 const etcap::RecordingPackageResult &result) {
  require(result.ok, "complete session must package");
  require(std::filesystem::exists(result.xdcPath), "final XDC must exist");
  require(result.reportPath.empty(), "calibration report must be packed inside XDC, not left loose");
  require(result.xdcPath.extension() == L".xdc", "final extension must be xdc");
  require(result.xdcPath.filename() == L"recording.xdc", "XDC must use the session name");
  require(result.outputDirectory == session, "result must expose the completed output folder");
  require(result.xdcPath.parent_path() == session, "XDC must be inside the output folder");
  require(std::filesystem::is_directory(session), "completed output folder must remain");
  const QStringList outputFiles =
      QDir(QString::fromStdWString(session.wstring()))
          .entryList(QDir::Files | QDir::NoDotAndDotDot, QDir::Name);
  require(outputFiles.size() == 1 && outputFiles.contains(QStringLiteral("recording.xdc")),
          "completed folder root must contain ONLY the .xdc file");
  const std::filesystem::path rawDir = session / etcap::kRawStreamsDirectoryName;
  require(!std::filesystem::exists(rawDir),
          "raw subfolder must be cleaned up after XDC packaging succeeds");
  require(!std::filesystem::exists(session / L"Scene.mjpeg") &&
              !std::filesystem::exists(session / L"Left Eye.mjpeg") &&
              !std::filesystem::exists(session / L"Right Eye.mjpeg") &&
              !std::filesystem::exists(session / L"eye_tracking.csv") &&
              !std::filesystem::exists(session / L"right_eye_tracking.csv") &&
              !std::filesystem::exists(session / L"active_mapping.json") &&
              !std::filesystem::exists(session / L"calibration_mapping_report.png") &&
              !std::filesystem::exists(session / L"data.csv") &&
              !std::filesystem::exists(session / L"calibration_report.json") &&
              !std::filesystem::exists(session / L"quality_report.html") &&
              !std::filesystem::exists(session / L"quality_report.json") &&
              !std::filesystem::exists(session / L"session_meta.json"),
          "all raw streams and auxiliary files must be removed once packed into XDC");
  QString error;
  require(etcap::validateXdcArchive(result.xdcPath, &error), "final XDC must validate");
  etcap::XdcArchive archive;
  require(archive.open(result.xdcPath, &error), "final XDC must reopen cleanly");
  const QByteArray dataBytes = archive.readEntry(QByteArrayLiteral("data.csv"), &error);
  require(dataBytes.count('\n') == 2 && dataBytes.contains("0,100,10"),
          "embedded data.csv must contain one row aligned to the scene frame");
  require(archive.entrySize(QByteArrayLiteral("calibration_mapping_report.png")) > 0 &&
              archive.entrySize(QByteArrayLiteral("calibration_report.json")) > 0 &&
              archive.entrySize(QByteArrayLiteral("quality_report.html")) > 0 &&
              archive.entrySize(QByteArrayLiteral("quality_report.json")) > 0 &&
              archive.entrySize(QByteArrayLiteral("session_meta.json")) > 0,
          "all auxiliary files must be readable from inside the XDC container");
}

void testPackagesIntoSixFileOutputDirectory() {
  QTemporaryDir root;
  require(root.isValid(), "temporary root must be valid");
  const std::filesystem::path session = createSession(root, QStringLiteral("recording"), true);
  const etcap::RecordingPackageResult result = etcap::packageRecordingSession(session);
  verifyPackagedSessionLayout(session, result);

  QTemporaryDir legacyRoot;
  require(legacyRoot.isValid(), "legacy temporary root must be valid");
  const std::filesystem::path legacySession =
      createSession(legacyRoot, QStringLiteral("recording"), false);
  const etcap::RecordingPackageResult legacyResult =
      etcap::packageRecordingSession(legacySession);
  verifyPackagedSessionLayout(legacySession, legacyResult);
}

void testFailurePreservesSourceSession() {
  QTemporaryDir root;
  require(root.isValid(), "temporary root must be valid");
  const QString directory = root.filePath(QStringLiteral("incomplete"));
  require(QDir().mkpath(directory), "incomplete session must be created");
  writeFile(directory + "/Scene.mjpeg", "scene");
  const std::filesystem::path session(directory.toStdWString());
  const etcap::RecordingPackageResult result = etcap::packageRecordingSession(session);
  require(!result.ok, "incomplete session must fail packaging");
  require(std::filesystem::exists(session), "failed session must remain recoverable");
  require(!std::filesystem::exists(session / L"incomplete.xdc"),
          "failed session must not leave a final XDC");
}

void testExistingNameSelectsSuffix() {
  QTemporaryDir root;
  require(root.isValid(), "temporary root must be valid");
  const std::filesystem::path session = createSession(root, QStringLiteral("recording"));
  writeFile(QString::fromStdWString((session / L"recording.xdc").wstring()), "existing");
  const etcap::RecordingPackageResult result = etcap::packageRecordingSession(session);
  require(result.ok, "session with colliding final name must package");
  require(result.xdcPath.filename() == L"recording1.xdc" && result.reportPath.empty(),
          "XDC collision must select the next compact numeric suffix");
}

void testExistingReportNameSelectsSuffix() {
  QTemporaryDir root;
  require(root.isValid(), "temporary root must be valid");
  const std::filesystem::path session = createSession(root, QStringLiteral("recording"));
  const etcap::RecordingPackageResult result = etcap::packageRecordingSession(session);
  require(result.ok && result.xdcPath.filename() == L"recording.xdc" &&
              result.reportPath.empty(),
          "calibration report is embedded inside XDC so no separate report PNG is emitted");
}

void testExistingPartialNamesSelectSuffixWithoutOverwrite() {
  QTemporaryDir root;
  require(root.isValid(), "temporary root must be valid");
  const std::filesystem::path session = createSession(root, QStringLiteral("recording"));
  const QString xdcPartial = QString::fromStdWString(
      (session / L"recording.xdc.partial").wstring());
  writeFile(xdcPartial, "existing-xdc-partial");
  const etcap::RecordingPackageResult result = etcap::packageRecordingSession(session);
  require(result.ok && result.xdcPath.filename() == L"recording1.xdc" &&
              result.reportPath.empty(),
          "claimed XDC partial must reserve the next compact numeric suffix");
  QFile existingPartial(xdcPartial);
  require(existingPartial.open(QIODevice::ReadOnly) &&
              existingPartial.readAll() == "existing-xdc-partial",
          "packaging must not truncate or remove a pre-existing XDC partial");
}

void testMissingOrCorruptReportPreservesSession() {
  QTemporaryDir root;
  require(root.isValid(), "temporary root must be valid");
  const std::filesystem::path missing = createSession(root, QStringLiteral("missing-report"));
  require(std::filesystem::remove(missing / L"calibration_mapping_report.png"),
          "report fixture must be removable");
  const etcap::RecordingPackageResult missingResult =
      etcap::packageRecordingSession(missing);
  require(!missingResult.ok && std::filesystem::exists(missing),
          "missing report must fail without deleting the source session");

  const std::filesystem::path corrupt = createSession(root, QStringLiteral("corrupt-report"));
  writeFile(QString::fromStdWString(
                (corrupt / L"calibration_mapping_report.png").wstring()),
            "not-a-png");
  const etcap::RecordingPackageResult corruptResult =
      etcap::packageRecordingSession(corrupt);
  require(!corruptResult.ok && std::filesystem::exists(corrupt),
          "corrupt report must fail without deleting the source session");
}

void testHeaderOnlyStreamsArePreservedForDiagnosis() {
  QTemporaryDir root;
  require(root.isValid(), "temporary root must be valid");
  const QString directory = root.filePath(QStringLiteral("empty-recording"));
  require(QDir().mkpath(directory), "empty recording directory must be created");
  writeFile(directory + "/Scene.mjpeg", "");
  writeFile(directory + "/Scene_timestamps.csv", "frame_index,bytes\n");
  writeFile(directory + "/Left Eye.mjpeg", "");
  writeFile(directory + "/Left Eye_timestamps.csv", "frame_index,bytes\n");
  writeFile(directory + "/Right Eye.mjpeg", "");
  writeFile(directory + "/Right Eye_timestamps.csv", "frame_index,bytes\n");
  writeFile(directory + "/eye_tracking.csv", "eye_sequence\n");
  writeFile(directory + "/right_eye_tracking.csv", "eye_sequence\n");
  writeFile(directory + "/active_mapping.json", "{}");
  writeReport(directory + "/calibration_mapping_report.png");
  const std::filesystem::path session(directory.toStdWString());
  const etcap::RecordingPackageResult result = etcap::packageRecordingSession(session);
  require(!result.ok, "header-only streams must not produce a playable XDC");
  require(std::filesystem::exists(session), "header-only source files must remain recoverable");
  require(!std::filesystem::exists(session / L"empty-recording.xdc"),
          "header-only session must not leave a final XDC");
}

} // namespace

int main() {
  testPackagesIntoSixFileOutputDirectory();
  testFailurePreservesSourceSession();
  testExistingNameSelectsSuffix();
  testExistingReportNameSelectsSuffix();
  testExistingPartialNamesSelectSuffixWithoutOverwrite();
  testMissingOrCorruptReportPreservesSession();
  testHeaderOnlyStreamsArePreservedForDiagnosis();
  std::cout << "recording packager tests passed\n";
  return 0;
}
