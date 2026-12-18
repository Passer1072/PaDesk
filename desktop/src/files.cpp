#include "files.h"
#include <QBuffer>
#include "network/blockhash.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QPainter>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <algorithm>
#include <filesystem>
#ifdef Q_OS_WIN
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#elif defined(Q_OS_LINUX)
#include <fcntl.h>
#include <linux/openat2.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace PaDesk::Files {
namespace {
namespace fs = std::filesystem;
const QString invalidManifest = QStringLiteral("附件清单格式错误，已停止处理。");
const QString hashError = QStringLiteral("无法计算文件校验值，已停止传输。");
const QString changed = QStringLiteral("源文件缺失、已变更或不可安全读取，请重新发送。");
const QString stopped = QStringLiteral("任务已暂停。");
const QString diskError = QStringLiteral("无法写入文件，请检查磁盘空间和目录权限。");
bool halted(const Stop &stop) { return stop && stop->load(); }
bool symlink(const QFileInfo &info) {
    if (info.isSymLink()) return true;
#ifdef Q_OS_WIN
    const auto path = QDir::toNativeSeparators(info.absoluteFilePath());
    const DWORD attrs = GetFileAttributesW(reinterpret_cast<LPCWSTR>(path.utf16()));
    if (attrs == INVALID_FILE_ATTRIBUTES || attrs & FILE_ATTRIBUTE_REPARSE_POINT) return true;
#endif
    return false;
}
bool openSource(QFile &file, const QString &path) {
    if (!safeSource(path)) return false;
#ifdef Q_OS_WIN
    const auto native = QDir::toNativeSeparators(QDir::cleanPath(path));
    HANDLE handle = CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()), GENERIC_READ,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION details{};
    wchar_t actual[32768];
    DWORD n = GetFinalPathNameByHandleW(handle, actual, 32768, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (!n || n >= 32768 || !GetFileInformationByHandle(handle, &details) ||
        details.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY) ||
        QString::fromWCharArray(actual, static_cast<int>(n)).compare(
            QStringLiteral("\\\\?\\") + native, Qt::CaseInsensitive) != 0) {
        CloseHandle(handle);
        return false;
    }
    const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_RDONLY | _O_BINARY);
    if (fd < 0) { CloseHandle(handle); return false; }
    if (!file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) { _close(fd); return false; }
    return true;
#elif defined(Q_OS_LINUX)
    const auto bytes = QFile::encodeName(path);
    struct open_how how{};
    how.flags = O_RDONLY | O_CLOEXEC | O_NONBLOCK;
    how.resolve = RESOLVE_NO_SYMLINKS | RESOLVE_NO_MAGICLINKS;
    const int fd = static_cast<int>(syscall(SYS_openat2, AT_FDCWD, bytes.constData(), &how, sizeof(how)));
    if (fd < 0) return false;
    if (!file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) { close(fd); return false; }
    return true;
#else
    file.setFileName(path);
    return file.open(QIODevice::ReadOnly);
