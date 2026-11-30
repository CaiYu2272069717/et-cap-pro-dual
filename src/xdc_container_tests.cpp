#include "xdc_container.h"

#include <array>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <limits>
#include <vector>

#include <QtCore/QFile>
#include <QtCore/QDir>
#include <QtCore/QJsonObject>
#include <QtCore/QTemporaryDir>

namespace {

void require(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    std::exit(1);
  }
}

quint16 readLe16(const QByteArray &bytes, qsizetype offset) {
  const auto first = static_cast<unsigned char>(bytes.at(offset));
  const auto second = static_cast<unsigned char>(bytes.at(offset + 1));
  return static_cast<quint16>(first | static_cast<quint16>(second << 8U));
}

quint32 readLe32(const QByteArray &bytes, qsizetype offset) {
  quint32 value = 0;
  for (int index = 0; index < 4; ++index) {
    value |= static_cast<quint32>(static_cast<unsigned char>(bytes.at(offset + index)))
             << (index * 8U);
  }
  return value;
}

quint64 readLe64(const QByteArray &bytes, qsizetype offset) {
  quint64 value = 0;
  for (int index = 0; index < 8; ++index) {
    value |= static_cast<quint64>(static_cast<unsigned char>(bytes.at(offset + index)))
             << (index * 8U);
  }
  return value;
}

void putLe16(QByteArray *bytes, qsizetype offset, quint16 value) {
  (*bytes)[offset] = static_cast<char>(value & 0xFFU);
  (*bytes)[offset + 1] = static_cast<char>((value >> 8U) & 0xFFU);
}

void putLe32(QByteArray *bytes, qsizetype offset, quint32 value) {
  for (int index = 0; index < 4; ++index) {
    (*bytes)[offset + index] = static_cast<char>((value >> (index * 8U)) & 0xFFU);
  }
}

void putLe64(QByteArray *bytes, qsizetype offset, quint64 value) {
  for (int index = 0; index < 8; ++index) {
    (*bytes)[offset + index] = static_cast<char>((value >> (index * 8U)) & 0xFFU);
  }
}

quint32 crc32(const QByteArray &bytes) {
  quint32 crc = 0xFFFFFFFFU;
  for (const char character : bytes) {
    crc ^= static_cast<unsigned char>(character);
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc >> 1U) ^ ((crc & 1U) != 0U ? 0xEDB88320U : 0U);
    }
  }
  return crc ^ 0xFFFFFFFFU;
}

QByteArray readFile(const QString &path) {
  QFile file(path);
  require(file.open(QIODevice::ReadOnly), "test archive must be readable");
  return file.readAll();
}

void writeFile(const QString &path, const QByteArray &bytes) {
  QFile file(path);
  require(file.open(QIODevice::WriteOnly | QIODevice::Truncate), "test file must be writable");
  require(file.write(bytes) == bytes.size(), "test file write must be complete");
  file.close();
}

struct DirectoryRecord {
  qsizetype fixedOffset = 0;
  qsizetype nameOffset = 0;
  quint16 nameLength = 0;
  QByteArray name;
};

std::vector<DirectoryRecord> directoryRecords(const QByteArray &archive) {
  const quint64 directoryOffset = readLe64(archive, 32);
  const quint32 entryCount = readLe32(archive, 12);
  require(directoryOffset <= static_cast<quint64>(archive.size()), "directory offset fixture bound");
  qsizetype cursor = static_cast<qsizetype>(directoryOffset);
  std::vector<DirectoryRecord> records;
  for (quint32 index = 0; index < entryCount; ++index) {
    require(cursor + 32 <= archive.size(), "directory record fixture bound");
    DirectoryRecord record;
    record.fixedOffset = cursor;
    record.nameLength = readLe16(archive, cursor);
    record.nameOffset = cursor + 32;
    require(record.nameOffset + record.nameLength <= archive.size(), "directory name fixture bound");
    record.name = archive.mid(record.nameOffset, record.nameLength);
    records.push_back(record);
    cursor = record.nameOffset + record.nameLength;
  }
  return records;
}

DirectoryRecord findRecord(const QByteArray &archive, const QByteArray &name) {
  for (const DirectoryRecord &record : directoryRecords(archive)) {
    if (record.name == name) {
      return record;
    }
  }
  require(false, "named fixture directory record must exist");
  return {};
}

