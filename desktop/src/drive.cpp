#include "desk.h"
#include <QDateTime>
#include <QFileDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <algorithm>

namespace PaDesk {
namespace {
QByteArray entryAad(const QString &user, const QString &id, const QString &keyId) {
    return ("drive:" + user + ":" + id + ":" + keyId).toUtf8();
}
QJsonObject keyEnvelope(const QString &keyId, const QString &sender, const QString &target,
                        const QString &account, const QByteArray &key) {
    return {{"v", 1}, {"kind", "drive-key"}, {"key_id", keyId}, {"from", sender}, {"to", target},
            {"user_id", account}, {"key", QString::fromLatin1(key.toBase64())}};
}
QString entryPath(const QString &id) { return "/drive/entries/" + id; }
const auto keyFailure = QStringLiteral("云盘密钥校验失败，已停止读写。请核对设备身份。");
const auto malformed = QStringLiteral("云盘条目未通过完整性校验。");
const auto waiting = QStringLiteral("等待持有云盘密钥的已批准设备上线。");
} // namespace

void Desk::setDriveStatus(const QString &text) {
    m_driveStatus = text;
    emit libraryChanged();
}
void Desk::updateDriveKey() {
    if (!m_authenticated || !m_devicesReady) return;
    if (m_keyPending) { m_keyRefreshAgain = true; return; }
    m_keyPending = true;
    m_api.get("/drive/key", [this](Response response) {
        m_keyPending = false;
        if (m_keyRefreshAgain) {
            m_keyRefreshAgain = false;
            QTimer::singleShot(250, this, &Desk::updateDriveKey);
        }
        if (!response.ok()) return setDriveStatus(response.error);
        auto info = response.json;
        const auto keyId = info["key_id"].toString();
        const auto pin = m_store.get("profile", "drive-key");
        auto invalidate = [this] {
            m_driveReady = false; wipe(m_driveKey); m_driveKeyId.clear();
            setDriveStatus(keyFailure);
        };
        if (info["key_id"].isNull()) {
            // A lost or rolled-back server record must never rotate an established key.
            if (!pin.isEmpty() || m_driveReady) return invalidate();
            const auto candidate = randomBytes(32);
            const auto newKeyId = newId();
            const auto box = m_identity.seal(keyEnvelope(newKeyId, m_deviceId, m_deviceId, m_accountId, candidate),
                                             m_identity.publicKey);
            if (!box) return invalidate();
            m_keyPending = true;
            m_api.post("/drive/key", {{"key_id", newKeyId}, {"to", m_deviceId},
                {"body", QString::fromLatin1(box.value)}}, [this](Response r) {
                m_keyPending = false;
                // A racing approved device may have created the key first. Always open the
                // committed envelope, never a provisional secret captured by a callback.
                if (r.ok() || r.status == 409) updateDriveKey();
                else setDriveStatus(r.error);
            });
            return;
        }
        if (!isId(keyId) || (!pin.isEmpty() && pin["key_id"] != keyId)) return invalidate();
        auto envelope = info["envelope"].toObject();
        if (envelope.isEmpty()) {
            m_driveReady = false;
            wipe(m_driveKey);
            m_driveKeyId.clear();
            setDriveStatus(waiting);
            QTimer::singleShot(4000, this, [this, epoch = m_epoch] {
                if (epoch == m_epoch && !m_driveReady && !m_keyPending && m_driveStatus == waiting) updateDriveKey();
            });
            return;
        }
        const auto sender = envelope["from"].toString();
        if (!isId(sender) || envelope["to"] != m_deviceId || envelope["from_user_id"] != m_accountId)
            return invalidate();
        const auto publicKey = unbase64(envelope["from_public_key"].toString());
        if (publicKey.size() != 32) return invalidate();
        if (sender == m_deviceId) {
            if (publicKey != m_identity.publicKey) return invalidate();
        } else {
            // A historical issuer can have been revoked since issuing this envelope.
            // Its key is checked here only, and is never added to the active peer map.
            const auto known = m_store.get("key", sender);
            if ((!known.isEmpty() && (known["user_id"] != m_accountId ||
                 unbase64(known["public_key"].toString()) != publicKey)) ||
                (m_keys.contains(sender) && (m_keys.value(sender) != publicKey ||
                                             !m_peers.value(sender)["mine"].toBool()))) return invalidate();
            if (known.isEmpty() && !m_store.put("key", sender, {{"user_id", m_accountId},
                {"public_key", QString::fromLatin1(publicKey.toBase64())}})) return invalidate();
        }
        envelope["key_id"] = keyId;
        auto unlocked = m_identity.openDriveKey(envelope, publicKey, m_accountId);
        if (!unlocked) return invalidate();
        const auto digest = QString::fromLatin1(sha256(unlocked.value).toHex());
        if (!pin.isEmpty() && pin["hash"] != digest) return invalidate();
        if (pin.isEmpty() && !m_store.put("profile", "drive-key", {{"key_id", keyId}, {"hash", digest}}))
            return invalidate();
        enableDrive(keyId, unlocked.value);
        for (const auto &v : info["missing"].toArray()) shareDriveKey(v.toString());
    });
}
void Desk::enableDrive(const QString &keyId, const QByteArray &key) {
    const bool wasReady = m_driveReady;
    m_driveKeyId = keyId;
    m_driveKey = key;
    m_driveReady = true;
    setDriveStatus({});
    if (!wasReady) { schedule(); refreshLibrary(); }
}
void Desk::shareDriveKey(const QString &peer) {
    if (!m_driveReady || !validPeer(peer) || !m_peers.value(peer)["mine"].toBool() ||
        m_keySending.contains(peer) || m_keySending.size() >= 4) return;
    const auto payload = keyEnvelope(m_driveKeyId, m_deviceId, peer, m_accountId, m_driveKey);
    const auto sealed = m_identity.seal(payload, m_keys.value(peer));
    if (!sealed) return;
    m_keySending.insert(peer);
    m_api.post("/drive/key", {{"key_id", m_driveKeyId}, {"to", peer},
        {"body", QString::fromLatin1(sealed.value)}}, [this, peer](Response r) {
        m_keySending.remove(peer);
        if (!r.ok() && r.status != 409) setDriveStatus(QStringLiteral("其他设备的云盘授权将在下次同步时重试。"));
    });
}
Result<QJsonObject> Desk::unpackEntry(const QString &id, const QJsonObject &wire) const {
    const auto invalid = Result<QJsonObject>::fail(malformed);
    if (!m_driveReady || !isId(id) || wire["id"] != id || wire["key_id"] != m_driveKeyId ||
        wire["body"].toString().size() > 8 * 1024 * 1024) return invalid;
    const auto plain = decrypt(unbase64(wire["body"].toString()), entryAad(m_accountId, id, m_driveKeyId), m_driveKey);
    if (!plain) return invalid;
    const auto data = QJsonDocument::fromJson(plain.value).object();
    const auto manifest = data["attachment"].toObject();
    static const QStringList kinds{"file", "image", "video", "voice", "folder"};
    if (data["v"].toInt() != 1 || data["id"] != id || manifest["id"] != id ||
        !kinds.contains(data["kind"].toString())) return invalid;
    const auto validated = Files::parse(manifest);
    if (!validated || validated.value.folder() != (data["kind"] == "folder")) return invalid;
    return {data, {}};
}
void Desk::publishDriveEntry(const Task &job) {
    if (!current(job, job->stop)) return;
    if (!m_driveReady || m_driveKey.size() != 32)
        return transferError(job, QStringLiteral("云盘密钥尚未同步。"));
    auto wire = m_store.get("pending-entry", job->id);
    if (wire.isEmpty()) {
        const QJsonObject payload{{"v", 1}, {"id", job->id}, {"kind", job->kind},
                                  {"attachment", job->manifest.toJson()}};
        const auto box = encrypt(compact(payload), entryAad(m_accountId, job->id, m_driveKeyId), m_driveKey);
        if (!box) return transferError(job, box.error);
        wire = {{"key_id", m_driveKeyId}, {"body", QString::fromLatin1(box.value.toBase64())}};
        if (!m_store.put("pending-entry", job->id, wire)) return transferError(job, m_store.lastError());
    }
    if (wire["key_id"] != m_driveKeyId) return transferError(job, keyFailure);
    const auto stop = job->stop;
    m_api.post(entryPath(job->id), wire, [this, job, stop](Response r) {
        if (!current(job, stop)) return;
        if (r.ok()) return completeDriveUpload(job);
        if (r.status != 409) return transferError(job, r.error, r.retryable());
        m_api.get(entryPath(job->id), [this, job, stop](Response existing) {
            if (!current(job, stop)) return;
            if (!existing.ok()) return transferError(job, existing.error, existing.retryable());
            const auto data = unpackEntry(job->id, existing.json);
            if (!data || data.value["attachment"].toObject() != job->manifest.toJson() || data.value["kind"] != job->kind)
                return transferError(job, malformed);
            completeDriveUpload(job);
        });
    });
}
void Desk::completeDriveUpload(const Task &job) {
    QJsonObject card{{"id", job->id}, {"transferId", job->id}, {"mine", true}, {"fileName", job->name},
        {"size", job->size}, {"type", job->kind}, {"localPath", job->source}, {"state", "hosted"},
        {"created", job->created}, {"key_id", m_driveKeyId}};
    if (!saveDriveCard(card)) return transferError(job, m_store.lastError());
    if (!job->drive) return submitChatAttachment(job);
    job->localPath = job->source;
    job->committed = true;
    job->active = false; job->done = job->size; job->speed = 0;
    job->state = "hosted"; job->error.clear();
    persist(job);
    m_store.erase("snapshot", job->id);
    m_store.erase("pending-entry", job->id);
    job->manifest = {};
    refreshLibrary(); schedule();
}
bool Desk::saveDriveCard(const QJsonObject &card) {
    const auto id = card["id"].toString();
    if (!isId(id) || !m_store.put("drive-card", id, card, {}, card["created"].toInteger())) return false;
    if (m_driveOpen) m_cloudObjects.insert(id, card);
    return true;
}
QJsonObject Desk::localCard(const QString &id) const {
    const auto card = m_store.get("message", id);
    return card.isEmpty() ? m_store.get("drive-card", id) : card;
}
// Validate the full selection before queueing the first item.
void Desk::uploadLibraryUrls(const QVariantList &urls) {
    if (!m_driveReady) return fail(m_driveStatus.isEmpty() ? waiting : m_driveStatus);
    if (urls.size() > Files::maxEntries) return fail(QStringLiteral("选择项目过多，请分批上传。"));
    QStringList paths;
    for (const auto &value : urls) {
        const QUrl url = value.toUrl();
        if (!url.isLocalFile() || !url.host().isEmpty() || !Files::safeSource(url.toLocalFile()))
            return fail(QStringLiteral("请上传本机文件或文件夹，不能上传链接。"));
        paths.append(url.toLocalFile());
    }
    for (const auto &path : std::as_const(paths)) startUpload(m_deviceId, path, {}, true);
}
void Desk::uploadLibraryFiles() {
    if (!m_driveReady) return fail(m_driveStatus.isEmpty() ? waiting : m_driveStatus);
    auto *picker = new QFileDialog(nullptr, QStringLiteral("上传到私人云盘"));
    picker->setAttribute(Qt::WA_DeleteOnClose);
    picker->setFileMode(QFileDialog::ExistingFiles);
    picker->setOption(QFileDialog::DontResolveSymlinks);
    connect(picker, &QFileDialog::filesSelected, this, [this, epoch = m_epoch](const QStringList &paths) {
        if (epoch != m_epoch || !m_driveReady) return;
        for (const auto &path : paths) startUpload(m_deviceId, path, {}, true);
    });
    picker->open();
}
void Desk::uploadLibraryFolder() {
    if (!m_driveReady) return fail(m_driveStatus.isEmpty() ? waiting : m_driveStatus);
    auto *picker = new QFileDialog(nullptr, QStringLiteral("上传文件夹到私人云盘"));
    picker->setAttribute(Qt::WA_DeleteOnClose);
    picker->setFileMode(QFileDialog::Directory);
    picker->setOption(QFileDialog::DontResolveSymlinks);
    connect(picker, &QFileDialog::fileSelected, this, [this, epoch = m_epoch](const QString &path) {
        if (epoch == m_epoch && m_driveReady) startUpload(m_deviceId, path, {}, true);
    });
    picker->open();
}
void Desk::sendLibraryTo(const QVariantList &ids, const QString &peer) {
    if (!validPeer(peer)) return fail(QStringLiteral("请选择已批准的接收设备。"));
    QStringList paths;
    for (const auto &item : ids) {
        const auto id = item.toString();
        const auto card = m_cloudObjects.value(id);
        const auto path = card["localPath"].toString();
        if (!isId(id) || path.isEmpty() || !Files::safeSource(path)) return fail(QStringLiteral("请先将这些附件下载到本机。"));
        paths.append(path);
    }
    for (const auto &path : std::as_const(paths)) startUpload(peer, path);
}
void Desk::downloadLibrary(const QString &id) {
    if (!isId(id) || !m_driveReady || !m_driveOpen) return;
    QJsonObject info;
    for (const auto &item : std::as_const(m_inventoryRecords)) if (item["id"] == id) { info = item; break; }
    if (info["state"] != "committed") return fail(QStringLiteral("该文件尚未完成托管。"));
    if (!info["has_entry"].toBool()) {
        const auto message = info["message_id"].toString();
        if (isId(message) && !m_store.get("detail", message).isEmpty()) return download(message);
        return fail(QStringLiteral("旧附件尚未关联云盘，请从原会话下载。"));
    }
    const auto prior = m_tasks.value(id);
    if (prior && prior->active) return;
    if (prior && prior->drive && prior->direction == "download" &&
        (prior->state == "paused" || prior->state == "failed")) return resumeTransfer(id);
    m_api.get(entryPath(id), [this, id, info](Response r) {
        if (!r.ok()) return fail(r.error);
        if (m_deleted.contains(id)) return;
        const auto result = unpackEntry(id, r.json);
        if (!result) return fail(result.error);
        const auto manifest = result.value["attachment"].toObject();
        if (manifest["size"] != info["size"]) return fail(malformed);
        const auto previous = m_tasks.value(id);
        if (previous && previous->active) return;
        acceptDriveManifest(id, result.value);
        if (!m_store.put("drive-detail", id, manifest)) return fail(m_store.lastError());
        auto job = std::make_shared<Job>();
        job->id = job->message = id; job->peer = m_deviceId;
        job->sender = info["from"].toString(); job->recipient = info["to"].toString();
        if (!isId(job->sender) || !isId(job->recipient)) return fail(malformed);
        job->drive = true; job->direction = "download"; job->state = "downloading";
        job->kind = result.value["kind"].toString(); job->name = manifest["name"].toString();
        job->destination = m_downloadDir; job->size = manifest["size"].toInteger();
        job->created = QDateTime::currentSecsSinceEpoch();
        m_tasks.insert(id, job); m_order.removeAll(id); m_order.prepend(id);
        persist(job); schedule();
    });
}
} // namespace PaDesk