#endif
}
QString safeName(QString value) {
    value = value.normalized(QString::NormalizationForm_C);
    static const QRegularExpression disallowed(QStringLiteral(R"rx([<>:"/\\|?*\x00-\x1f\x7f\x{202a}-\x{202e}\x{2066}-\x{2069}])rx"));
    value.replace(disallowed, "_");
    while (value.endsWith('.') || value.endsWith(' ')) value.chop(1);
    static const QRegularExpression reserved(QStringLiteral(R"(^(CON|PRN|AUX|NUL|COM[1-9¹²³]|LPT[1-9¹²³])(?:\.|$))"),
                                            QRegularExpression::CaseInsensitiveOption);
    if (value.isEmpty() || reserved.match(value).hasMatch()) value.prepend('_');
    while (value.toUtf8().size() > 220) {
        const bool pair = value.endsWith(QChar::ReplacementCharacter) ? false : value.back().isLowSurrogate();
        value.chop(pair ? 2 : 1);
    }
    return value;
}
QString numbered(const QString &original, int suffix, bool directory) {
    if (suffix == 0) return original;
    const auto dot = original.lastIndexOf('.');
    const auto pos = directory || dot <= 0 ? original.size() : dot;
    return original.left(pos) + QStringLiteral(" (%1)").arg(suffix) + original.mid(pos);
}
bool noReplace(const QString &from, const QString &to) {
#ifdef Q_OS_WIN
    const auto first = QDir::toNativeSeparators(from), last = QDir::toNativeSeparators(to);
    return MoveFileExW(reinterpret_cast<LPCWSTR>(first.utf16()), reinterpret_cast<LPCWSTR>(last.utf16()),
                       MOVEFILE_WRITE_THROUGH);
#elif defined(Q_OS_LINUX)
    const auto first = QFile::encodeName(from), last = QFile::encodeName(to);
    return syscall(SYS_renameat2, AT_FDCWD, first.constData(), AT_FDCWD, last.constData(), RENAME_NOREPLACE) == 0;
#else
    return QDir().rename(from, to);
#endif
}
QString piece(const QString &cache, int index) {
    return QDir(cache).filePath(QString::number(index) + ".chunk");
}
Result<QByteArray> loadChunk(const Manifest &manifest, const QString &cache, int index) {
    QFile file;
    const auto path = piece(cache, index);
    if (!openSource(file, path) || file.size() != manifest.chunkBytes(index) + 40)
        return Result<QByteArray>::fail(QStringLiteral("本地缓存不完整，请重试下载。"));
    return decrypt(file.readAll(), manifest.aad(index), manifest.key);
}
} // namespace

bool safeSource(const QString &absolute) {
    if (!QDir::isAbsolutePath(absolute) || absolute.startsWith(':') || absolute.startsWith("//")) return false;
    const QFileInfo entry(absolute);
    if (!entry.exists() || !entry.isReadable() || (!entry.isFile() && !entry.isDir()) || symlink(entry)) return false;
    const auto canonical = entry.canonicalFilePath();
    const auto normalized = QDir::cleanPath(QDir::fromNativeSeparators(absolute));
#ifdef Q_OS_WIN
    if (normalized.mid(2).contains(':')) return false;
    return normalized.compare(canonical, Qt::CaseInsensitive) == 0;
#else
    return normalized == canonical;
#endif
}

bool safeRelativePath(const QString &path) {
    if (path.isEmpty() || path.toUtf8().size() > 4096 || path.startsWith('/') || path.contains('\\') ||
        path.contains(QChar::Null) || path.contains(':') || path.count('/') > 96) return false;
    for (const auto &part : path.split('/'))
        if (part.isEmpty() || part == "." || part == ".." || part.toUtf8().size() > 255) return false;
    return true;
}
bool safeToOpen(const QString &path) {
    static const QStringList allowed{"txt", "log", "json", "pdf", "jpg", "jpeg", "png", "webp",
        "bmp", "gif", "mp3", "mp4", "mov", "m4a", "aac", "wav", "flac", "mkv", "webm", "ogg"};
    const QFileInfo fi(path);
    return safeSource(path) && (fi.isDir() || allowed.contains(fi.suffix().toLower()));
}
QString prettySize(qint64 bytes) {
    // The drive editor, web client and published account limits all use SI units.
    // Only the label is rounded. Chunks, preflight limits and receipts use bytes.
    static const QStringList units{"B", "KB", "MB", "GB", "TB", "PB"};
    int n = 0;
    double count = static_cast<double>(qMax<qint64>(0, bytes));
    while (count >= 1000.0 && n < units.size() - 1) { count /= 1000.0; ++n; }
    return QString::number(count, 'f', n == 0 || count >= 100.0 ? 0 : 1) + " " + units.at(n);
}
QString fileKind(const QString &path, bool folder) {
    if (folder) return "folder";
    const auto ext = QFileInfo(path).suffix().toLower();
    static const QStringList images{"jpeg", "jpg", "png", "bmp", "gif", "webp", "heic", "avif"};
    static const QStringList videos{"mp4", "mov", "mkv", "webm", "avi"};
    if (images.contains(ext)) return "image";
    if (videos.contains(ext)) return "video";
    return "file";
}

