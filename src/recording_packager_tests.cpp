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
  writeReport(directory + "/calibration_mapping_report.png");
  return std::filesystem::path(directory.toStdWString());
}

void verifyPackagedSessionLayout(const std::filesystem::path &session,
                                 const etcap::RecordingPackageResult &result) {
  require(result.ok, "complete session must package");
  require(std::filesystem::exists(result.xdcPath), "final XDC must exist");
  require(std::filesystem::exists(result.reportPath), "calibration report must exist");
  require(result.xdcPath.extension() == L".xdc", "final extension must be xdc");
  require(result.xdcPath.filename() == L"recording.xdc", "XDC must use the session name");
  require(result.reportPath.filename() == L"recording-calibration-report.png",
          "report must use the same recording stem");
  require(result.outputDirectory == session, "result must expose the completed output folder");
  require(result.xdcPath.parent_path() == session, "XDC must be inside the output folder");
  require(std::filesystem::is_directory(session), "completed output folder must remain");
  const QStringList outputFiles =
      QDir(QString::fromStdWString(session.wstring()))
          .entryList(QDir::Files | QDir::NoDotAndDotDot, QDir::Name);
  require(outputFiles.size() == 3 && outputFiles.contains(QStringLiteral("data.csv")) &&
              outputFiles.contains(QStringLiteral("recording.xdc")) &&
              outputFiles.contains(QStringLiteral("recording-calibration-report.png")),
          "completed folder root must contain XDC, data CSV, and calibration report without loose raw files");
  const std::filesystem::path rawDir = session / etcap::kRawStreamsDirectoryName;
  require(std::filesystem::is_directory(rawDir), "raw subfolder must exist");
  const QStringList rawFiles =
      QDir(QString::fromStdWString(rawDir.wstring()))
          .entryList(QDir::Files | QDir::NoDotAndDotDot, QDir::Name);
  require(rawFiles.size() == 6 &&
              rawFiles.contains(QStringLiteral("Scene.mjpeg")) &&
              rawFiles.contains(QStringLiteral("Scene_timestamps.csv")) &&
              rawFiles.contains(QStringLiteral("Left Eye.mjpeg")) &&
              rawFiles.contains(QStringLiteral("Left Eye_timestamps.csv")) &&
              rawFiles.contains(QStringLiteral("Right Eye.mjpeg")) &&
              rawFiles.contains(QStringLiteral("Right Eye_timestamps.csv")),
          "raw subfolder must contain all scene/eye MJPEGs and timestamp CSVs");
  QFile scene(QString::fromStdWString((rawDir / L"Scene.mjpeg").wstring()));
  require(scene.open(QIODevice::ReadOnly) && scene.readAll() == QByteArrayLiteral("scene"),
          "original scene MJPEG bytes must be preserved in raw subfolder");
  QFile leftEye(QString::fromStdWString((rawDir / L"Left Eye.mjpeg").wstring()));
  require(leftEye.open(QIODevice::ReadOnly) && leftEye.readAll() == QByteArrayLiteral("eye"),
          "left eye MJPEG bytes must be preserved in raw subfolder");
  QFile rightEye(QString::fromStdWString((rawDir / L"Right Eye.mjpeg").wstring()));
  require(rightEye.open(QIODevice::ReadOnly) && rightEye.readAll() == QByteArrayLiteral("right"),
          "right eye MJPEG bytes must be preserved in raw subfolder");
  QFile dataCsv(QString::fromStdWString((session / L"data.csv").wstring()));
  require(dataCsv.open(QIODevice::ReadOnly), "data CSV must exist");
  const QByteArray dataBytes = dataCsv.readAll();
  require(dataBytes.count('\n') == 2 && dataBytes.contains("0,100,10"),
          "data CSV must contain one row aligned to the scene frame");
  require(!std::filesystem::exists(session / L"eye_tracking.csv") &&
              !std::filesystem::exists(session / L"right_eye_tracking.csv") &&
              !std::filesystem::exists(session / L"active_mapping.json") &&
              !std::filesystem::exists(session / L"calibration_mapping_report.png"),
          "temporary intermediates must be removed");
  QString error;
  require(etcap::validateXdcArchive(result.xdcPath, &error), "final XDC must validate");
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
  require(result.xdcPath.filename() == L"recording-1.xdc" &&
              result.reportPath.filename() == L"recording-1-calibration-report.png",
          "XDC collision must select the same deterministic suffix for both outputs");
}

void testExistingReportNameSelectsSuffix() {
  QTemporaryDir root;
  require(root.isValid(), "temporary root must be valid");
  const std::filesystem::path session = createSession(root, QStringLiteral("recording"));
  writeFile(QString::fromStdWString(
                (session / L"recording-calibration-report.png").wstring()),
            "existing");
  const etcap::RecordingPackageResult result = etcap::packageRecordingSession(session);
  require(result.ok && result.xdcPath.filename() == L"recording-1.xdc" &&
              result.reportPath.filename() == L"recording-1-calibration-report.png",
          "report collision must select the same suffix for both outputs");
}

void testExistingPartialNamesSelectSuffixWithoutOverwrite() {
  QTemporaryDir root;
  require(root.isValid(), "temporary root must be valid");
  const std::filesystem::path session = createSession(root, QStringLiteral("recording"));
  const QString xdcPartial = QString::fromStdWString(
      (session / L"recording.xdc.partial").wstring());
  writeFile(xdcPartial, "existing-xdc-partial");
  const etcap::RecordingPackageResult result = etcap::packageRecordingSession(session);
  require(result.ok && result.xdcPath.filename() == L"recording-1.xdc" &&
              result.reportPath.filename() == L"recording-1-calibration-report.png",
          "claimed XDC partial must reserve the next shared suffix");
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
