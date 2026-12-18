#include "desk.h"
#include <QDateTime>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSet>

namespace PaDesk {
namespace {
constexpr qsizetype maxRecord = 8 * 1024 * 1024;
constexpr qsizetype maxLine = (maxRecord + 42) / 3 * 4 + 4;
const auto invalid = QStringLiteral("无法验证备份，请检查文件、账号和云盘密钥。");
QJsonObject recordFor(const Store &store, const QJsonObject &row, const QString &self) {
    const auto id = row["id"].toString();
    const auto peer = row["peer"].toString();
    const bool mine = row["mine"].toBool(), withdrawn = row["retracted"].toBool();
    const auto from = row["sender"].toString(mine ? self : peer);
    const auto to = row["recipient"].toString(mine ? peer : self);
    if (!isId(id) || !isId(from) || !isId(to) || !isId(peer) || row["seq"].toInteger() <= 0 ||
        !store.get("outbox", id).isEmpty() || !store.get("hidden", id).isEmpty()) return {};
    QJsonObject result{{"id",id},{"from",from},{"to",to},{"seq",row["seq"]},{"created_at",row["created"]},
                       {"read_at",row["readAt"]},{"retracted",withdrawn},{"message",QJsonValue::Null}};
    if (withdrawn) return result;
    QJsonObject payload{{"id",id},{"v",1},{"from",from},{"to",to},{"text",row["text"]},{"kind",row["type"]}};
    if (isId(row["replyTo"].toString())) {
        payload["reply_to"] = row["replyTo"];
        payload["quote"] = row["replyText"];
    }
    if (row["type"] != "text") {
        const auto data = store.get("detail",id);
        if (data["id"] != row["transferId"] || !Files::parse(data)) return {};
        result["transfer_id"] = row["transferId"];
        payload["attachment"] = data;
    }
    if (!checkedMessage(payload,result)) return {};
    result["message"] = payload;
    return result;
}
QByteArray backupContext(const QJsonObject &header) {
    return ("padesk/backup/v1:" + header["owner"].toString() + ":" + header["key_id"].toString() +
            ":" + header["id"].toString() + ":").toUtf8();
}
bool validRecord(const QJsonObject &row) {
    const auto from = row["from"].toString(), to = row["to"].toString();
    if (!isId(from) || !isId(to) || from == to || !isId(row["id"].toString()) ||
        row["seq"].toInteger() <= 0 || row["created_at"].toInteger() <= 0 ||
        !row["retracted"].isBool() || (row.contains("read_at") && !row["read_at"].isNull() &&
         row["read_at"].toInteger() <= 0)) return false;
    if (row["retracted"].toBool()) return row["message"].isNull();
    const auto payload = row["message"].toObject();
    if (payload["from"] != from || payload["to"] != to || !checkedMessage(payload,row)) return false;
    if (payload["kind"] != "text") {
        const auto file = Files::parse(payload["attachment"].toObject());
        if (!file || file.value.folder() != (payload["kind"] == "folder")) return false;
    }
    return true;
}
}
QJsonObject Desk::localRecord(const QString &id) const {
    return recordFor(m_store, m_store.get("message",id), m_deviceId);
}
bool Desk::mergeRecord(const QJsonObject &record, const QJsonObject &index) {
    if (!validRecord(record) || !m_authenticated || !m_driveReady) return false;
    const auto id = record["id"].toString(), from = record["from"].toString(), to = record["to"].toString();
    const auto owner = [this](const QString &who) {
        return who == m_deviceId ? m_accountId : m_store.get("key",who)["user_id"].toString();
    };
    const bool mine = from == m_deviceId || (to != m_deviceId && owner(from) == m_accountId);
    const auto peer = mine ? to : from;
    if ((!mine && owner(to) != m_accountId) || !validPeer(peer)) return index.isEmpty();
    if (!m_store.get("hidden",id).isEmpty() || !m_store.get("outbox",id).isEmpty()) return true;
    QJsonObject wire = record;
    wire["indexed"] = !index.isEmpty();
    wire["from"] = mine ? m_deviceId : from;
    wire["to"] = mine ? to : m_deviceId;
    if (!index.isEmpty()) {
        for (const auto *field : {"id","seq","from","to","retracted","created_at"})
            if (wire[field] != index[field]) return false;
        if ((index.contains("original_from") && index["original_from"] != from) ||
            (index.contains("original_to") && index["original_to"] != to)) return false;
        if (wire["transfer_id"].toString() != index["transfer_id"].toString() || index["available"].toBool()) return false;
        wire["read_at"] = index["read_at"];
    }
    const auto prior = m_store.get("message", id);
    if (!prior.isEmpty() && (prior["seq"] != wire["seq"] || prior["peer"] != peer || prior["mine"].toBool() != mine))
        return false;
    if (!prior.isEmpty() && (prior["retracted"].toBool() || !wire["retracted"].toBool())) return true;
    wire["history"] = QJsonObject{{"from",from},{"to",to}};
    return ingest(wire,record["message"].toObject(),true);
}
void Desk::exportBackup(const QString &file) {
    if (!m_authenticated || !m_driveReady || m_storageBusy) return;
    QString path = file;
    if (path.isEmpty()) path = QFileDialog::getSaveFileName(nullptr,QStringLiteral("导出加密聊天备份"),
        "PaDesk-" + QDate::currentDate().toString("yyyyMMdd") + ".padesk-backup",QStringLiteral("PaDesk 备份 (*.padesk-backup)"));
    if (path.isEmpty()) return;
    const QFileInfo target(path);
    if (target.suffix().toLower() != "padesk-backup" || target.isSymLink() ||
        !Files::safeSource(target.absolutePath()) || target.exists())
        return fail(QStringLiteral("请选择一个尚不存在的本机 .padesk-backup 文件。"));
    const QJsonObject header{{"v",1},{"kind","padesk-backup"},{"owner",m_accountId},{"key_id",m_driveKeyId},{"id",newId()}};
    m_storageBusy = true; emit storageChanged();
    worker([path,header,key=m_driveKey,self=m_deviceId,local=m_identity.storageKey,dir=m_profilePath]() -> qint64 {
        Store store;
        if (!store.open(dir,local).isEmpty() || !store.begin()) return -1;
        QSaveFile out(path);
        const auto first = compact(header) + '\n';
        if (!out.open(QIODevice::WriteOnly) || out.write(first) != first.size()) return -1;
        const auto aad = backupContext(header);
        qint64 count = 0;
        auto line = [&](const QJsonObject &row) {
            auto plain = compact(row);
            if (plain.size() > maxRecord) return false;
            const auto packet = encrypt(plain,aad + QByteArray::number(count),key);
            wipe(plain);
            const auto sealed = packet.value.toBase64() + '\n';
            return packet && out.write(sealed) == sealed.size();
        };
        for (int offset = 0;; offset += 40) {
            const auto rows = store.list("message",{},40,offset);
            if (!store.lastError().isEmpty()) return -1;
            for (const auto &card : rows) {
                const auto row = recordFor(store,card,self);
                if (row.isEmpty()) continue;
                if (!line(row)) return -1;
                ++count;
            }
            if (rows.size() < 40) break;
        }
        if (!store.commit() || !line({{"end",true},{"count",count}}) || QFileInfo::exists(path) || !out.commit()) return -1;
        return count;
    }, [this,path](qint64 count) {
        m_storageBusy = false;
        if (count < 0) fail(QStringLiteral("备份未完成，原始记录保留。"));
        else {
            m_storage["backup"] = QFileInfo(path).size();
            m_store.put("profile","backup",{{"path",path}});
            emit notice(QStringLiteral("已导出 %1 条加密记录").arg(count));
        }
        emit storageChanged();
    });
}
void Desk::importBackup(const QString &file) {
    if (!m_authenticated || !m_driveReady || m_storageBusy) return;
    auto path = file;
    if (path.isEmpty()) path = QFileDialog::getOpenFileName(nullptr,QStringLiteral("导入加密聊天备份"),{},
                                                          QStringLiteral("PaDesk 备份 (*.padesk-backup)"));
    if (path.isEmpty()) return;
    if (!Files::safeSource(path) || !QFileInfo(path).isFile()) return fail(invalid);
    QFile input(path);
    if (!input.open(QIODevice::ReadOnly)) return fail(invalid);
    const auto first = input.readLine(4096);
    const auto header = QJsonDocument::fromJson(first).object();
    const auto key = m_epochKeys.value(header["key_id"].toString());
    if (!first.endsWith('\n') || header.size() != 5 || header["v"].toInt() != 1 ||
        header["kind"] != "padesk-backup" || header["owner"] != m_accountId ||
        !isId(header["id"].toString()) || key.size() != 32) return fail(invalid);
    const auto aad = backupContext(header);
    // A single SQLite transaction makes the authenticated final marker
    // mandatory. No local message, event or read receipt leaves this device.
    if (!m_store.begin()) return fail(QStringLiteral("本机历史库当前不可写。"));
    qint64 line = 0;
    bool success = false;
    while (!input.atEnd()) {
        auto raw = input.readLine(maxLine);
        if (raw.isEmpty() || raw.size() >= maxLine) break;
        if (raw.endsWith('\n')) raw.chop(1);
        auto plain = decrypt(unbase64(QString::fromLatin1(raw)),aad + QByteArray::number(line),key);
        if (!plain || plain.value.size() > maxRecord) break;
        const auto row = QJsonDocument::fromJson(plain.value).object();
        wipe(plain.value);
        if (row["end"].toBool()) {
            success = row.size() == 2 && row["count"].toInteger(-1) == line && input.atEnd() &&
                      input.error() == QFile::NoError && m_store.commit();
            break;
        }
        if (!mergeRecord(row)) break;
        ++line;
    }
    if (!success) { m_store.rollback(); return fail(invalid); }
    refreshStorage();
    if (validPeer(m_selectedDeviceId)) {
        m_visible.clear();
        m_window.clear();
        localHistory(false);
        m_hasMoreMessages=m_cloudMore||m_localMore;
        renderMessages();
        emit paginationChanged();
    }
    emit notice(QStringLiteral("已校验 %1 条备份记录，重复项已合并").arg(line));
}
} // namespace PaDesk
