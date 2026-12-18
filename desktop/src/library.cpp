#include "desk.h"
#include <QDateTime>
#include <QFileInfo>
#include <QJsonArray>
#include <QLocale>

namespace PaDesk {
namespace {
const auto cleanupExpired = QStringLiteral("文件选择已变化或预览已过期，请重新选择并确认。");
bool included(const QJsonObject &entry, const QString &scope) {
    return scope == "all" || (scope == "drive" && entry["standalone"].toBool()) ||
           (scope == "chat" && !entry["standalone"].toBool()) ||
           (scope == "uploads" && entry["state"] == "uploading");
}
} // namespace
void Desk::quotaError(const Response &r) {
    const auto code = r.json["error"].toString();
    if (code != "quota_exceeded" && !code.contains("quota") && r.status != 507) return;
    m_quotaExceeded = true;
    emit sessionChanged();
    emit quotaAlert(r.status == 507 ? QStringLiteral("核心空间不足，请检查云盘占用。")
                                    : QStringLiteral("可用额度不足，请清理云盘后重试。"));
    refreshLibrary();
}
void Desk::refreshDrive() {
    if (!m_authenticated) return;
    m_driveOpen = true;
    loadLibrary(false);
}
void Desk::closeDrive() {
    // A preview belongs to the sheet that requested it. Closing a sheet may
    // discard an unconfirmed preview, never a deletion already submitted.
    if (m_pendingDriveCleanup) cancelCleanup();
    m_driveOpen = false;
    ++m_driveEpoch;
    m_driveRefreshing = m_loadingLibrary = m_hasMoreLibrary = false;
    m_manifestQueue.clear(); m_manifestPending.clear(); m_cloudObjects.clear();
    m_library.clear(); m_inventoryRecords.clear(); m_driveBefore = 0;
    emit libraryChanged(); emit transfersChanged();
}
void Desk::loadOlderLibrary() {
    if (m_driveOpen && m_hasMoreLibrary && !m_loadingLibrary) loadLibrary(true);
}
void Desk::refreshLibrary() { loadLibrary(false); }
void Desk::loadLibrary(bool older) {
    if (!m_authenticated) return;
    if (m_loadingLibrary) { if (!older) m_driveRefreshing = true; return; }
    const bool visible = m_driveOpen;
    if (older && (!visible || !m_hasMoreLibrary || m_driveBefore <= 0)) return;
    m_loadingLibrary = true;
    emit libraryChanged();
    const qint64 cursor = older ? m_driveBefore : 0;
    const auto query = "/drive?scope=all&before=" + QString::number(cursor) +
                       "&limit=" + QString::number(visible ? 40 : 1);
    m_api.get(query, [this, older, visible, cursor, epoch = m_driveEpoch](Response r) {
        if (epoch != m_driveEpoch) return;
        m_loadingLibrary = false;
        if (m_driveRefreshing) {
            m_driveRefreshing = false;
            QTimer::singleShot(0, this, &Desk::refreshLibrary);
        }
        emit libraryChanged();
        if (!r.ok()) { if (visible) fail(r.error); return; }
        if (r.json["user"].toObject()["id"] != m_accountId) return fail(QStringLiteral("云盘账号不匹配。"));
        auto account = r.json["user"].toObject();
        for (const auto *key : {"history_sync", "chat_bytes", "chat_count", "chat_paused", "history_revision",
                "file_quota_bytes", "file_used_bytes", "reserved_bytes", "chat_quota_bytes", "chat_default_bytes",
                "chat_custom", "chat_attachment_bytes", "standalone_bytes"})
            if (r.json.contains(key)) account[key] = r.json[key];
        const qint64 previousFree = availableBytes();
        m_reservedBytes = r.json["reserved_bytes"].toInteger();
        const auto nextFree = account["file_quota_bytes"].toInteger(account["quota_bytes"].toInteger())
            - account["file_used_bytes"].toInteger(account["used_bytes"].toInteger()) - m_reservedBytes;
        if (nextFree > previousFree) m_quotaExceeded = false;
        updateUser(account);
        if (!visible || !m_driveOpen) return;
        const auto items = r.json["items"].toArray();
        if (items.size() > 40 || !r.json["has_more"].isBool()) return fail(QStringLiteral("云盘分页超出约定范围。"));
        qint64 last = cursor;
        QVector<QJsonObject> records;
        for (const auto &v : items) {
            const auto item = v.toObject();
            const auto id = item["id"].toString();
            const auto pointer = item["cursor"].toInteger();
            if (!isId(id) || !isId(item["from"].toString()) || !isId(item["to"].toString()) ||
                pointer <= 0 || (last > 0 && pointer >= last) || item["size"].toInteger(-1) < 0)
                return fail(QStringLiteral("云盘分页记录有误。"));
            last = pointer;
            if (m_deleted.contains(id)) continue;
            records.append(item);
            auto card = m_cloudObjects.value(id);
            if (card.isEmpty()) card = m_store.get("drive-card", id);
            if (card.isEmpty() && isId(item["message_id"].toString())) {
                card = m_store.get("message", item["message_id"].toString());
                if (card["transferId"] != id) card = {};
            }
            if (!card.isEmpty()) m_cloudObjects.insert(id, card);
            if (item["has_entry"].toBool() && m_driveReady && card["key_id"] != m_driveKeyId &&
                !m_manifestPending.contains(id) && !m_manifestQueue.contains(id)) m_manifestQueue.append(id);
        }
        if (!older) {
            m_inventoryRecords.clear();
            m_driveBefore = 0;
        }
        m_inventoryRecords += records;
        m_driveBefore = last;
        m_hasMoreLibrary = !items.isEmpty() && r.json["has_more"].toBool();
        renderLibrary();
        emit libraryChanged();
        loadManifests();
    });
}
void Desk::loadManifests() {
    if (!m_driveOpen || !m_driveReady) return;
    while (m_manifestPending.size() < 4 && !m_manifestQueue.isEmpty()) {
        const auto id = m_manifestQueue.takeFirst();
        if (m_deleted.contains(id) || m_manifestPending.contains(id)) continue;
        m_manifestPending.insert(id);
        m_api.get("/drive/entries/" + id, [this, id, epoch = m_driveEpoch](Response r) {
            if (epoch != m_driveEpoch) return;
            m_manifestPending.remove(id);
            if (m_deleted.contains(id) || !m_driveOpen) return loadManifests();
            if (r.ok()) {
                const auto entry = unpackEntry(id, r.json);
                if (entry) acceptDriveManifest(id, entry.value);
                else setDriveStatus(entry.error);
            } else if (r.status != 404) setDriveStatus(r.error);
            loadManifests();
        });
    }
}
void Desk::acceptDriveManifest(const QString &id, const QJsonObject &payload) {
    const auto attachment = payload["attachment"].toObject();
    const auto cached = m_store.get("drive-card", id);
    const auto prior = m_cloudObjects.value(id);
    QJsonObject card{{"id", id}, {"transferId", id}, {"mine", true}, {"fileName", attachment["name"]},
        {"size", attachment["size"]}, {"type", payload["kind"]},
        {"localPath", cached["localPath"].toString(prior["localPath"].toString())}, {"state", "hosted"},
        {"created", cached["created"].toInteger()}, {"key_id", m_driveKeyId}};
    if (!saveDriveCard(card)) return fail(m_store.lastError());
    renderLibrary();
}
void Desk::renderLibrary() {
    if (!m_driveOpen) return;
    QVariantList rows;
    for (const auto &item : std::as_const(m_inventoryRecords)) {
        const auto id = item["id"].toString();
        if (m_deleted.contains(id)) continue;
        const auto card = m_cloudObjects.value(id);
        const auto size = item["size"].toInteger();
        const auto source = item["from"].toString(), to = item["to"].toString();
        const auto solo = item["standalone"].toBool(), committed = item["state"] == "committed";
        const auto deviceId = solo ? source : to;
        const auto device = deviceId == m_deviceId ? m_deviceName : m_peers.value(deviceId)["name"].toString();
        const auto task = m_tasks.value(id);
        const auto name = card["fileName"].toString(task ? task->name : QString{});
        const auto type = card["type"].toString(task ? task->kind : QStringLiteral("file"));
        auto local = card["localPath"].toString();
        if (!local.isEmpty() && !QFileInfo::exists(local)) local.clear();
        const bool metadata = item["has_entry"].toBool() && m_driveReady && card["key_id"] == m_driveKeyId;
        const double fraction = committed ? 1.0 : task && size ? double(task->done) / double(size) : 0.0;
        const auto msgId = card["id"].toString(item["message_id"].toString(id));
        rows.append(QVariantMap{{"id", id}, {"messageId", msgId}, {"scope", solo ? "drive" : "chat"},
            {"deviceId", deviceId}, {"deviceName", device.isEmpty() ? QStringLiteral("未关联设备") : device},
            {"owner", m_displayName}, {"mine", true}, {"type", type}, {"state", item["state"].toString()},
            {"fileName", name}, {"size", size}, {"sizeText", Files::prettySize(size)}, {"localPath", local},
            {"time", QDateTime::fromSecsSinceEpoch(item["created_at"].toInteger()).toString("MM-dd HH:mm")},
            {"progress", fraction}, {"canDelete", true}, {"canDownload", committed && (metadata ||
                (!item["has_entry"].toBool() && isId(item["message_id"].toString()) && !card.isEmpty()))}});
    }
    if (rows != m_library) { m_library = std::move(rows); emit transfersChanged(); }
}
void Desk::previewCleanup(const QString &scope) {
    if (scope == "all" || scope == "uploads" || scope == "chat" || scope == "drive") cleanupPreview(scope, {});
}
void Desk::deleteHostedBatch(const QVariantList &ids) {
    QStringList selection;
    for (const auto &value : ids) {
        const auto id = value.toString();
        if (!isId(id)) return fail(QStringLiteral("文件选择包含无效记录。"));
        if (!selection.contains(id)) selection.append(id);
    }
    if (selection.isEmpty() || selection.size() > 500)
        return fail(QStringLiteral("请一次选择 1 至 500 个文件。"));
    cleanupPreview("selection", selection);
}
void Desk::cleanupPreview(const QString &scope, const QStringList &ids) {
    if (!m_authenticated || m_cleanupBusy) return;
    const auto request = ++m_cleanupEpoch;
    m_pendingDriveCleanup = m_driveOpen;
    m_cleanupBusy = true; m_cleanupScope = scope; m_cleanupIds = ids;
    emit libraryChanged();
    QJsonObject filter;
    if (scope == "selection") filter["ids"] = QJsonArray::fromStringList(ids);
    else {
        filter["scope"] = scope;
        for (const auto &info : std::as_const(m_inventoryRecords))
            if (included(info, scope)) m_cleanupIds.append(info["id"].toString());
        for (const auto &task : std::as_const(m_tasks)) {
            if (task->direction != "upload" || task->state == "deleted" || task->state == "canceled" ||
                m_cleanupIds.contains(task->id) || (!task->committed && !task->reserved)) continue;
            if (scope == "all" || (scope == "uploads" && !task->committed) ||
                (scope == "drive" && task->drive) || (scope == "chat" && !task->drive))
                m_cleanupIds.append(task->id);
        }
    }
    m_api.post("/drive/cleanup/preview", filter, [this, scope, request](Response r) {
        if (request != m_cleanupEpoch || !m_cleanupBusy || m_cleanupScope != scope) return;
        if (!r.ok()) { cancelCleanup(); return fail(r.error); }
        const auto count = r.json["count"].toInt();
        const auto bytes = r.json["bytes"].toInteger();
        m_cleanupExpires = r.json["expires_at"].toInteger();
        m_cleanupCode = r.json["code"].toString();
        if (count <= 0 || m_cleanupCode.isEmpty()) {
            cancelCleanup();
            emit notice(QStringLiteral("没有符合条件的云端文件。"));
            return;
        }
        const auto exact = QLocale(QLocale::Chinese, QLocale::China).toString(bytes);
        emit cleanupReady(count, Files::prettySize(bytes) + QStringLiteral("（%1 字节）").arg(exact), scope);
    });
}
void Desk::cancelCleanup() {
    ++m_cleanupEpoch;
    m_pendingDriveCleanup = false;
    m_cleanupBusy = false;
    m_cleanupCode.clear(); m_cleanupScope.clear(); m_cleanupIds.clear();
    m_cleanupExpires = 0;
    emit libraryChanged();
}
void Desk::confirmCleanup() {
    if (!m_authenticated || !m_cleanupBusy || m_cleanupCode.isEmpty()) return;
    if (m_cleanupExpires <= QDateTime::currentSecsSinceEpoch()) { cancelCleanup(); return fail(cleanupExpired); }
    const auto request = m_cleanupEpoch;
    m_pendingDriveCleanup = false;
    const auto code = m_cleanupCode;
    m_cleanupCode.clear();
    const auto ids = m_cleanupIds;
    m_api.post("/drive/cleanup/confirm", {{"code", code}}, [this, ids, request](Response r) {
        if (request != m_cleanupEpoch) return;
        cancelCleanup();
        if (!r.ok()) {
            refreshLibrary();
            return fail(r.status == 409 ? cleanupExpired : r.error);
        }
        if (!r.json["ok"].toBool() || r.json["count"].toInt() <= 0) {
            refreshLibrary();
            return fail(cleanupExpired);
        }
        for (const auto &id : ids) markDeleted(id);
        m_quotaExceeded = false;
        emit notice(r.json["cleanup_pending"].toBool() ? QStringLiteral("云端记录已删除，核心正在释放空间。")
                                                        : QStringLiteral("已清理 %1 项，本地文件保持不变。").arg(r.json["count"].toInt()));
        renderLibrary(); renderMessages(); renderTransfers(); refreshLibrary(); schedule();
    });
}
void Desk::markDeleted(const QString &id) {
    if (!isId(id)) return;
    m_deleted.insert(id);
    m_store.put("purged", id, {{"removed", true}});
    const auto job = m_tasks.value(id);
    QStringList messages;
    if (job) {
        if (job->stop) job->stop->store(true);
        job->active = false; job->committed = false; job->reserved = false; job->state = "deleted"; job->error.clear();
        job->manifest = {}; job->speed = 0; persist(job);
        if (!job->drive) messages.append(job->message);
    }
    for (const auto &item : std::as_const(m_inventoryRecords))
        if (item["id"] == id && isId(item["message_id"].toString())) messages.append(item["message_id"].toString());
    for (const auto &row : std::as_const(m_window))
        if (row["transferId"] == id) messages.append(row["id"].toString());
    messages.removeDuplicates();
    for (const auto &message : messages) {
        auto card = m_store.get("message", message);
        if (!card.isEmpty()) { card["state"] = "deleted"; saveMessage(card); }
        m_store.erase("detail", message);
        m_store.erase("outbox", message);
    }
    m_store.erase("pending-entry", id);
    m_store.erase("snapshot", id);
    m_store.erase("drive-detail", id);
}
} // namespace PaDesk


