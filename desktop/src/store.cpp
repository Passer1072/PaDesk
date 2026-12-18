#include "store.h"
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSqlQuery>

namespace PaDesk {
namespace {
QByteArray associated(const QString &kind, const QString &id, const QString &peer, qint64 order) {
    return QJsonDocument(QJsonArray{kind, id, peer, order}).toJson(QJsonDocument::Compact);
}
const QString storageError = QStringLiteral("本机记录保存失败，请确认磁盘空间和文件权限。");
} // namespace

Store::~Store() { close(); }
QString Store::open(const QString &directory, const QByteArray &key) {
    close();
    m_error.clear();
    if (key.size() != 32 || !QDir().mkpath(directory)) return storageError;
    const auto path = QDir(directory).filePath("history.sqlite3");
    if (QFileInfo(path).isSymLink()) return storageError;
    m_db = QSqlDatabase::addDatabase("QSQLITE", newId());
    m_db.setDatabaseName(path);
    m_db.setConnectOptions("QSQLITE_BUSY_TIMEOUT=1500");
    if (!m_db.open()) return storageError;
    m_key = key;
    QSqlQuery q(m_db);
    if (!q.exec("PRAGMA trusted_schema=OFF") || !q.exec("PRAGMA journal_mode=WAL") ||
        !q.exec("PRAGMA synchronous=FULL") ||
        !q.exec("CREATE TABLE IF NOT EXISTS records("
                "kind TEXT NOT NULL,id TEXT NOT NULL,peer TEXT NOT NULL,ord INTEGER NOT NULL,"
                "payload BLOB NOT NULL,PRIMARY KEY(kind,id)) WITHOUT ROWID") ||
        !q.exec("CREATE INDEX IF NOT EXISTS by_peer ON records(kind,peer,ord DESC)") ||
        !q.exec("CREATE INDEX IF NOT EXISTS by_time ON records(kind,ord DESC)"))
        return storageError;
    const auto check = get("profile", "check");
    if (!m_error.isEmpty()) return m_error;
    if (check.isEmpty() && !put("profile", "check", {{"v", 1}}))
        return storageError;
    return {};
}
void Store::close() {
    const auto name = m_db.connectionName();
    if (m_db.isOpen()) m_db.close();
    m_db = QSqlDatabase();
    if (!name.isEmpty()) QSqlDatabase::removeDatabase(name);
    wipe(m_key);
}
bool Store::put(const QString &kind, const QString &id, const QJsonObject &value,
                const QString &peer, qint64 order) {
    if (!isOpen() || kind.isEmpty() || id.isEmpty()) return false;
    const QString contact = peer.isNull() ? QStringLiteral("") : peer;
    const auto cipher = encrypt(compact(value), associated(kind, id, contact, order), m_key);
    if (!cipher) { m_error = cipher.error; return false; }
    QSqlQuery q(m_db);
    q.prepare("INSERT INTO records (kind,id,peer,ord,payload) VALUES (?,?,?,?,?) "
              "ON CONFLICT(kind,id) DO UPDATE SET peer=excluded.peer,ord=excluded.ord,payload=excluded.payload");
    q.addBindValue(kind);
    q.addBindValue(id);
    q.addBindValue(contact);
    q.addBindValue(order);
    q.addBindValue(cipher.value);
    if (q.exec()) return true;
    m_error = storageError;
    return false;
}
bool Store::erase(const QString &kind, const QString &id) {
    if (!isOpen()) return false;
    QSqlQuery q(m_db);
    q.prepare("DELETE FROM records WHERE kind=? AND id=?");
    q.addBindValue(kind);
    q.addBindValue(id);
    if (q.exec()) return true;
    m_error = storageError;
    return false;
}
QJsonObject Store::decode(const QString &kind, const QString &id, const QString &peer,
                          qint64 order, const QByteArray &bytes) const {
    const auto plain = decrypt(bytes, associated(kind, id, peer, order), m_key);
    if (!plain) { m_error = QStringLiteral("本机记录认证失败，无法安全读取。"); return {}; }
    const auto result = QJsonDocument::fromJson(plain.value);
    if (!result.isObject()) m_error = QStringLiteral("本机记录格式不正确。");
    return result.object();
}
QJsonObject Store::get(const QString &kind, const QString &id) const {
    if (!isOpen()) return {};
    QSqlQuery q(m_db);
    q.prepare("SELECT peer,ord,payload FROM records WHERE kind=? AND id=?");
    q.addBindValue(kind);
    q.addBindValue(id);
    if (!q.exec()) { m_error = storageError; return {}; }
    if (!q.next()) return {};
    return decode(kind, id, q.value(0).toString(), q.value(1).toLongLong(), q.value(2).toByteArray());
}
QList<QJsonObject> Store::list(const QString &kind, const QString &peer, int limit, int offset) const {
    QList<QJsonObject> result;
    if (!isOpen()) return result;
    QSqlQuery q(m_db);
    q.prepare(peer.isEmpty()
        ? "SELECT id,peer,ord,payload FROM records WHERE kind=? ORDER BY ord DESC,id DESC LIMIT ? OFFSET ?"
        : "SELECT id,peer,ord,payload FROM records WHERE kind=? AND peer=? ORDER BY ord DESC,id DESC LIMIT ? OFFSET ?");
    q.addBindValue(kind);
    if (!peer.isEmpty()) q.addBindValue(peer);
    q.addBindValue(limit);
    q.addBindValue(offset);
    if (!q.exec()) { m_error = storageError; return result; }
    while (q.next()) {
        const auto obj = decode(kind, q.value(0).toString(), q.value(1).toString(),
                                q.value(2).toLongLong(), q.value(3).toByteArray());
        if (!obj.isEmpty()) result.append(obj);
    }
    return result;
}
QList<QJsonObject> Store::earlier(const QString &peer, qint64 before, int limit) const {
    QList<QJsonObject> result;
    if (!isOpen() || !isId(peer) || before <= 0 || limit < 1 || limit > 41) return result;
    QSqlQuery q(m_db);
    q.prepare("SELECT id,ord,payload FROM records WHERE kind='message' AND peer=? AND ord<? ORDER BY ord DESC,id DESC LIMIT ?");
    q.addBindValue(peer);
    q.addBindValue(before);
    q.addBindValue(limit);
    if (!q.exec()) { m_error = storageError; return result; }
    while (q.next()) {
        const auto row = decode("message", q.value(0).toString(), peer, q.value(1).toLongLong(), q.value(2).toByteArray());
        if (!row.isEmpty()) result.append(row);
    }
    return result;
}
qint64 Store::bytes(const QString &kind) const {
    if (!isOpen()) return 0;
    QSqlQuery q(m_db);
    q.prepare("SELECT coalesce(sum(length(payload)),0) FROM records WHERE kind=?");
    q.addBindValue(kind);
    if (!q.exec() || !q.next()) { m_error = storageError; return 0; }
    return q.value(0).toLongLong();
}
} // namespace PaDesk
