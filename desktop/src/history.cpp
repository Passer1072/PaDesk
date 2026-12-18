#include "desk.h"
#ifdef PADESK_HAS_RTC
#include "network/peerrelay.h"
#endif
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>

namespace PaDesk {
namespace {
constexpr int envelopeLimit = 8 * 1024 * 1024 - 1024;
QJsonObject sealCopy(const Identity &identity, const QString &author, const QJsonObject &payload,
                     const QJsonObject &target) {
    const auto owner = target["owner"].toString(), key = target["key_id"].toString();
    if (!isId(owner) || !isId(key) || !isId(author) || !isId(payload["id"].toString())) return {};
    const auto packet = identity.seal({{"v", 1}, {"kind", "chat-history"}, {"owner", owner},
        {"key_id", key}, {"author", author}, {"message", payload}}, unbase64(target["public_key"].toString()));
    if (!packet || packet.value.size() >= envelopeLimit) return {};
    return {{"id", payload["id"]}, {"owner", owner}, {"key_id", key}, {"body", QString::fromLatin1(packet.value)}};
}
}

void Desk::requestSibling(const QJsonArray &gaps) {
#ifdef PADESK_HAS_RTC
    if (m_relay && m_historyReady) m_relay->recover(gaps);
#else
    Q_UNUSED(gaps);
#endif
}
void Desk::resetAccountHistory() {
    m_backfill.stop();
    m_historyEvents.stop();
    wipe(m_accountHistory.secretKey);
    for (auto &key : m_epochKeys) wipe(key);
    m_epochKeys.clear();
    m_initialKeyId.clear();
    m_accountHistory = {};
    m_historyTargets.clear();
    m_historyReady = m_registeringHistory = m_backfilling = m_historyAgain = m_usageBusy = false;
    m_storedMessages.clear();
    cancelStorage();
    if (!m_authenticated) {
        m_fileCap = m_fileUsed = 0;
        m_historyRevision = -1;
        m_storage.clear();
    }
    emit storageChanged();
}
void Desk::trackHistoryKey(const QJsonObject &device) {
    const auto owner = device["user_id"].toString(), key = device["history_key_id"].toString();
    if (!isId(owner) || !isId(key) || unbase64(device["history_public_key"].toString()).size() != 32) return;
    const QJsonObject item{{"owner", owner}, {"key_id", key}, {"public_key", device["history_public_key"]}};
    const auto known = m_store.get("history-key", owner + ":" + key);
    if ((!known.isEmpty() && known != item) || (known.isEmpty() && !m_store.put("history-key", owner + ":" + key, item))) {
        fail(QStringLiteral("账号的历史公钥与本机记录不符，已暂停向该账号同步。"));
        return;
    }
    m_historyTargets.insert(owner, item);
}
void Desk::configureHistory(const QJsonObject &status) {
    if (!m_historySync || !m_driveReady || !m_authenticated || m_registeringHistory) return;
    if (m_accountHistory.publicKey.isEmpty())
        m_accountHistory = HistoryKey::derive(m_accountId, m_driveKeyId, m_driveKey);
    const auto key = QString::fromLatin1(m_accountHistory.publicKey.toBase64());
    const QJsonObject target{{"owner", m_accountId}, {"key_id", m_driveKeyId}, {"public_key", key}};
    const auto prior = m_store.get("history-key", m_accountId + ":" + m_driveKeyId);
    if (key.isEmpty() || (!prior.isEmpty() && prior != target) ||
        (status["history_public_key"].isString() && status["history_public_key"] != key)) {
        m_historyReady = false;
        return fail(QStringLiteral("聊天记录密钥校验失败，同步已暂停。"));
    }
    m_historyTargets.insert(m_accountId, target);
    if (m_historyReady) return queueBackfill(1000);
    m_registeringHistory = true;
    m_api.post("/history/key", {{"key_id", m_driveKeyId}, {"public_key", key}}, [this, target](Response r) {
        m_registeringHistory = false;
        if (!m_driveReady || target["key_id"] != m_driveKeyId) return;
        if (!r.ok() || !r.json["ok"].toBool() || !m_store.put("history-key", m_accountId + ":" + m_driveKeyId, target))
            return setDriveStatus(QStringLiteral("未能验证聊天记录密钥，稍后重试。"));
        m_historyReady = true;
        m_historyTargets.insert(m_accountId, target);
        conversations();
        sync();
        queueBackfill();
        refreshStorage();
    });
}
void Desk::queueBackfill(int delay) {
    if (!m_historyReady || !m_authenticated || !m_driveReady) return;
    if (m_backfilling) { m_historyAgain = true; return; }
    if (!m_backfill.isActive()) m_backfill.start(delay);
}
void Desk::retryHistory() {
    if (!m_authenticated) return;
    fetchDevices();
    queueBackfill(0);
    refreshStorage();
    sync();
}
void Desk::finishBackfill() {
    m_backfilling = false;
    if (m_historyAgain) { m_historyAgain = false; queueBackfill(800); }
}
void Desk::backfill(qint64 before) {
    if (!m_historyReady || !m_authenticated || !m_driveReady) return finishBackfill();
    if (!before && m_storage.remove("migration_problem")) emit storageChanged();
    m_backfilling = true;
    m_api.get("/history/pending?before=" + QString::number(before) + "&limit=24", [this,before](Response r) {
        const auto page = r.json["messages"].toArray();
        if (!r.ok() || !r.json["messages"].isArray() || page.size()>24) {
            m_storage["migration_problem"]=QStringLiteral("未能查询待同步记录，请稍后重试。");
            emit storageChanged();
            return finishBackfill();
        }
        if (!m_historyReady || page.isEmpty()) return finishBackfill();
        qint64 last = before;
        QList<QJsonObject> trusted;
        bool missing = false;
        for (const auto &value : page) {
            auto wire = value.toObject();
            const auto seq = wire["seq"].toInteger();
            if (seq <= 0 || (last && seq >= last)) return finishBackfill();
            last = seq;
            const auto from = wire["from"].toString(), to = wire["to"].toString();
            const bool mine = from == m_deviceId;
            const auto peer = mine ? to : from;
            if ((!mine && to != m_deviceId) || !validPeer(peer) || wire["retracted"].toBool() ||
                !isId(wire["id"].toString()) || wire["history"].isObject()) continue;
            QJsonArray targets;
            const auto account = m_peers.value(peer)["ownerId"].toString();
            for (const auto &v : wire["targets"].toArray()) {
                const auto target = v.toObject();
                const auto owner = target["owner"].toString();
                if ((owner != m_accountId && (!mine || owner != account)) ||
                    !m_historyTargets.contains(owner) || m_historyTargets.value(owner) != target || targets.contains(v)) continue;
                targets.append(target);
            }
            if (targets.isEmpty()) { missing = true; continue; }
            // Construct local-only context separately. A network field must
            // never be mistaken for a trusted local copy of an expired body.
            QJsonObject job{{"wire",wire},{"targets",targets},
                {"device_key",QString::fromLatin1(m_keys.value(peer).toBase64())}};
            if (wire["delivery_expired"].toBool() && wire["body"].toString().isEmpty()) {
                const auto id = wire["id"].toString();
                const auto card = m_store.get("message",id);
                const auto record = localRecord(id);
                if (card["imported"].toBool() || card["unverified"].toBool() ||
                    record["id"]!=id || record["seq"]!=wire["seq"] || record["from"]!=from || record["to"]!=to ||
                    record["retracted"].toBool() || record["created_at"]!=wire["created_at"] ||
                    record["transfer_id"].toString()!=wire["transfer_id"].toString()) {
                    missing = true; continue;
                }
                job["local"] = record["message"];
            }
            trusted.append(job);
        }
        if (missing) {
            m_storage["migration_problem"]=QStringLiteral("旧记录尚未补齐，请让原收发设备上线并重试。");
            emit storageChanged();
        }
        const auto more = r.json["has_more"].toBool() ? last : 0;
        // A page of original messages is transformed in memory only. This
        // path never creates local rows, opens a thread or marks messages read.
        worker([trusted, identity = m_identity, author = m_deviceId] {
            QList<QJsonArray> batches;
            QJsonArray entries;
            qsizetype bytes = 0;
            bool incomplete = false;
            for (const auto &job : trusted) {
                const auto wire = job["wire"].toObject();
                const auto decoded = job.contains("local") ? checkedMessage(job["local"].toObject(),wire) :
                    identity.open(wire,unbase64(job["device_key"].toString()));
                if (!decoded || (decoded.value["kind"] != "text" && !Files::parse(decoded.value["attachment"].toObject()))) {
                    incomplete = true; continue;
                }
                for (const auto &v : job["targets"].toArray()) {
                    const auto copy = sealCopy(identity, author, decoded.value, v.toObject());
                    if (copy.isEmpty()) { incomplete = true; continue; }
                    const auto size = compact(copy).size() + 1;
                    if (size >= envelopeLimit) { incomplete = true; continue; }
                    if (bytes + size >= envelopeLimit || entries.size() == 48) {
                        batches.append(entries); entries = {}; bytes = 0;
                    }
                    entries.append(copy); bytes += size;
                }
            }
            if (!entries.isEmpty()) batches.append(entries);
            return std::make_pair(std::move(batches),incomplete);
        }, [this,more](auto result) {
            if (result.second) {
                m_storage["migration_problem"]=QStringLiteral("部分旧记录未通过验证或体积过大，已跳过。");
                emit storageChanged();
            }
            sendBackfill(std::move(result.first),more);
        });
    });
}
void Desk::sendBackfill(QList<QJsonArray> batches, qint64 before) {
    if (!m_historyReady || !m_driveReady) return finishBackfill();
    if (batches.isEmpty()) {
        if (!before) return finishBackfill();
        QTimer::singleShot(160, this, [this,before,epoch = m_epoch] { if (epoch == m_epoch) backfill(before); });
        return;
    }
    const auto first = batches.takeFirst();
    m_api.post("/history/batch", {{"entries", first}}, [this,first,batches = std::move(batches),before](Response r) mutable {
        if (!r.ok() || !r.json["ok"].toBool()) {
            m_storage["migration_problem"]=QStringLiteral("旧记录同步中断，请稍后重试。");
            emit storageChanged();
            return finishBackfill();
        }
        for (const auto &v : r.json["results"].toArray()) {
            const auto result = v.toObject();
            const auto id = result["id"].toString();
            if (!isId(id) || result["owner"]!=m_accountId || !std::any_of(first.constBegin(),first.constEnd(),
                [&](const auto &entry){return entry.toObject()["id"]==id && entry.toObject()["owner"]==m_accountId;})) continue;
            auto card = m_store.get("message",id);
            if (!card.isEmpty() && !card["retracted"].toBool() && card["seq"].toInteger()>0) {
                card["archived"] = result["status"]=="archived";
                if (result["status"]=="rolled" || result["status"]=="cleared") card["available"]=false;
                m_store.put("message",id,card,card["peer"].toString(),
                    card["created"].toInteger()*1000000+card["seq"].toInteger()%1000000);
                if (m_window.contains(id)) cacheMessage(card);
            }
        }
        updateUsage(r.json);
        if (!m_historyEvents.isActive()) m_historyEvents.start(180);
        sendBackfill(std::move(batches), before);
    });
}
void Desk::attachHistory(QJsonObject &wire) {
    if (!m_historyReady || !m_driveReady || wire["body"].toString().size() > 2 * 1024 * 1024) return;
    const auto peer = wire["to"].toString();
    auto original = wire;
    original["from"] = m_deviceId;
    const auto payload = m_identity.open(original, m_keys.value(peer));
    if (!payload) return;
    QJsonArray entries;
    const QSet<QString> owners{m_accountId, m_peers.value(peer)["ownerId"].toString()};
    for (const auto &owner : owners) {
        const auto entry = sealCopy(m_identity, m_deviceId, payload.value, m_historyTargets.value(owner));
        if (!entry.isEmpty()) entries.append(entry);
    }
    if (!entries.isEmpty()) wire["history"] = entries;
}
Result<QJsonObject> Desk::openHistory(const QJsonObject &wire) const {
    const auto reject = Result<QJsonObject>::fail(QStringLiteral("未能验证聊天记录的原始设备。"));
    const auto history = wire["history"].toObject();
    const auto from = history["from"].toString(), to = history["to"].toString();
    const auto author = history["author"].toString();
    if (!m_historyReady || !m_driveReady ||
        !isId(from) || !isId(to) || (author != from && author != to)) return reject;
    const auto self = QJsonObject{{"user_id",m_accountId},{"public_key",QString::fromLatin1(m_identity.publicKey.toBase64())}};
    const auto sender = from==m_deviceId ? self : m_store.get("key", from);
    const auto recipient = to==m_deviceId ? self : m_store.get("key", to);
    const bool mine = sender["user_id"] == m_accountId && to!=m_deviceId, ownRecipient = recipient["user_id"] == m_accountId;
    const auto peer = mine ? to : from;
    if ((!mine && !ownRecipient) || !validPeer(peer) || (author == to && !ownRecipient) ||
        wire["from"] != (mine ? m_deviceId : from) || wire["to"] != (mine ? to : m_deviceId)) return reject;
    const auto key = unbase64((author == from ? sender : recipient)["public_key"].toString());
    const auto epoch = history["key_id"].toString();
    if (epoch == m_driveKeyId) return m_accountHistory.open(wire, key, m_accountId, epoch);
    if (!m_epochKeys.contains(epoch)) return reject;
    return HistoryKey::derive(m_accountId, epoch, m_epochKeys.value(epoch)).open(wire, key, m_accountId, epoch);
}
} // namespace PaDesk