// Decode only supported raster images. Rasterize a first frame with a clean background
// instead of copying original bytes, EXIF, comments or location into the small preview.
static QByteArray previewJpeg(QIODevice &device) {
    const auto head = device.peek(12);
    const QByteArray type = head.startsWith(QByteArray::fromHex("89504e470d0a1a0a")) ? "png"
        : head.startsWith(QByteArray::fromHex("ffd8ff")) ? "jpeg"
        : head.startsWith("GIF87a") || head.startsWith("GIF89a") ? "gif"
        : head.startsWith("RIFF") && head.mid(8) == "WEBP" ? "webp"
        : head.startsWith("BM") ? "bmp" : "";
    if (type.isEmpty()) return {};
    QImageReader reader(&device, type);
    reader.setAutoDetectImageFormat(false);
    reader.setAutoTransform(true);
    const auto dimensions = reader.size();
    if (dimensions.isEmpty() || qint64(dimensions.width()) * dimensions.height() > 32000000 ||
        dimensions.width() > 16384 || dimensions.height() > 16384) return {};
    if (dimensions.width() > 384 || dimensions.height() > 384)
        reader.setScaledSize(dimensions.scaled(384, 384, Qt::KeepAspectRatio));
    const QImage image = reader.read();
    if (image.isNull()) return {};
    for (int edge : {384, 288, 192, 128}) {
        const auto size = qMax(image.width(), image.height()) > edge
            ? image.size().scaled(edge, edge, Qt::KeepAspectRatio) : image.size();
        QImage raster(size.expandedTo(QSize(1, 1)), QImage::Format_RGB32);
        if (raster.isNull()) return {};
        raster.fill(Qt::white);
        {
            QPainter paint(&raster);
            paint.setRenderHint(QPainter::SmoothPixmapTransform);
            paint.drawImage(raster.rect(), image);
        }
        QByteArray output;
        QBuffer buffer(&output);
        if (!buffer.open(QIODevice::WriteOnly) || !raster.save(&buffer, "JPEG", edge == 384 ? 74 : 56)) return {};
        if (output.size() <= 16384) return output;
    }
    return {};
}

QString thumbnail(const QString &path) {
    QFile f;
    if (!openSource(f, path) || f.size() > 32 * 1024 * 1024) return {};
    const auto jpeg = previewJpeg(f);
    if (jpeg.isEmpty()) return {};
    return "data:image/jpeg;base64," + QString::fromLatin1(jpeg.toBase64());
}

QString inlineThumbnail(const Manifest &manifest) {
    if (manifest.thumb.isEmpty() || manifest.thumb.size() > 16384 ||
        fileKind(manifest.name, manifest.folder()) != "image") return {};
    QBuffer source;
    source.setData(manifest.thumb);
    if (!source.open(QIODevice::ReadOnly)) return {};
    {
        QImageReader reader(&source, "jpeg");
        reader.setAutoDetectImageFormat(false);
        const auto dimensions = reader.size();
        if (dimensions.isEmpty() || dimensions.width() > 384 || dimensions.height() > 384) return {};
    }
    if (!source.seek(0)) return {};
    const auto jpeg = previewJpeg(source);
    if (jpeg.isEmpty()) return {};
    return "data:image/jpeg;base64," + QString::fromLatin1(jpeg.toBase64());
}

