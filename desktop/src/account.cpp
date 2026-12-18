#include "desk.h"
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#ifdef PADESK_HAS_ACCOUNT
#include <padesk_account.h>
#endif

namespace PaDesk {
namespace {
struct Exchange {
    QByteArray secret, replacement, state, key;
    ~Exchange() { wipe(secret); wipe(replacement); wipe(state); wipe(key); }
};
Response rejected(const QString &reason = QStringLiteral("账号、密码或核心身份验证失败，请检查后重试。")) {
    Response result; result.error = reason;
    return result;
}
#ifdef PADESK_HAS_ACCOUNT
QJsonObject run(QJsonObject input, Exchange &exchange) {
    input["password"] = QString::fromUtf8(exchange.secret);
    if (!exchange.replacement.isEmpty()) input["new_password"] = QString::fromUtf8(exchange.replacement);
    const bool begin = input["op"] == "begin";
    if (!begin) input["state"] = QString::fromLatin1(exchange.state);
    auto payload = compact(input);
    input = {};
    QByteArray output(16384, Qt::Uninitialized);
    const auto len = padesk_account_run(reinterpret_cast<const uint8_t *>(payload.constData()),size_t(payload.size()),
                                        reinterpret_cast<uint8_t *>(output.data()),size_t(output.size()));
    wipe(payload);
    if (len <= 0 || len > output.size()) { wipe(output); return {}; }
    const auto result = QJsonDocument::fromJson(QByteArray::fromRawData(output.constData(),len)).object();
    wipe(output);
    if (begin) {
        exchange.state = result["state"].toString().toLatin1();
        if (exchange.state.isEmpty()) return {};
        return result["request"].toObject();
    }
    wipe(exchange.secret); wipe(exchange.replacement); wipe(exchange.state);
    exchange.key = unbase64(result["key"].toString());
    if (exchange.key.size() != 32) return {};
    return result["proof"].toObject();
}
#endif
}

void Desk::opaque(QJsonObject auth, const QString &password, const QString &replacement,
                  const QString &mode, Api::Callback done) {
#ifndef PADESK_HAS_ACCOUNT
    Q_UNUSED(auth); Q_UNUSED(password); Q_UNUSED(replacement); Q_UNUSED(mode);
    done(rejected(QStringLiteral("此版本缺少安全登录模块，请更新 PaDesk。")));
#else
    auto exchange = std::make_shared<Exchange>();
    exchange->secret = password.toUtf8();
    exchange->replacement = replacement.toUtf8();
    auth["mode"] = mode;
    auto begin = [this,auth,mode,exchange,done](Response options) mutable {
        QJsonObject input{{"op","begin"},{"mode",mode}};
        if (mode == "login") {
            if (!options.ok()) return done(options);
            const auto salt = options.json.value("legacy_salt");
            if (!salt.isNull() && (!salt.isString() || unbase64(salt.toString()).size() != 16)) return done(rejected());
            input["legacy_salt"] = salt;
        }
        worker([input,exchange] { return run(input,*exchange); },
               [this,auth,exchange,mode,done](const QJsonObject &request) mutable {
            if (request.isEmpty()) return done(rejected());
            auth["request"] = request;
            m_api.post("/auth/opaque/start",auth,[this,exchange,mode,done](Response start) {
                if (!start.ok()) return done(start);
                const auto id = start.json["id"].toString();
                const auto reply = start.json["reply"].toObject();
                if (!isId(id) || reply.isEmpty()) return done(rejected());
                worker([reply,exchange] { return run({{"op","finish"},{"reply",reply}},*exchange); },
                       [this,exchange,mode,done,id](const QJsonObject &proof) {
                    if (proof.isEmpty()) return done(rejected());
                    QJsonObject envelope{{"id",id},{"proof",proof}};
                    if (mode == "change") {
                        const auto recovery = makeRecovery(exchange->key);
                        if (recovery.isEmpty()) return done(rejected(QStringLiteral("请先解锁当前账号的云盘。")));
                        envelope["recovery"] = recovery;
                    }
                    m_api.post("/auth/opaque/finish",envelope,[this,exchange,mode,done](Response reply) {
                        if (reply.ok() && (mode != "change" || reply.json["ok"].toBool())) {
                            wipe(m_recoveryKey);
                            m_recoveryKey = std::move(exchange->key);
                        }
                        done(reply);
                    });
                });
            });
        });
    };
    if (mode == "login") return m_api.post("/auth/opaque/options",{{"username",m_loginName}},begin);
    begin({});
#endif
}
QJsonObject Desk::makeRecovery(const QByteArray &wrapping) const {
    if (!m_authenticated || !m_driveReady || wrapping.size() != 32 || m_epochKeys.value(m_initialKeyId).size() != 32)
        return {};
    const auto box = encrypt(m_epochKeys.value(m_initialKeyId),
                             ("padesk/recovery/v1:" + m_accountId + ":" + m_initialKeyId).toUtf8(), wrapping);
    if (!box) return {};
    return {{"key_id",m_initialKeyId},{"body",QString::fromLatin1(box.value.toBase64())}};
}
void Desk::changePassword(const QString &password, const QString &replacement) {
    if (m_busy || !m_authenticated || !m_opaque || !m_driveReady || m_recoveryPosting) return;
    if (password.isEmpty() || password == replacement || replacement.toUcs4().size() < 12 ||
        replacement.toUtf8().size() > 1024) return fail(QStringLiteral("请填写原密码及不同的新密码，至少 12 个字符，最多 1024 字节。"));
    clearError();
    changeBusy(true);
    const auto path = QDir(m_profilePath).filePath("device.bin");
    const auto key = m_identity.publicKey;
    worker([path,key,current=password.toUtf8(),next=replacement.toUtf8()]() mutable {
        auto original = unlockProfile(path,current);
        wipe(current);
        if (!original || original.value.identity.publicKey != key) {
            wipe(next); return Result<Profile>::fail(QStringLiteral("原密码无法解锁本机密钥。"));
        }
        auto result = unlockProfile(path,next,&original.value.identity);
        wipe(next);
        return result;
    },[this,path,password,replacement](Result<Profile> prepared) {
        if (!prepared) { changeBusy(false); return fail(prepared.error); }
        const auto pub = QString::fromLatin1(m_identity.publicKey.toBase64());
        m_api.post("/auth/challenge",{{"public_key",pub}},
                   [this,path,pub,password,replacement,wrapped=prepared.value.wrapped](Response r) {
            const auto challenge = r.json["id"].toString();
            auto proof = m_identity.prove(unbase64(r.json["box"].toString()));
            if (!r.ok() || !proof || !isId(challenge) || r.json["opaque"].toInt()!=1) {
                changeBusy(false); return fail(r.ok() ? QStringLiteral("核心未能确认安全登录方式。") : r.error);
            }
#ifdef Q_OS_WIN
            const auto platform = QStringLiteral("windows");
#else
            const auto platform = QStringLiteral("linux");
#endif
            QJsonObject auth{{"username",m_loginName},{"name",m_deviceName},{"platform",platform},
                {"public_key",pub},{"challenge_id",challenge},{"proof",QString::fromLatin1(proof.value.toBase64())}};
            wipe(proof.value);
            opaque(auth,password,replacement,"change",[this,path,wrapped](Response result) {
                changeBusy(false);
                if (!result.ok() || !result.json["ok"].toBool()) return fail(result.ok() ?
                    QStringLiteral("改密未确认，原本机密钥已保留。") : result.error);
                const auto error = saveProfile(path,wrapped,true);
                forgetLogin(); emit loginOptionsChanged();
                if (!error.isEmpty()) return fail(QStringLiteral("已改密，但本机密钥更新失败。下次请用新密码登录，再输入本机旧密码解锁。"));
                emit passwordChanged();
                emit notice(QStringLiteral("密码已更新，其他设备需重新登录。"));
            });
        });
    });
}
void Desk::refreshRecovery() {
    if (!m_opaque) return;
    if (m_pendingApproval) {
        m_api.get("/auth/recovery",[this](Response r) {
            if (!m_pendingApproval || !r.ok()) return;
            m_recoveryState = r.json["enabled"]==false ? "disabled" : r.json["request"].toObject()["status"].toString("none");
            emit recoveryChanged();
        });
    } else if (m_authenticated && m_owner) {
        m_api.get("/admin/recovery",[this](Response r) {
            if (!r.ok()) return fail(r.error);
            m_recoveries.clear();
            for (const auto &val : r.json["requests"].toArray()) {
                const auto row = val.toObject();
                const auto pk = unbase64(row["public_key"].toString());
                if (pk.size() != 32 || !isId(row["id"].toString()) || row["status"] != "pending") continue;
                m_recoveries.append(QVariantMap{{"id",row["id"].toString()},{"username",row["username"].toString()},
                    {"name",row["name"].toString()},{"fingerprint",PaDesk::fingerprint(pk)},
                    {"expires",row["expires_at"].toInteger()}});
            }
            emit recoveryChanged();
        });
    }
}
void Desk::requestRecovery(const QString &code) {
    if (!m_opaque || !m_pendingApproval || m_busy || (!code.isEmpty() && !m_owner)) return;
    QJsonObject body;
    if (!code.trimmed().isEmpty()) body["code"] = code.trimmed();
    clearError(); changeBusy(true);
    m_api.post("/auth/recovery",body,[this](Response r) {
        changeBusy(false);
        if (!r.ok()) return fail(r.status==409 ? QStringLiteral("尚未建立恢复密钥，或申请状态已变化。请先用原设备登录。") : r.error);
        if (r.json["status"] == "approved") {
            logout();
            return fail(QStringLiteral("已批准，请在 10 分钟内用原密码在本设备重新登录。"));
        }
        m_recoveryState = "pending"; emit recoveryChanged();
    });
}
void Desk::decideRecovery(const QString &id, bool approve) {
    if (!m_authenticated || !m_owner || m_busy || !isId(id)) return;
    for (const auto &item : std::as_const(m_recoveries)) {
        if (item.toMap()["id"].toString()!=id) continue;
        changeBusy(true); clearError();
        return m_api.post("/admin/recovery/"+id,{{"approve",approve}},[this](Response r) {
            changeBusy(false);
            if (!r.ok()) return fail(r.error);
            refreshRecovery();
            emit notice(QStringLiteral("已处理恢复申请"));
        });
    }
}
void Desk::createRecoveryCode() {
    if (!m_authenticated || !m_owner || !m_opaque || m_busy || !m_driveReady) return;
    clearError(); changeBusy(true);
    m_api.post("/admin/recovery/code",{},[this](Response r) {
        changeBusy(false);
        if (!r.ok() || r.json["code"].toString().isEmpty()) return fail(r.ok() ? QStringLiteral("未收到恢复码。") : r.error);
        emit emergencyCode(r.json["code"].toString());
    });
}
} // namespace PaDesk