void replaceEntryPayloadAndCrc(QByteArray *archive, const QByteArray &name,
                               const QByteArray &replacement) {
  const DirectoryRecord record = findRecord(*archive, name);
  const quint64 offset = readLe64(*archive, record.fixedOffset + 8);
  const quint64 size = readLe64(*archive, record.fixedOffset + 16);
  require(size == static_cast<quint64>(replacement.size()), "replacement fixture size must match");
  archive->replace(static_cast<qsizetype>(offset), static_cast<qsizetype>(size), replacement);
  putLe32(archive, record.fixedOffset + 24, crc32(replacement));
}

struct Fixture {
  QTemporaryDir root;
  QString sessionPath;
  QString archivePath;

  explicit Fixture(bool includeRightEye = true, bool includeRightTracking = true) {
    require(root.isValid(), "temporary directory must be valid");
    sessionPath = root.filePath(QStringLiteral("session-alpha"));
    require(QDir().mkpath(sessionPath), "session directory must be created");
    writeFile(sessionPath + QStringLiteral("/Scene.mjpeg"), QByteArrayLiteral("scene-jpeg"));
    writeFile(sessionPath + QStringLiteral("/Scene_timestamps.csv"),
              QByteArrayLiteral("bytes\n10\n"));
    writeFile(sessionPath + QStringLiteral("/Left Eye.mjpeg"), QByteArrayLiteral("left-eye"));
    writeFile(sessionPath + QStringLiteral("/Left Eye_timestamps.csv"),
              QByteArrayLiteral("bytes\n8\n"));
    if (includeRightEye) {
      writeFile(sessionPath + QStringLiteral("/Right Eye.mjpeg"), QByteArrayLiteral("right-eye"));
      writeFile(sessionPath + QStringLiteral("/Right Eye_timestamps.csv"),
                QByteArrayLiteral("bytes\n9\n"));
      require(QFile::exists(sessionPath + QStringLiteral("/Right Eye.mjpeg")),
              "right-eye fixture video must exist before packaging");
      if (includeRightTracking) {
        writeFile(sessionPath + QStringLiteral("/right_eye_tracking.csv"),
                  QByteArrayLiteral("eye_sequence\n2\n"));
      }
    }
    writeFile(sessionPath + QStringLiteral("/eye_tracking.csv"),
              QByteArrayLiteral("eye_sequence,error\n1,\"none\"\n"));
    writeFile(sessionPath + QStringLiteral("/active_mapping.json"),
              QByteArrayLiteral("{\"schema_version\":2,\"active\":false}"));
    archivePath = root.filePath(QStringLiteral("session-alpha.xdc.partial"));
    const auto result = etcap::writeXdcArchive(
        std::filesystem::path(sessionPath.toStdWString()),
        std::filesystem::path(archivePath.toStdWString()));
    if (!result.ok) {
      std::cerr << result.error.toUtf8().constData() << '\n';
    }
    require(result.ok, "canonical session must package");
  }
};

void requireOpenFails(const QString &path, const char *message) {
  etcap::XdcArchive archive;
  QString error;
  require(!archive.open(std::filesystem::path(path.toStdWString()), &error) && !error.isEmpty(),
          message);
  require(!archive.isOpen(), "failed open must leave archive closed");
}