Result<QByteArray> verifiedImage(const QString &path, const Manifest &m) {
    if (m.entries.size() != 1 || m.entries.first().dir || m.entries.first().size != m.size ||
        m.entries.first().path != m.name || fileKind(m.name, false) != "image" ||
        m.size <= 0 || m.size > 64LL * 1024 * 1024)
        return Result<QByteArray>::fail(QStringLiteral("此图片无法在应用内预览。"));
    QFile file;
    if (!openSource(file, path) || file.size() != m.size)
        return Result<QByteArray>::fail(changed);
    // Decode the verified bytes themselves. Never open the path a second time for display.
    auto data = file.read(m.size);
    if (data.size() != m.size || file.size() != m.size || sha256(data).toHex() != m.entries.first().hash)
        return Result<QByteArray>::fail(QStringLiteral("本机图片已更改，校验失败。"));
    return {std::move(data), {}};
}

bool Manifest::folder() const { return !entries.isEmpty() && (entries.size() > 1 || entries.first().dir); }
int Manifest::count() const { return static_cast<int>((size + chunkSize - 1) / chunkSize); }
qint64 Manifest::chunkBytes(int index) const {
    if (index < 0 || index >= count()) return -1;
    return qMin(chunkSize, size - qint64(index) * chunkSize);
}
QByteArray Manifest::aad(int index) const { return id.toUtf8() + ":" + QByteArray::number(index); }
QJsonObject Manifest::toJson(bool local) const {
    QJsonArray list;
    for (const auto &e : entries)
        list.append(QJsonObject{{"path", e.path}, {"size", e.size},
                                {"sha256", QString::fromLatin1(e.hash)}, {"dir", e.dir}});
    QJsonObject value{{"id", id}, {"name", name}, {"key", QString::fromLatin1(key.toBase64())},
                      {"size", size}, {"entries", list}};
    if (!thumb.isEmpty()) value.insert("thumb", QString::fromLatin1(thumb.toBase64()));
    if (local) {
        QJsonArray blocks;
        for (const auto &digest : chunkHashes) blocks.append(QString::fromLatin1(digest.toHex()));
        value.insert("_hashes", blocks);
    }
    return value;
}

