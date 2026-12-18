#include "desk.h"
#include <QJsonArray>
#include <QSet>
#include <utility>

namespace PaDesk {
namespace {
const auto invalidDashboard = QStringLiteral("未能核对成员容量，请刷新或检查 PaCore 版本。");
const auto staleDashboard = QStringLiteral("容量已变化，请刷新后重新确认。");
constexpr qint64 maximumCapacity = qint64(1) << 50;
}

void Desk::quotaManagerFail(const QString &reason) {
    m_quotaManagerBusy = false;
    m_quotaManagerError = reason;
    emit quotaManagerChanged();
}

void Desk::loadQuotaMembers() {
    if (!m_authenticated || !m_owner || m_quotaManagerBusy) return;
    m_quotaManagerBusy = true;
    m_quotaManagerError.clear();
    emit quotaManagerChanged();
    m_api.get("/admin/users", [this, epoch = m_epoch](Response r) {
        if (epoch != m_epoch || !m_authenticated || !m_owner) return;
        if (!r.ok()) return quotaManagerFail(r.error);
        const auto cap = r.json["capacity_bytes"].toInteger(-1);
        const auto unassigned = r.json["unassigned_bytes"].toInteger(-1);
        const auto members = r.json["users"].toArray();
        if (cap < 1 || cap > maximumCapacity || unassigned < 0 || unassigned > cap || members.isEmpty())
            return quotaManagerFail(invalidDashboard);
        qint64 total = unassigned;
        QSet<QString> ids;
        QVariantList checked;
        for (const auto &v : members) {
            const auto obj = v.toObject();
            const auto id = obj["id"].toString();
            const auto name = obj["username"].toString();
            const auto role = obj["role"].toString();
            const auto bytes = obj["quota_bytes"].toInteger(-1);
            const auto used = obj["used_bytes"].toInteger(-1);
            const auto held = obj["reserved_bytes"].toInteger(-1);
            const auto normal = obj["default_bytes"].toInteger(-1);
            if (!isId(id) || ids.contains(id) || name.isEmpty() || name.size() > 32 ||
                (id == m_accountId ? role != "owner" : role != "member") ||
                !obj["custom_quota"].isBool() || normal < 0 || normal > cap ||
                bytes < 0 || bytes > cap - total || used < 0 || used > bytes ||
                held < 0 || held > bytes - used) return quotaManagerFail(invalidDashboard);
            total += bytes;
            ids.insert(id);
            checked.append(obj.toVariantMap());
        }
        if (!ids.contains(m_accountId) || total != cap) return quotaManagerFail(invalidDashboard);
        m_quotaCapacity = cap;
        m_quotaUnassigned = unassigned;
        m_quotaMembers = std::move(checked);
        m_quotaManagerBusy = false;
        emit quotaManagerChanged();
    });
}

void Desk::setMemberQuota(const QString &id, qint64 bytes, qint64 expected, bool reset) {
    if (!m_authenticated || !m_owner || m_quotaManagerBusy) return;
    QVariantMap row;
    for (const auto &v : std::as_const(m_quotaMembers)) {
        const auto item = v.toMap();
        if (item.value("id").toString() == id) { row = item; break; }
    }
    if (!isId(id) || row.isEmpty() || row.value("quota_bytes").toLongLong() != expected ||
        (reset && row.value("default_bytes").toLongLong() != bytes))
        return quotaManagerFail(staleDashboard);
    const auto minimum = row.value("used_bytes").toLongLong() + row.value("reserved_bytes").toLongLong();
    if (bytes < minimum) return quotaManagerFail(QStringLiteral("配额不能低于已用和预留的总量。"));
    if (bytes > expected + m_quotaUnassigned)
        return quotaManagerFail(QStringLiteral("剩余可分配容量不足。"));
    m_quotaManagerBusy = true;
    m_quotaManagerError.clear();
    emit quotaManagerChanged();
    m_api.post("/admin/users/" + id + "/quota",
               {{"quota_bytes", bytes}, {"expected_quota_bytes", expected}, {"reset", reset}},
               [this, id, epoch = m_epoch](Response r) {
        if (epoch != m_epoch || !m_authenticated || !m_owner) return;
        if (!r.ok() || !r.json["ok"].toBool()) {
            if (r.status == 409) return quotaManagerFail(staleDashboard);
            return quotaManagerFail(r.ok() || !r.status ? QStringLiteral("未确认保存结果，请刷新核对。") : r.error);
        }
        m_quotaManagerBusy = false;
        // Never publish a new remaining balance based on stale local rows.
        // Read the server's transaction result before allowing another edit.
        m_quotaMembers.clear();
        m_quotaCapacity = m_quotaUnassigned = 0;
        loadQuotaMembers();
        emit memberQuotaSaved(id);
        if (id == m_accountId) refreshLibrary();
    });
}
} // namespace PaDesk