void testRoundTripAndRanges() {
  Fixture fixture;
  const QByteArray rawArchive = readFile(fixture.archivePath);
  require(rawArchive.size() >= 48 && rawArchive.first(4) == QByteArrayLiteral("XDC1") &&
              readLe16(rawArchive, 4) == 1 && readLe16(rawArchive, 6) == 0 &&
              readLe32(rawArchive, 8) == 0 && readLe32(rawArchive, 12) == 10 &&
              readLe64(rawArchive, 16) == 48 &&
              readLe64(rawArchive, 32) + readLe64(rawArchive, 40) ==
                  static_cast<quint64>(rawArchive.size()),
          "writer must emit the exact little-endian XDC v1 header contract");
  etcap::XdcArchive archive;
  QString error;
  require(archive.open(std::filesystem::path(fixture.archivePath.toStdWString()), &error),
          "written archive must reopen");
  require(archive.isOpen(), "opened archive must report open");
  require(archive.entrySize(QByteArrayLiteral("Scene.mjpeg")) == 10,
          "scene entry size must round-trip");
  require(archive.readEntry(QByteArrayLiteral("Scene.mjpeg"), &error) ==
              QByteArrayLiteral("scene-jpeg"),
          "scene payload must round-trip");
  require(archive.readEntry(QByteArrayLiteral("Right Eye.mjpeg"), &error) ==
              QByteArrayLiteral("right-eye"),
          "right-eye payload must round-trip");
  require(archive.readEntry(QByteArrayLiteral("right_eye_tracking.csv"), &error) ==
              QByteArrayLiteral("eye_sequence\n2\n"),
          "right-eye tracking payload must round-trip");
  QByteArray streamedScene;
  int streamedChunks = 0;
  require(archive.visitEntryChunks(
              QByteArrayLiteral("Scene.mjpeg"),
              [&](QByteArrayView chunk) {
                streamedScene.append(chunk.data(), chunk.size());
                ++streamedChunks;
                return true;
              },
              &error) &&
              streamedScene == QByteArrayLiteral("scene-jpeg") && streamedChunks == 1,
          "entry chunk visitor must stream the exact payload while validating CRC-32");
  require(archive.readRange(QByteArrayLiteral("Scene.mjpeg"), 2, 4, &error) ==
              QByteArrayLiteral("ene-"),
          "bounded range must round-trip");
  require(archive.readRange(QByteArrayLiteral("Scene.mjpeg"), 10, 0, &error).isEmpty() &&
              error.isEmpty(),
          "empty range at entry end must be valid");
  require(archive.manifest().value(QStringLiteral("schema_version")).toInt() == 3 &&
              archive.manifest().value(QStringLiteral("application")).toString() ==
                  QStringLiteral("XDCLAB Eye Tracking") &&
              archive.manifest().value(QStringLiteral("session_name")).toString() ==
                  QStringLiteral("session-alpha"),
          "manifest values must round-trip");
  require(etcap::validateXdcArchive(std::filesystem::path(fixture.archivePath.toStdWString()),
                                    &error),
          "production archive validation must accept the fixture");
  archive.close();
  require(!archive.isOpen() && archive.manifest().isEmpty(),
          "close must clear archive state");
}

void testLegacySingleEyeArchiveRemainsReadable() {
  Fixture fixture(false);
  etcap::XdcArchive archive;
  QString error;
  require(archive.open(std::filesystem::path(fixture.archivePath.toStdWString()), &error),
          "legacy seven-entry archive must remain readable");
  require(archive.manifest().value(QStringLiteral("schema_version")).toInt() == 1,
          "single-eye source must retain manifest schema v1");
  require(archive.entrySize(QByteArrayLiteral("Right Eye.mjpeg")) == 0,
          "legacy archive must not invent a right-eye stream");
}

void testSchemaTwoBinocularArchiveRemainsReadable() {
  Fixture fixture(true, false);
  etcap::XdcArchive archive;
  QString error;
  require(archive.open(std::filesystem::path(fixture.archivePath.toStdWString()), &error),
          "nine-entry binocular archive must remain readable");
  require(archive.manifest().value(QStringLiteral("schema_version")).toInt() == 2,
          "binocular source without right analysis must retain manifest schema v2");
  require(archive.entrySize(QByteArrayLiteral("Right Eye.mjpeg")) > 0 &&
              archive.entrySize(QByteArrayLiteral("right_eye_tracking.csv")) == 0,
          "schema v2 must expose right video without inventing right analysis");
}

void testPartialRightEyePairFails() {
  QTemporaryDir root;
  require(root.isValid(), "partial-right temporary directory must be valid");
  const QString session = root.filePath(QStringLiteral("partial-right"));
  require(QDir().mkpath(session), "partial-right session directory must be created");
  writeFile(session + QStringLiteral("/Scene.mjpeg"), QByteArrayLiteral("scene"));
  writeFile(session + QStringLiteral("/Scene_timestamps.csv"), QByteArrayLiteral("bytes\n5\n"));
  writeFile(session + QStringLiteral("/Left Eye.mjpeg"), QByteArrayLiteral("left"));
  writeFile(session + QStringLiteral("/Left Eye_timestamps.csv"), QByteArrayLiteral("bytes\n4\n"));
  writeFile(session + QStringLiteral("/Right Eye.mjpeg"), QByteArrayLiteral("right"));
  writeFile(session + QStringLiteral("/eye_tracking.csv"), QByteArrayLiteral("eye_sequence\n"));
  writeFile(session + QStringLiteral("/active_mapping.json"), QByteArrayLiteral("{}"));
  const QString partial = root.filePath(QStringLiteral("partial-right.xdc.partial"));
  const auto result = etcap::writeXdcArchive(std::filesystem::path(session.toStdWString()),
                                              std::filesystem::path(partial.toStdWString()));
  require(!result.ok && !result.error.isEmpty() && !QFile::exists(partial),
          "a partial right-eye source pair must fail without producing an archive");
}

