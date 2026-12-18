#pragma once
#include "crypto.h"
#include <QSqlDatabase>

namespace PaDesk {
// The SQLite index stores only opaque device/message IDs and numeric ordering.
// Every payload, including local paths and transfer keys, is authenticated locally.
class Store final {
public:
    Store() = default;
    ~Store();
    Store(const Store &) = delete;
    Store &operator=(const Store &) = delete;
    QString open(const QString &directory, const QByteArray &key);
    void close();
    bool isOpen() const { return m_db.isOpen(); }
    bool put(const QString &kind, const QString &id, const QJsonObject &value,
             const QString &peer = {}, qint64 order = 0);
    bool erase(const QString &kind, const QString &id);
    QJsonObject get(const QString &kind, const QString &id) const;
    QList<QJsonObject> list(const QString &kind, const QString &peer = {}, int limit = 500,
                            int offset = 0) const;
    QList<QJsonObject> earlier(const QString &peer, qint64 before, int limit = 41) const;
    qint64 bytes(const QString &kind) const;
    bool begin() { return m_db.transaction(); }
    bool commit() { return m_db.commit(); }
    void rollback() { m_db.rollback(); }
    QString lastError() const { return m_error; }
private:
    QJsonObject decode(const QString &kind, const QString &id,
                       const QString &peer, qint64 order, const QByteArray &bytes) const;
    QSqlDatabase m_db;
    QByteArray m_key;
    mutable QString m_error;
};
} // namespace PaDesk
