#include "desk.h"
#include <QDateTime>
#include <QDir>
#include <QJsonArray>
#include <QLocale>

namespace PaDesk {
namespace {
QString precise(qint64 bytes) {
    return Files::prettySize(bytes) + QStringLiteral("（%1 字节）").arg(QLocale(QLocale::Chinese, QLocale::China).toString(bytes));
}
}
void Desk::updateUsage(const QJsonObject &usage) {
    if (usage["history_sync"].toInt() == 1) m_historySync = true;
    const auto revision = usage["history_revision"].toInteger(-1);
    if (m_historySync && revision >= 0 && revision < m_historyRevision) return;
    if (revision >= 0) m_historyRevision = revision;
    const auto prior = availableBytes();
    m_quotaBytes = usage["quota_bytes"].toInteger(m_quotaBytes);
    m_usedBytes = usage["used_bytes"].toInteger(m_usedBytes);
    m_reservedBytes = usage["reserved_bytes"].toInteger(m_reservedBytes);
    m_historyBytes = qMax<qint64>(0, usage["chat_bytes"].toInteger(m_historyBytes));
    m_fileCap = usage["file_quota_bytes"].toInteger(m_historySync ? m_fileCap : m_quotaBytes);
    m_fileUsed = usage["file_used_bytes"].toInteger(m_historySync ? m_fileUsed : m_usedBytes);
    if (availableBytes() > prior) m_quotaExceeded = false;
    m_quotaText = Files::prettySize(m_quotaBytes);
    m_usedText = Files::prettySize(m_usedBytes);
    m_reservedText = Files::prettySize(m_reservedBytes);
    for (const auto *name : {"chat_bytes", "chat_quota_bytes", "chat_default_bytes", "chat_count", "chat_paused",
                             "chat_custom", "file_quota_bytes", "file_used_bytes", "chat_attachment_bytes",
                             "standalone_bytes", "reserved_bytes", "history_revision"})
        if (usage.contains(name)) m_storage[name] = usage[name].toVariant();
    emit storageChanged();
    emit sessionChanged();
}
void Desk::refreshStorage() {
    if (!m_authenticated || !m_store.isOpen()) return;
    m_storage["localChat"] = m_store.bytes("message") + m_store.bytes("detail");
    m_storage["work"] = m_store.bytes("task") + m_store.bytes("snapshot") + m_store.bytes("outbox");
    qint64 previews = 0, media = 0, files = 0;
    for (const auto &photo : std::as_const(m_thumbnails)) previews += photo.size() * qint64(sizeof(QChar));
    QSet<QString> paths;
    for (const auto &task : std::as_const(m_tasks)) {
        if (task->direction != "download" || task->state != "saved" || task->localPath.isEmpty() ||
            paths.contains(task->localPath) || !Files::safeSource(task->localPath)) continue;
        paths.insert(task->localPath);
        if (task->kind == "image" || task->kind == "voice" || task->kind == "video") media += task->size;
        else files += task->size;
    }
    m_storage["previews"] = previews;
    m_storage["media"] = media;
    m_storage["files"] = files;
    const auto backup = m_store.get("profile","backup")["path"].toString();
    m_storage["backup"] = !backup.isEmpty() && Files::safeSource(backup) && QFileInfo(backup).isFile()
                        ? QFileInfo(backup).size() : qint64(0);
    emit storageChanged();
    refreshUsage();
}
void Desk::refreshUsage() {
    if (!m_historySync || m_usageBusy) return;
    m_usageBusy = true;
    m_api.get("/history/usage", [this](Response r) {
        m_usageBusy = false;
        if (r.ok() && r.json["chat_bytes"].toInteger(-1) >= 0) updateUsage(r.json);
    });
}
void Desk::clearPreviews() {
    m_thumbnails.clear();
    m_storage["previews"] = 0;
    emit storageChanged();
}
void Desk::loadStored(bool cloud, bool older, const QString &peer) {
    if (!m_authenticated || (!peer.isEmpty() && !validPeer(peer)) || (older && (!m_moreStored || m_storageBusy))) return;
    if (!older) {
        cancelStorage();
        m_storedMessages.clear(); m_moreStored = false;
        m_storedBefore = 0; m_storedOffset = 0;
    }
    if (!cloud) {
        const auto rows = m_store.list("message", peer, 41, m_storedOffset);
        m_moreStored = rows.size() > 40;
        for (qsizetype i = 0; i < rows.size() && i < 40; ++i) {
            ++m_storedOffset;
            const auto &row = rows.at(i);
            if (row["seq"].toInteger() < 1 || row["retracted"].toBool()) continue;
            m_storedMessages.append(QVariantMap{{"id",row["id"].toString()}, {"peer",row["peer"].toString()},
                {"type",row["type"].toString()}, {"created",row["created"].toInteger()}, {"size",row["size"].toInteger()},
                {"summary",(row["type"] == "text" ? row["text"] : row["fileName"]).toString().left(120)},
                {"archived",row["archived"].toBool()}});
        }
        emit storageChanged();
        return;
    }
    if (!m_historyReady) return;
    const auto url = "/history/index?scope=cloud&limit=40&before=" + QString::number(m_storedBefore) +
                     (peer.isEmpty() ? QString{} : "&peer=" + peer);
    m_storageBusy = true;
    emit storageChanged();
    m_api.get(url, [this,peer,epoch=m_storageEpoch](Response r) {
        if (epoch != m_storageEpoch) return;
        m_storageBusy = false;
        const auto rows = r.json["messages"].toArray();
        if (!r.ok() || rows.size() > 40) { emit storageChanged(); return fail(r.error); }
        for (auto it = rows.constEnd(); it != rows.constBegin();) {
            const auto row = (*--it).toObject();
            const auto id = row["id"].toString();
            const bool mine = row["from"] == m_deviceId;
            const auto target = row[mine ? "to" : "from"].toString();
            const auto seq = row["seq"].toInteger();
            if (!isId(id) || (!mine && row["to"] != m_deviceId) || !isId(target) ||
                (!peer.isEmpty() && target != peer) || !row["archived"].toBool() ||
                seq < 1 || (m_storedBefore && seq >= m_storedBefore)) continue;
            m_storedBefore = seq;
            const auto local = m_store.get("message", id);
            const auto type = local["type"].toString(row["transfer_id"].isString() ? "file" : "text");
            m_storedMessages.append(QVariantMap{{"id",id}, {"peer",target}, {"type",type},
                {"created",row["created_at"].toInteger()}, {"size",row["chat_bytes"].toInteger(-1)},
                {"summary",(type == "text" ? local["text"] : local["fileName"]).toString().left(120)}, {"archived",true}});
        }
        m_moreStored = m_storedBefore > 0 && !rows.isEmpty() && r.json["has_more"].toBool();
        emit storageChanged();
    });
}
void Desk::cancelStorage() {
    ++m_storageEpoch;
    m_storageAction.clear(); m_storageCode.clear(); m_storageIds.clear();
    m_storageBusy = false;
    emit storageChanged();
}
void Desk::previewStorage(const QString &action, const QVariantList &ids, qint64 bytes, bool reset) {
    if (!m_authenticated || m_storageBusy || ids.size() > 40) return;
    if (action != "quota" && action != "cleanup" && action != "local") return;
    if (action != "local" && !m_historyReady) return;
    cancelStorage();
    for (const auto &value : ids) {
        const auto id = value.toString();
        if (!isId(id) || m_storageIds.contains(id)) return cancelStorage();
        m_storageIds.append(id);
    }
    m_storageAction = action;
    if (action == "local") {
        if (ids.isEmpty()) return cancelStorage();
        int unbacked = 0;
        for (const auto &id : std::as_const(m_storageIds)) {
            const auto row = m_store.get("message", id);
            const auto task = m_tasks.value(row["transferId"].toString());
            if (row["seq"].toInteger() < 1 || !m_store.get("outbox", id).isEmpty() ||
                (task && (task->active || task->parked() || task->state == "paused" || task->state == "failed"))) {
                cancelStorage();
                return fail(QStringLiteral("选中内容包含待发消息或未完成任务，请重新选择。"));
            }
            if (!row["archived"].toBool()) ++unbacked;
        }
        emit storageConfirmation(QStringLiteral("删除本机记录？"),
            QStringLiteral("仅删除本机的 %1 条记录。其中 %2 条未确认云端副本，删除后可能无法恢复。草稿、待发内容和已下载文件保留。")
                .arg(ids.size()).arg(unbacked), QStringLiteral("删除本机记录"));
        return;
    }
    QJsonObject request;
    if (action == "quota") {
        if (!reset && (bytes < 0 || bytes > qMin<qint64>(m_quotaBytes, 500000000))) {
            cancelStorage(); return fail(QStringLiteral("聊天容量须在 0 至账号总额度之间，最高 500 MB。"));
        }
        request = {{"chat_quota_bytes", bytes}, {"reset", reset}};
    } else if (!ids.isEmpty()) request["ids"] = QJsonArray::fromStringList(m_storageIds);
    m_storageBusy = true;
    emit storageChanged();
    m_api.post("/history/" + action + "/preview", request, [this,action,epoch=m_storageEpoch](Response r) {
        if (epoch != m_storageEpoch) return;
        const auto count = r.json["count"].toInteger(-1), bytes = r.json["bytes"].toInteger(-1);
        const bool quota = action == "quota";
        m_storageCode = r.json["code"].toString();
        if (!r.ok() || count < 0 || bytes < 0 || m_storageCode.isEmpty() || (!quota && !count)) {
            cancelStorage(); return fail(r.ok() ? QStringLiteral("当前没有可清理的云端记录。") : r.error);
        }
        const auto lead = quota ? QStringLiteral("聊天记录预留调整为 %1。\n").arg(precise(r.json["chat_quota_bytes"].toInteger())) : QString{};
        emit storageConfirmation(quota ? QStringLiteral("调整云端聊天容量？") : QStringLiteral("永久清理云端记录？"),
            lead + QStringLiteral("将移除本账号云端的 %1 条聊天记录，共 %2。保留各设备已有的本地记录、独立文件、聊天附件和对方的副本。")
                .arg(count).arg(precise(bytes)), quota ? QStringLiteral("确认调整") : QStringLiteral("清理云端记录"));
    });
}
void Desk::confirmStorage() {
    if (!m_authenticated || m_storageAction.isEmpty()) return;
    if (m_storageAction == "local") {
        const auto ids = m_storageIds;
        cancelStorage();
        for (const auto &id : ids) {
            const auto card = m_store.get("message", id);
            const auto task = m_tasks.value(card["transferId"].toString());
            if (card["seq"].toInteger() > 0 && m_store.get("outbox", id).isEmpty() &&
                (!task || (!task->active && !task->parked() && task->state != "paused" && task->state != "failed"))) deleteLocal(id);
        }
        refreshStorage(); loadStored(false,false,{});
        return;
    }
    if (!m_storageBusy || m_storageCode.isEmpty()) return;
    const auto code = std::exchange(m_storageCode, {});
    m_api.post("/history/" + m_storageAction + "/confirm", {{"code",code}}, [this,epoch=m_storageEpoch](Response r) {
        if (epoch != m_storageEpoch) return;
        cancelStorage();
        if (!r.ok() || !r.json["ok"].toBool()) return fail(r.status == 409 ?
            QStringLiteral("云端记录已变化，请重新预览并确认。") : r.error);
        updateUsage(r.json);
        refreshStorage(); refreshLibrary(); sync(); loadStored(true,false,{}); queueBackfill();
        emit notice(QStringLiteral("云端存储已更新"));
    });
}
} // namespace PaDesk