void testRightTrackingWithoutRightStreamFails() {
  QTemporaryDir root;
  require(root.isValid(), "orphan-right-tracking temporary directory must be valid");
  const QString session = root.filePath(QStringLiteral("orphan-right-tracking"));
  require(QDir().mkpath(session), "orphan-right-tracking session directory must be created");
  writeFile(session + QStringLiteral("/Scene.mjpeg"), QByteArrayLiteral("scene"));
  writeFile(session + QStringLiteral("/Scene_timestamps.csv"), QByteArrayLiteral("bytes\n5\n"));
  writeFile(session + QStringLiteral("/Left Eye.mjpeg"), QByteArrayLiteral("left"));
  writeFile(session + QStringLiteral("/Left Eye_timestamps.csv"), QByteArrayLiteral("bytes\n4\n"));
  writeFile(session + QStringLiteral("/eye_tracking.csv"), QByteArrayLiteral("eye_sequence\n"));
  writeFile(session + QStringLiteral("/right_eye_tracking.csv"),
            QByteArrayLiteral("eye_sequence\n"));
  writeFile(session + QStringLiteral("/active_mapping.json"), QByteArrayLiteral("{}"));
  const QString partial = root.filePath(QStringLiteral("orphan-right-tracking.xdc.partial"));
  const auto result = etcap::writeXdcArchive(std::filesystem::path(session.toStdWString()),
                                              std::filesystem::path(partial.toStdWString()));
  require(!result.ok && !result.error.isEmpty() && !QFile::exists(partial),
          "right-eye analysis without its raw stream pair must fail packaging");
}

void testPayloadTamperFailsCrc() {
  Fixture fixture;
  QByteArray bytes = readFile(fixture.archivePath);
  const qsizetype payload = bytes.indexOf(QByteArrayLiteral("scene-jpeg"));
  require(payload >= 48, "scene fixture payload must be found");
  bytes[payload] = bytes.at(payload) == 's' ? 'S' : 's';
  writeFile(fixture.archivePath, bytes);
  requireOpenFails(fixture.archivePath, "payload tampering must fail with an error");
}

void testTruncatedDirectoryFails() {
  Fixture fixture;
  QByteArray bytes = readFile(fixture.archivePath);
  bytes.chop(1);
  writeFile(fixture.archivePath, bytes);
  requireOpenFails(fixture.archivePath, "truncated directory must fail with an error");
}

void testWrongMagicAndVersionFail() {
  Fixture magicFixture;
  QByteArray bytes = readFile(magicFixture.archivePath);
  bytes.replace(0, 4, QByteArray("PK\x03\x04", 4));
  writeFile(magicFixture.archivePath, bytes);
  requireOpenFails(magicFixture.archivePath, "wrong magic must fail with an error");

  Fixture versionFixture;
  bytes = readFile(versionFixture.archivePath);
  putLe16(&bytes, 4, 2);
  writeFile(versionFixture.archivePath, bytes);
  requireOpenFails(versionFixture.archivePath, "unknown major version must fail with an error");
}

void testOutOfBoundsReadAndEntryRangeFail() {
  Fixture fixture;
  etcap::XdcArchive archive;
  QString error;
  require(archive.open(std::filesystem::path(fixture.archivePath.toStdWString()), &error),
          "range test archive must open");
  require(archive.readRange(QByteArrayLiteral("Scene.mjpeg"), 8, 3, &error).isEmpty() &&
              !error.isEmpty(),
          "range past entry end must fail with an error");
  error.clear();
  require(archive.readRange(QByteArrayLiteral("Scene.mjpeg"), 11, 0, &error).isEmpty() &&
              !error.isEmpty(),
          "relative offset past entry end must fail with an error");

  QByteArray bytes = readFile(fixture.archivePath);
  const DirectoryRecord scene = findRecord(bytes, QByteArrayLiteral("Scene.mjpeg"));
  putLe64(&bytes, scene.fixedOffset + 16, std::numeric_limits<quint64>::max());
  writeFile(fixture.archivePath, bytes);
  requireOpenFails(fixture.archivePath, "out-of-file entry range must fail with an error");
}

