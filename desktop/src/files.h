#pragma once
#include "crypto.h"
#include <QList>
#include <QStringList>
#include <atomic>
#include <memory>

namespace PaDesk::Files {
constexpr qint64 chunkSize = 4194304;
constexpr qint64 maxSize = 8LL * 1024 * 1024 * 1024 * 1024;
constexpr qsizetype maxEntries = 10000;
using Stop = std::shared_ptr<std::atomic_bool>;

struct Entry {
    QString path;
    QString output;
    qint64 size = 0;
    qint64 offset = 0;
    QByteArray hash;
    bool dir = false;
};
struct Manifest {
    QString id;
    QString name;
    QByteArray key;
    qint64 size = 0;
    QList<Entry> entries;
    QList<QByteArray> chunkHashes; // local snapshot only
    QByteArray thumb; // optional 16 KiB JPEG inside the encrypted manifest, never a URL
    bool folder() const;
    int count() const;
    qint64 chunkBytes(int index) const;
    QByteArray aad(int index) const;
    QJsonObject toJson(bool local = false) const;
};

bool safeRelativePath(const QString &path);
bool safeSource(const QString &absolute);
bool safeToOpen(const QString &path);
QString prettySize(qint64 bytes);
QString fileKind(const QString &path, bool folder);
QString thumbnail(const QString &path);
QString inlineThumbnail(const Manifest &manifest);
Result<QByteArray> verifiedImage(const QString &path, const Manifest &manifest);
Result<Manifest> parse(const QJsonObject &manifest, bool local = false);
Result<Manifest> scan(const QString &absolute, const QString &id, const Stop &stop = {});
Result<QByteArray> readEncrypted(const Manifest &manifest, const QString &source, int index,
                                 const Stop &stop = {});
QString saveChunk(const Manifest &manifest, const QString &cache, int index,
                  const QByteArray &box, const QByteArray &sha);
Result<QList<int>> available(const Manifest &manifest, const QString &cache, const Stop &stop = {});
Result<QString> publish(const Manifest &manifest, const QString &cache, const QString &destination,
                        const Stop &stop = {});
void cleanCache(const QString &cache, int count);
} // namespace PaDesk::Files