Result<Manifest> parse(const QJsonObject &object, bool local) {
    Manifest manifest;
    manifest.id = object["id"].toString();
    manifest.key = unbase64(object["key"].toString());
    manifest.name = object["name"].toString();
    manifest.size = object["size"].toInteger(-1);
    const auto values = object["entries"].toArray();
    const auto invalid = Result<Manifest>::fail(invalidManifest);
    if (!isId(manifest.id) || manifest.key.size() != 32 || !safeRelativePath(manifest.name) ||
        manifest.name.contains('/') || manifest.size < 0 || manifest.size > maxSize ||
        values.isEmpty() || values.size() > maxEntries) return invalid;

    // Validate the whole namespace up front, including implicit parent directories.
    QHash<QString, QString> outputs;
    QSet<QString> seen, directories, files, folded;
    QHash<QString, int> nextSuffix;
    static const QRegularExpression digest(QStringLiteral(R"(\A[0-9a-f]{64}\z)"));
    qint64 total = 0;
    for (const auto &item : values) {
        const auto entry = item.toObject();
        Entry e;
        e.path = entry["path"].toString();
        e.dir = entry["dir"].toBool();
        e.size = entry["size"].toInteger(-1);
        e.hash = entry["sha256"].toString().toLatin1();
        e.offset = total;
        if (!safeRelativePath(e.path) || seen.contains(e.path) ||
            !entry["dir"].isBool() || !entry["sha256"].isString() || e.size < 0 ||
            e.size > manifest.size - total || (e.dir && (e.size != 0 || !e.hash.isEmpty())) ||
            (!e.dir && !digest.match(QString::fromLatin1(e.hash)).hasMatch())) return invalid;
        const auto parts = e.path.split('/');
        if (parts.first() != manifest.name) return invalid;
        seen.insert(e.path);
        total += e.size;
        QString original, output;
        for (qsizetype j = 0; j < parts.size(); ++j) {
            const bool dir = (j < parts.size() - 1) || e.dir;
            original += (j ? "/" : "") + parts[j];
            if (dir) {
                if (files.contains(original)) return invalid;
                directories.insert(original);
            } else {
                if (directories.contains(original)) return invalid;
                files.insert(original);
            }
            if (outputs.contains(original)) {
                output = outputs.value(original);
                continue;
            }
            const QString base = safeName(parts[j]);
            const QString prefix = output.isEmpty() ? QString{} : output + "/";
            const QString identity = (prefix + base).toCaseFolded();
            int &number = nextSuffix[identity];
            do {
                output = prefix + numbered(base, number++, dir);
            } while (folded.contains(output.toCaseFolded()));
            if (output.toUtf8().size() > 4096) return invalid;
            folded.insert(output.toCaseFolded());
            outputs.insert(original, output);
        }
        e.output = output;
        manifest.entries.append(e);
    }
    if (total != manifest.size) return invalid;
    const auto hint = object["thumb"].toString();
    if (!hint.isEmpty() && hint.size() <= 21848 && fileKind(manifest.name, manifest.folder()) == "image") {
        const auto jpeg = QByteArray::fromBase64(hint.toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
        if (jpeg.size() <= 16384 && jpeg.startsWith(QByteArray::fromHex("ffd8ff")) &&
            jpeg.endsWith(QByteArray::fromHex("ffd9"))) manifest.thumb = jpeg;
    }
    if (local && object.contains("_hashes")) {
        const auto hashes = object["_hashes"].toArray();
        if (!hashes.isEmpty() && hashes.size() != manifest.count()) return invalid;
        for (const auto &hash : hashes) {
            if (!digest.match(hash.toString()).hasMatch()) return invalid;
            manifest.chunkHashes.append(QByteArray::fromHex(hash.toString().toLatin1()));
        }
    }
    return {std::move(manifest), {}};
}

Result<Manifest> scan(const QString &absolute, const QString &id, const Stop &stop) {
    const QFileInfo base(absolute);
    if (!isId(id) || !safeSource(absolute) || !safeRelativePath(base.fileName()))
        return Result<Manifest>::fail(changed);
    Manifest out;
    out.id = id;
    out.key = randomBytes(32);
    out.name = base.fileName();
    QStringList paths{absolute};
    if (base.isDir()) {
        std::error_code ec;
        fs::recursive_directory_iterator it(base.filesystemAbsoluteFilePath(), ec), end;
        while (!ec && it != end) {
            if (halted(stop)) return Result<Manifest>::fail(stopped);
            if (paths.size() >= maxEntries)
                return Result<Manifest>::fail(QStringLiteral("单个目录最多包含 10,000 项。"));
            const auto info = QFileInfo(it->path());
            if (!safeSource(info.absoluteFilePath()))
                return Result<Manifest>::fail(QStringLiteral("目录含有链接、特殊文件或不可读项。"));
            paths.append(info.absoluteFilePath());
            it.increment(ec);
        }
        if (ec) return Result<Manifest>::fail(changed);
        std::sort(paths.begin() + 1, paths.end());
    }
    Network::BlockHash chunkHash;
    qint64 pending = 0;
    const QDir parent(base.absolutePath());
    for (const auto &path : paths) {
        if (halted(stop)) return Result<Manifest>::fail(stopped);
        const QFileInfo info(path);
        Entry entry;
        entry.path = parent.relativeFilePath(path);
        entry.dir = info.isDir();
        entry.offset = out.size;
        if (!safeRelativePath(entry.path))
            return Result<Manifest>::fail(QStringLiteral("文件名称或目录深度超出跨平台限制。"));
        if (!entry.dir) {
            QFile file;
            if (!openSource(file, path)) return Result<Manifest>::fail(changed);
            entry.size = file.size();
            if (entry.size < 0 || entry.size > maxSize - out.size)
                return Result<Manifest>::fail(QStringLiteral("超出单次传输上限。"));
            // Derive preview from the hash pass. A changed file cannot substitute different pixels
            // between confirmation and a second read. Never preview any file inside a folder.
            const bool preview = paths.size() == 1 && !base.isDir() && entry.size > 0 &&
                entry.size <= 32 * 1024 * 1024 && fileKind(out.name, false) == "image";
            QByteArray photo;
            if (preview) photo.reserve(entry.size);
            Network::BlockHash hash;
            qint64 left = entry.size;
            while (left > 0) {
                if (halted(stop)) return Result<Manifest>::fail(stopped);
                const qint64 bytes = qMin(left, qMin<qint64>(512 * 1024, chunkSize - pending));
                const auto data = file.read(bytes);
                if (data.size() != bytes) return Result<Manifest>::fail(changed);
                if (preview) photo.append(data);
                if (!hash.addData(data) || !chunkHash.addData(data))
                    return Result<Manifest>::fail(hashError);
                pending += bytes;
                left -= bytes;
                if (pending == chunkSize) {
                    auto digest = chunkHash.finish();
                    if (digest.size()!=32) return Result<Manifest>::fail(hashError);
                    out.chunkHashes.append(std::move(digest));
                    chunkHash.reset();
                    pending = 0;
                }
            }
            if (file.size() != entry.size) return Result<Manifest>::fail(changed);
            out.size += entry.size;
            entry.hash = hash.finish().toHex();
            if (entry.hash.size()!=64) return Result<Manifest>::fail(hashError);
            if (preview && !halted(stop)) {
                QBuffer buffer(&photo);
                if (buffer.open(QIODevice::ReadOnly)) out.thumb = previewJpeg(buffer);
            }
        }
        out.entries.append(entry);
    }
    if (pending) {
        auto digest = chunkHash.finish();
        if (digest.size()!=32) return Result<Manifest>::fail(hashError);
        out.chunkHashes.append(std::move(digest));
    }
    const auto snapshot = out.toJson(true);
    if (compact(out.toJson()).size() > 6 * 1024 * 1024 - 2048)
        return Result<Manifest>::fail(QStringLiteral("目录清单过大，请分批发送。"));
    return parse(snapshot, true);
}

Result<QByteArray> readEncrypted(const Manifest &m, const QString &source, int index, const Stop &stop) {
    const auto length = m.chunkBytes(index);
    if (length < 0 || m.chunkHashes.size() != m.count()) return Result<QByteArray>::fail(changed);
    const auto parent = QFileInfo(source).absoluteDir();
    const qint64 start = qint64(index) * chunkSize;
    QByteArray plain;
    plain.reserve(length);
    auto it = std::lower_bound(m.entries.cbegin(), m.entries.cend(), start,
        [](const Entry &e, qint64 position) { return e.offset + e.size <= position; });
    for (; it != m.entries.cend() && plain.size() < length; ++it) {
        if (halted(stop)) return Result<QByteArray>::fail(stopped);
        if (it->dir || !it->size) continue;
        QFile file;
        if (!openSource(file, parent.filePath(it->path)) || file.size() != it->size)
            return Result<QByteArray>::fail(changed);
        const auto offset = qMax<qint64>(0, start - it->offset);
        if (offset && !file.seek(offset)) return Result<QByteArray>::fail(changed);
        const auto need = qMin(length - plain.size(), it->size - offset);
        const auto bytes = file.read(need);
        if (bytes.size() != need) return Result<QByteArray>::fail(changed);
        plain.append(bytes);
    }
    if (plain.size() != length || sha256(plain) != m.chunkHashes.at(index))
        return Result<QByteArray>::fail(changed);
    return encrypt(plain, m.aad(index), m.key);
}

QString saveChunk(const Manifest &m, const QString &cache, int index, const QByteArray &box, const QByteArray &sha) {
    if (m.chunkBytes(index) < 0 || box.size() != m.chunkBytes(index) + 40 ||
        sha256(box).toHex() != sha || !decrypt(box, m.aad(index), m.key))
        return QStringLiteral("文件块认证失败，请重试。");
    if (!QDir().mkpath(cache) || !safeSource(cache)) return diskError;
    QSaveFile file(piece(cache, index));
    if (!file.open(QIODevice::WriteOnly) || file.write(box) != box.size() || !file.commit()) return diskError;
    return {};
}
Result<QList<int>> available(const Manifest &m, const QString &cache, const Stop &stop) {
    QList<int> blocks;
    const auto existing = QDir(cache).entryList({"*.chunk"}, QDir::Files | QDir::NoSymLinks);
    for (const auto &filename : existing) {
        if (halted(stop)) return Result<QList<int>>::fail(stopped);
        bool ok = false;
        const int index = filename.section('.', 0, 0).toInt(&ok);
        if (!ok || index < 0 || index >= m.count() || filename != QString::number(index) + ".chunk") continue;
        if (loadChunk(m, cache, index)) blocks.append(index);
    }
    return {blocks, {}};
}

Result<QString> publish(const Manifest &m, const QString &cache, const QString &destination, const Stop &stop) {
    if (m.entries.isEmpty() || !QDir().mkpath(destination) || !safeSource(destination))
        return Result<QString>::fail(diskError);
    const QDir target(destination);
    QStorageInfo disk(destination);
    if (disk.isValid() && disk.bytesAvailable() >= 0 && disk.bytesAvailable() < m.size)
        return Result<QString>::fail(QStringLiteral("下载目录空间不足，已保留可续传的密文。"));
    QTemporaryDir stage(target.filePath(".padesk-XXXXXX"));
    if (!stage.isValid()) return Result<QString>::fail(diskError);
    int block = 0;
    QByteArray plain;
    qsizetype position = 0;
    for (const auto &e : m.entries) {
        if (halted(stop)) return Result<QString>::fail(stopped);
        const auto path = stage.filePath(e.output);
        const auto parent = e.dir ? path : QFileInfo(path).absolutePath();
        if (!QDir().mkpath(parent) || !safeSource(parent)) return Result<QString>::fail(diskError);
        if (e.dir) continue;
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return Result<QString>::fail(diskError);
        Network::BlockHash digest;
        auto remaining = e.size;
        while (remaining > 0) {
            if (halted(stop)) return Result<QString>::fail(stopped);
            if (position == plain.size()) {
                const auto loaded = loadChunk(m, cache, block++);
                if (!loaded || loaded.value.isEmpty()) return Result<QString>::fail(loaded.error);
                plain = loaded.value;
                position = 0;
            }
            const auto bytes = qMin<qint64>(remaining, plain.size() - position);
            if (file.write(plain.constData() + position, bytes) != bytes) return Result<QString>::fail(diskError);
            if (!digest.addData(QByteArrayView(plain.constData() + position, bytes)))
                return Result<QString>::fail(hashError);
            position += bytes;
            remaining -= bytes;
        }
        if (!file.flush()) return Result<QString>::fail(diskError);
        file.close();
        if (digest.finish().toHex() != e.hash)
            return Result<QString>::fail(QStringLiteral("文件校验失败，未发布任何文件。"));
#ifdef Q_OS_WIN
        // Preserve the Internet zone marker before a downloaded file becomes visible.
        QFile zone(path + ":Zone.Identifier");
        if (zone.open(QIODevice::WriteOnly)) zone.write("[ZoneTransfer]\r\nZoneId=3\r\n");
#endif
    }
    if (halted(stop)) return Result<QString>::fail(stopped);
    const auto rootName = m.entries.first().output.section('/', 0, 0);
    const auto source = stage.filePath(rootName);
    for (int i = 0; i < 10000; ++i) {
        const auto final = target.filePath(numbered(rootName, i, m.folder()));
        if (noReplace(source, final)) return {final, {}};
        if (!QFileInfo::exists(final) && !QFileInfo(final).isSymLink()) break;
    }
    return Result<QString>::fail(diskError);
}
void cleanCache(const QString &cache, int count) {
    if (!safeSource(cache) || !isId(QFileInfo(cache).fileName())) return;
    for (int i = 0; i < count; ++i) QFile::remove(piece(cache, i));
    QDir().rmdir(cache);
}
} // namespace PaDesk::Files