void testMissingSourceProducesNoArchive() {
  QTemporaryDir root;
  require(root.isValid(), "missing-entry temporary directory must be valid");
  const QString session = root.filePath(QStringLiteral("missing"));
  require(QDir().mkpath(session), "missing-entry session directory must be created");
  const std::array<std::pair<QString, QByteArray>, 5> files = {{
      {QStringLiteral("Scene.mjpeg"), QByteArrayLiteral("scene")},
      {QStringLiteral("Scene_timestamps.csv"), QByteArrayLiteral("bytes\n5\n")},
      {QStringLiteral("Left Eye.mjpeg"), QByteArrayLiteral("eye")},
      {QStringLiteral("Left Eye_timestamps.csv"), QByteArrayLiteral("bytes\n3\n")},
      {QStringLiteral("eye_tracking.csv"), QByteArrayLiteral("eye_sequence\n")},
  }};
  for (const auto &file : files) {
    writeFile(session + QLatin1Char('/') + file.first, file.second);
  }
  const QString partial = root.filePath(QStringLiteral("missing.xdc.partial"));
  const auto result = etcap::writeXdcArchive(std::filesystem::path(session.toStdWString()),
                                              std::filesystem::path(partial.toStdWString()));
  require(!result.ok && !result.error.isEmpty() && !QFile::exists(partial),
          "missing canonical input must fail without producing an archive");
}

void testNonCanonicalAndDuplicateNamesFail() {
  Fixture unsafeFixture;
  QByteArray bytes = readFile(unsafeFixture.archivePath);
  const DirectoryRecord scene = findRecord(bytes, QByteArrayLiteral("Scene.mjpeg"));
  require(scene.nameLength == 11, "unsafe replacement fixture length");
  bytes.replace(scene.nameOffset, scene.nameLength, QByteArrayLiteral("../evil.bin"));
  writeFile(unsafeFixture.archivePath, bytes);
  requireOpenFails(unsafeFixture.archivePath, "unsafe non-canonical name must fail");

  Fixture duplicateFixture;
  bytes = readFile(duplicateFixture.archivePath);
  const DirectoryRecord duplicateScene = findRecord(bytes, QByteArrayLiteral("Scene.mjpeg"));
  const QByteArray duplicateName = QByteArrayLiteral("manifest.json");
  bytes.replace(duplicateScene.nameOffset, duplicateScene.nameLength, duplicateName);
  putLe16(&bytes, duplicateScene.fixedOffset, static_cast<quint16>(duplicateName.size()));
  putLe64(&bytes, 40, readLe64(bytes, 40) +
                         static_cast<quint64>(duplicateName.size() - duplicateScene.nameLength));
  writeFile(duplicateFixture.archivePath, bytes);
  requireOpenFails(duplicateFixture.archivePath, "duplicate canonical name must fail");
}

void testOverlappingEntriesAndReservedFieldsFail() {
  Fixture overlapFixture;
  QByteArray bytes = readFile(overlapFixture.archivePath);
  const DirectoryRecord manifest = findRecord(bytes, QByteArrayLiteral("manifest.json"));
  const DirectoryRecord scene = findRecord(bytes, QByteArrayLiteral("Scene.mjpeg"));
  putLe64(&bytes, scene.fixedOffset + 8, readLe64(bytes, manifest.fixedOffset + 8));
  writeFile(overlapFixture.archivePath, bytes);
  requireOpenFails(overlapFixture.archivePath, "overlapping entry ranges must fail");

  Fixture reservedFixture;
  bytes = readFile(reservedFixture.archivePath);
  const DirectoryRecord reservedScene = findRecord(bytes, QByteArrayLiteral("Scene.mjpeg"));
  putLe32(&bytes, reservedScene.fixedOffset + 28, 1);
  writeFile(reservedFixture.archivePath, bytes);
  requireOpenFails(reservedFixture.archivePath, "non-zero reserved field must fail");
}

