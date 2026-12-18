#include "desk.h"

#include <QBuffer>
#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QGuiApplication>
#include <QMimeData>
#include <QSaveFile>
#include <filesystem>

namespace PaDesk {
namespace {
constexpr auto queue = "draft-attachment";
constexpr auto bitmap = "draft-image";
constexpr qint64 imageLimit = 128LL*1024*1024;
const auto invalid = QStringLiteral("附件已变化或不可读，请移除后重新添加。");
const auto wrongPeer = QStringLiteral("接收设备已变化，请重新选择。");
using Batch = Result<QList<QJsonObject>>;

// Reading names and sizes for a draft must not generate transfer keys, scan
// file contents for upload or contact the network.
qint64 directorySize(const QFileInfo &base) {
    std::error_code ec;
    std::filesystem::recursive_directory_iterator it(base.filesystemAbsoluteFilePath(),ec),end;
    qint64 total=0;
    qsizetype count=1;
    while (!ec && it!=end) {
        const QFileInfo entry(it->path());
        if (++count>Files::maxEntries || !Files::safeSource(entry.absoluteFilePath())) return -1;
        if (entry.isFile()) {
            if (entry.size()<0 || entry.size()>Files::maxSize-total) return -1;
            total+=entry.size();
        }
        it.increment(ec);
    }
    return ec ? -1 : total;
}
QString preview(const QImage &image) {
    QByteArray jpeg;
    QBuffer out(&jpeg);
    if (!out.open(QIODevice::WriteOnly) ||
        !image.scaled(128,96,Qt::KeepAspectRatio,Qt::SmoothTransformation).save(&out,"JPEG",79)) return {};
    return "data:image/jpeg;base64,"+QString::fromLatin1(jpeg.toBase64());
}
}

void Desk::refreshAttachments() {
    m_attachments.clear();
    if (validPeer(m_selectedDeviceId)) {
        const auto items=m_store.list(queue,m_selectedDeviceId,int(Files::maxEntries));
        m_attachments.reserve(items.size());
        for (auto it=items.crbegin();it!=items.crend();++it) {
            const auto &row=*it;
            if (row["peer"]!=m_selectedDeviceId || !isId(row["id"].toString())) continue;
            m_attachments.append(QVariantMap{{"id",row["id"].toString()},{"fileName",row["name"].toString()},
                {"type",row["type"].toString()},{"size",row["size"].toInteger()},
                {"sizeText",Files::prettySize(row["size"].toInteger())},{"thumbnailUrl",row["thumbnail"].toString()}});
        }
    }
    emit attachmentDraftsChanged();
}
bool Desk::stageFilesTo(const QVariantList &urls,const QString &peer) {
    if (urls.isEmpty()) return false;
    QStringList paths;
    for (const auto &value : urls) {
        const QUrl url=value.toUrl();
        if (!url.isLocalFile() || !url.host().isEmpty() || url.hasQuery() || url.hasFragment() ||
            url.toLocalFile().startsWith("//") || !QDir::isAbsolutePath(url.toLocalFile())) {
            fail(QStringLiteral("只支持本机文件和文件夹。")); return false;
        }
        paths.append(url.toLocalFile());
    }
    return stagePaths(paths,peer);
}
bool Desk::stagePaths(const QStringList &paths,const QString &peer) {
    if (!validPeer(peer) || peer!=m_selectedDeviceId) { fail(wrongPeer); return false; }
    if (paths.isEmpty()) return false;
    if (paths.size()+m_attachments.size()>Files::maxEntries) {
        fail(QStringLiteral("附件过多，请分批添加。")); return false;
    }
    ++m_preparing[peer]; emit attachmentDraftsChanged();
    worker([paths,peer]() -> Batch {
        QList<QJsonObject> items;
        for (const auto &path : paths) {
            const QFileInfo fi(path);
            if (!Files::safeSource(path) || !Files::safeRelativePath(fi.fileName())) return Batch::fail(invalid);
            const auto type=Files::fileKind(path,fi.isDir());
            const auto bytes=fi.isDir()?directorySize(fi):fi.size();
            if (bytes<0 || bytes>Files::maxSize) return Batch::fail(invalid);
            QJsonObject row{{"id",newId()},{"peer",peer},{"path",fi.absoluteFilePath()},{"name",fi.fileName()},
                {"type",type},{"size",bytes},{"modified",fi.lastModified().toMSecsSinceEpoch()}};
            if (type=="image") row["thumbnail"]=Files::thumbnail(path);
            items.append(row);
        }
        return {items,{}};
    },[this,peer](const Batch &batch) { staged(peer,batch.value,batch.error); });
    return true;
}
bool Desk::pasteAttachments() {
    const auto *clipboard=QGuiApplication::clipboard();
    const auto *mime=clipboard ? clipboard->mimeData() : nullptr;
    if (!mime || !validPeer(m_selectedDeviceId)) return false;
    // Windows Explorer often supplies both file URLs and a rendered preview.
    // Prefer the original files, and leave ordinary pasted text to Qt.
    if (mime->hasUrls()) {
        QVariantList urls;
        bool local=false;
        for (const auto &url : mime->urls()) { local|=url.isLocalFile(); urls.append(url); }
        if (local) { stageFilesTo(urls,m_selectedDeviceId); return true; }
    }
    if (!mime->hasImage()) return false;
    stageImage(clipboard->image(),m_selectedDeviceId);
    return true;
}
void Desk::stageImage(const QImage &image, const QString &peer) {
    if (!validPeer(peer) || peer!=m_selectedDeviceId) return fail(wrongPeer);
    if (image.isNull() || image.sizeInBytes()>imageLimit) return fail(QStringLiteral("剪贴板图片不可用或过大。"));
    ++m_preparing[peer]; emit attachmentDraftsChanged();
    worker([image,peer]() -> Batch {
        QByteArray png;
        QBuffer out(&png);
        if (!out.open(QIODevice::WriteOnly) || !image.save(&out,"PNG") || png.size()>imageLimit)
            return Batch::fail(QStringLiteral("无法暂存剪贴板图片。"));
        const auto id=newId();
        QJsonObject row{{"id",id},{"name",QStringLiteral("截图-")+id+".png"},{"peer",peer},{"type","image"},
            {"size",qint64(png.size())},{"thumbnail",preview(image)},{"clipboard",true},
            {"encoded",QString::fromLatin1(png.toBase64())}};
        wipe(png);
        return {{row},{}};
    },[this,peer](const Batch &batch) { staged(peer,batch.value,batch.error); });
}
void Desk::staged(const QString &peer,const QList<QJsonObject> &items,const QString &error) {
    if (--m_preparing[peer]<=0) m_preparing.remove(peer);
    if (!validPeer(peer) || !error.isEmpty()) {
        emit attachmentDraftsChanged();
        return fail(error.isEmpty()?wrongPeer:error);
    }
    const auto existing=m_store.list(queue,peer,int(Files::maxEntries));
    QSet<QString> names;
    for (const auto &item : existing) if (!item["clipboard"].toBool()) names.insert(item["path"].toString());
    if (items.size()+existing.size()>Files::maxEntries || !m_store.begin()) {
        emit attachmentDraftsChanged();
        return fail(QStringLiteral("无法暂存附件，请检查数量和本机可用空间。"));
    }
    auto order=QDateTime::currentMSecsSinceEpoch()*10000;
    bool ok=true;
    for (auto row : items) {
        const auto id=row["id"].toString(),path=row["path"].toString();
        if (!path.isEmpty() && names.contains(path)) continue;
        if (row["clipboard"].toBool()) ok=m_store.put(bitmap,id,{{"png",row.take("encoded")}},peer);
        if (!ok || !m_store.put(queue,id,row,peer,order++)) { ok=false; break; }
        names.insert(path);
    }
    if (!ok || !m_store.commit()) {
        m_store.rollback(); fail(QStringLiteral("暂存失败，请检查本机可用空间。"));
    }
    if (peer==m_selectedDeviceId) refreshAttachments();
    else emit attachmentDraftsChanged();
}
void Desk::removeAttachment(const QString &id) {
    if (!isId(id) || !validPeer(m_selectedDeviceId) || m_store.get(queue,id)["peer"]!=m_selectedDeviceId) return;
    if (!m_store.begin()) return fail(QStringLiteral("本机草稿暂不可写。"));
    if (!m_store.erase(queue,id) || !m_store.erase(bitmap,id) || !m_store.commit()) {
        m_store.rollback(); return fail(QStringLiteral("移除附件失败。"));
    }
    refreshAttachments();
}
bool Desk::submitDraft(const QString &peer,const QString &text,const QString &reply) {
    if (!validPeer(peer) || m_selectedDeviceId!=peer) { fail(wrongPeer); return false; }
    if (stagingAttachments()) { fail(QStringLiteral("正在准备附件，请稍后再发送。")); return false; }
    if (m_attachments.isEmpty()) return textTo(peer,text,reply);
    if (!m_driveReady || !m_online) { fail(QStringLiteral("云盘暂不可用，已保留本机会话草稿。")); return false; }
    QList<QJsonObject> rows;
    qint64 remaining=availableBytes();
    for (const auto &v : std::as_const(m_attachments)) {
        const auto row=m_store.get(queue,v.toMap()["id"].toString());
        const auto size=row["size"].toInteger(-1);
        if (row["peer"]!=peer || size<0) { fail(invalid); return false; }
        if (!m_transferOffers && size>remaining) { fail(QStringLiteral("云盘可用容量不足，请清理文件或移除部分附件。")); return false; }
        remaining-=size;
        if (!row["clipboard"].toBool()) {
            const auto path=row["path"].toString();
            const QFileInfo fi(path);
            if (!Files::safeSource(path) || (fi.isFile() && fi.size()!=size) ||
                fi.lastModified().toMSecsSinceEpoch()!=row["modified"].toInteger()) {
                fail(invalid); return false;
            }
        }
        rows.append(row);
    }
    for (const auto &row : std::as_const(rows)) {
        const auto id=row["id"].toString();
        auto path=row["path"].toString();
        if (row["clipboard"].toBool()) {
            const auto folder=QDir(m_profilePath).filePath("outgoing");
            path=QDir(folder).filePath(QStringLiteral("截图-")+id+".png");
            auto png=unbase64(m_store.get(bitmap,id)["png"].toString());
            QSaveFile file(path);
            const bool ok=png.size()==row["size"].toInteger() && QDir().mkpath(folder) &&
                Files::safeSource(folder) && !QFileInfo(path).isSymLink() && file.open(QIODevice::WriteOnly) &&
                file.write(png)==png.size() && file.commit();
            wipe(png);
            if (!ok) { refreshAttachments(); fail(QStringLiteral("无法保存待发图片。")); return false; }
        }
        if (!startUpload(peer,path,row["type"].toString())) { refreshAttachments(); return false; }
        if (!m_store.erase(queue,id)) { refreshAttachments(); fail(m_store.lastError()); return false; }
        if (row["clipboard"].toBool()) m_store.erase(bitmap,id);
    }
    refreshAttachments();
    return text.trimmed().isEmpty() || textTo(peer,text,reply);
}
} // namespace PaDesk
