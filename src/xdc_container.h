#pragma once

#include <filesystem>
#include <functional>
#include <map>

#include <QtCore/QByteArray>
#include <QtCore/QByteArrayView>
#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QString>
#include <QtCore/QtGlobal>

namespace etcap {

using XdcEntryChunkVisitor = std::function<bool(QByteArrayView)>;

struct XdcWriteResult {
  bool ok = false;
  QString error;
};

class XdcArchive final {
public:
  [[nodiscard]] bool open(const std::filesystem::path &path, QString *error = nullptr);
  void close();
  [[nodiscard]] bool isOpen() const noexcept;
  [[nodiscard]] QList<QByteArray> entryNames() const;
  [[nodiscard]] quint64 entrySize(const QByteArray &name) const;
  [[nodiscard]] QByteArray readEntry(const QByteArray &name, QString *error = nullptr);
  [[nodiscard]] bool visitEntryChunks(const QByteArray &name,
                                      const XdcEntryChunkVisitor &visitor,
                                      QString *error = nullptr);
  [[nodiscard]] QByteArray readRange(const QByteArray &name, quint64 relativeOffset,
                                     quint64 length, QString *error = nullptr);
  [[nodiscard]] QJsonObject manifest() const;

private:
  struct Entry {
    quint16 mediaType = 0;
    quint32 flags = 0;
    quint64 offset = 0;
    quint64 size = 0;
    quint32 crc32 = 0;
  };

  std::filesystem::path path_;
  std::map<QByteArray, Entry> entries_;
  QJsonObject manifest_;
};

[[nodiscard]] XdcWriteResult writeXdcArchive(const std::filesystem::path &sessionDirectory,
                                             const std::filesystem::path &partialPath);
[[nodiscard]] bool validateXdcArchive(const std::filesystem::path &path,
                                      QString *error = nullptr);

} // namespace etcap