void testMalformedManifestAndTimestampOverflowFail() {
  Fixture manifestFixture;
  QByteArray bytes = readFile(manifestFixture.archivePath);
  const DirectoryRecord manifest = findRecord(bytes, QByteArrayLiteral("manifest.json"));
  const quint64 manifestOffset = readLe64(bytes, manifest.fixedOffset + 8);
  const quint64 manifestSize = readLe64(bytes, manifest.fixedOffset + 16);
  QByteArray malformed = bytes.mid(static_cast<qsizetype>(manifestOffset),
                                   static_cast<qsizetype>(manifestSize));
  require(!malformed.isEmpty() && malformed.front() == '{', "manifest fixture must be JSON object");
  malformed[0] = '[';
  replaceEntryPayloadAndCrc(&bytes, QByteArrayLiteral("manifest.json"), malformed);
  writeFile(manifestFixture.archivePath, bytes);
  requireOpenFails(manifestFixture.archivePath, "malformed manifest JSON must fail");

  Fixture timestampFixture;
  bytes = readFile(timestampFixture.archivePath);
  replaceEntryPayloadAndCrc(&bytes, QByteArrayLiteral("Scene_timestamps.csv"),
                            QByteArrayLiteral("bytes\n99\n"));
  writeFile(timestampFixture.archivePath, bytes);
  requireOpenFails(timestampFixture.archivePath,
                   "timestamp cumulative bytes beyond MJPEG must fail");
}

void testTimestampStreamMustContainACompleteFrame() {
  QTemporaryDir root;
  require(root.isValid(), "empty-stream temporary directory must be valid");
  const QString session = root.filePath(QStringLiteral("empty-stream"));
  require(QDir().mkpath(session), "empty-stream session must be created");
  writeFile(session + QStringLiteral("/Scene.mjpeg"), QByteArray());
  writeFile(session + QStringLiteral("/Scene_timestamps.csv"), QByteArrayLiteral("bytes\n"));
  writeFile(session + QStringLiteral("/Left Eye.mjpeg"), QByteArrayLiteral("eye"));
  writeFile(session + QStringLiteral("/Left Eye_timestamps.csv"), QByteArrayLiteral("bytes\n3\n"));
  writeFile(session + QStringLiteral("/eye_tracking.csv"), QByteArrayLiteral("eye_sequence\n"));
  writeFile(session + QStringLiteral("/active_mapping.json"), QByteArrayLiteral("{}"));
  const QString archivePath = root.filePath(QStringLiteral("empty-stream.xdc.partial"));
  const auto result = etcap::writeXdcArchive(std::filesystem::path(session.toStdWString()),
                                              std::filesystem::path(archivePath.toStdWString()));
  require(result.ok, "empty stream fixture must serialize before semantic validation");
  requireOpenFails(archivePath, "header-only timestamp streams must fail validation");
}

void testTimestampRowsMustReferenceNonEmptyFrames() {
  QTemporaryDir root;
  require(root.isValid(), "zero-frame temporary directory must be valid");
  const QString session = root.filePath(QStringLiteral("zero-frame"));
  require(QDir().mkpath(session), "zero-frame session must be created");
  writeFile(session + QStringLiteral("/Scene.mjpeg"), QByteArray());
  writeFile(session + QStringLiteral("/Scene_timestamps.csv"), QByteArrayLiteral("bytes\n0\n"));
  writeFile(session + QStringLiteral("/Left Eye.mjpeg"), QByteArrayLiteral("eye"));
  writeFile(session + QStringLiteral("/Left Eye_timestamps.csv"), QByteArrayLiteral("bytes\n3\n"));
  writeFile(session + QStringLiteral("/eye_tracking.csv"), QByteArrayLiteral("eye_sequence\n"));
  writeFile(session + QStringLiteral("/active_mapping.json"), QByteArrayLiteral("{}"));
  const QString archivePath = root.filePath(QStringLiteral("zero-frame.xdc.partial"));
  const auto result = etcap::writeXdcArchive(std::filesystem::path(session.toStdWString()),
                                              std::filesystem::path(archivePath.toStdWString()));
  require(result.ok, "zero-frame fixture must serialize before semantic validation");
  requireOpenFails(archivePath, "a zero-byte timestamp frame must fail validation");
}

} // namespace

int main() {
  testRoundTripAndRanges();
  testLegacySingleEyeArchiveRemainsReadable();
  testSchemaTwoBinocularArchiveRemainsReadable();
  testPartialRightEyePairFails();
  testRightTrackingWithoutRightStreamFails();
  testPayloadTamperFailsCrc();
  testTruncatedDirectoryFails();
  testWrongMagicAndVersionFail();
  testOutOfBoundsReadAndEntryRangeFail();
  testMissingSourceProducesNoArchive();
  testNonCanonicalAndDuplicateNamesFail();
  testOverlappingEntriesAndReservedFieldsFail();
  testMalformedManifestAndTimestampOverflowFail();
  testTimestampStreamMustContainACompleteFrame();
  testTimestampRowsMustReferenceNonEmptyFrames();
  std::cout << "xdc container tests passed\n";
  return 0;
}
