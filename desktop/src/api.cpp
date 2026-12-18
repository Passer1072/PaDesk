#include "api.h"
#include "crypto.h"
#ifdef PADESK_HAS_RTC
#include "rtcbridge.h"
#endif
#include <QJsonDocument>
#include <QNetworkReply>
#include <QNetworkProxy>
#include <QNetworkInterface>
#include <QRegularExpression>
#include <QSslConfiguration>
#include <QSslError>
#include <QTimer>
#include <memory>
#include <algorithm>

namespace PaDesk {
namespace {
QUrl configured(const char *setting) {
    QUrl url(QString::fromLatin1(setting), QUrl::StrictMode);
    if (url.scheme() != "https" || !url.isValid() || url.host().isEmpty()) return {};
    if (url.port() == 443) url.setPort(-1);
    return url;
}
const QUrl publicServer = configured(PADESK_PUBLIC_URL);
const QUrl lanServer = configured(PADESK_LAN_URL);
const QUrl wifiServer = configured(PADESK_WIFI_URL);
// Custom HTTPS origins use the same encrypted RTC archive path as the
// public preset. They never inherit trusted LAN, SSH or bootstrap privileges.
bool rtcArchive(const QUrl &origin) {
    return origin.scheme() == "https" && !Api::isLan(origin);
}
const QByteArray lanPin = QByteArray::fromHex(PADESK_LAN_CERT_SHA256);
constexpr qsizetype maxChunk = 4194304 + 40;
constexpr qsizetype maxJson = 32 * 1024 * 1024;
bool pinned(QNetworkReply *reply) {
    const auto leaf = reply->sslConfiguration().peerCertificate();
    return !leaf.isNull() && lanPin.size() == 32 && leaf.digest(QCryptographicHash::Sha256) == lanPin;
}
QString errorMessage(const Response &response, bool tunnelOffline) {
    const int status = response.status;
    const auto &object = response.json;
    if (tunnelOffline) return QStringLiteral("公网隧道已断开（Cloudflare 1033），请检查服务器网络和隧道。");
    if (status == 525 || status == 526)
        return QStringLiteral("网关与核心的安全连接失败（HTTP %1），请检查服务器证书。").arg(status);
    if (response.gatewayUnavailable() && object.isEmpty())
        return QStringLiteral("网关暂时无法连接核心（HTTP %1），请稍后重试。").arg(status);
    const QString code = object["error"].toString();
    if (code.contains("quota")) return QStringLiteral("核心存储配额不足，请先清理文件。");
    if (code.contains("revoked")) return QStringLiteral("这台设备的授权已被撤销。");
    if (code.contains("pending")) return QStringLiteral("请先在已授权设备批准本机。");
    if (code.contains("invite") || code.contains("code")) return QStringLiteral("邀请无效或已过期。");
    switch (status) {
    case 400: case 422: return QStringLiteral("请求无效，请核对填写内容或客户端版本。");
    case 401: return QStringLiteral("登录信息无效或会话已过期。");
    case 403: return QStringLiteral("当前设备无权进行此操作。");
    case 404: return QStringLiteral("记录不存在，或已被删除。");
    case 409: return QStringLiteral("记录冲突，请刷新后重试。");
    case 413: return QStringLiteral("内容超过服务器允许的大小。");
    case 429: return QStringLiteral("请求过于频繁，请稍后重试。");
    case 503:
        if (code.contains("upgrad")) return QStringLiteral("核心正在升级，请稍后重试。");
        return QStringLiteral("核心服务暂时不可用（HTTP 503），请稍后重试。");
    case 507: return QStringLiteral("核心存储空间不足。");
    default: return status >= 500 ? QStringLiteral("核心服务暂时不可用（HTTP %1）。").arg(status)
                                 : QStringLiteral("无法连接核心，请检查网络或证书。");
    }
}
} // namespace

Api::Api(QObject *parent) : QObject(parent) {
    m_net.setRedirectPolicy(QNetworkRequest::ManualRedirectPolicy);
    m_lan.setRedirectPolicy(QNetworkRequest::ManualRedirectPolicy);
    m_lan.setProxy(QNetworkProxy::NoProxy);
#ifdef PADESK_HAS_RTC
    new RtcBridge(this);
#endif
}
Api::~Api() { reset(); }
bool Api::pinConfigured() { return lanPin.size() == 32; }
bool Api::isLan(const QUrl &origin) {
    return !origin.isEmpty() && (origin == lanServer || origin == wifiServer);
}
bool Api::isPreset(const QUrl &origin) {
    return !publicServer.isEmpty() && (origin == publicServer || (isLan(origin) && pinConfigured()));
}
QString Api::defaultServer() {
    if (!publicServer.isEmpty() && pinConfigured() && !lanServer.isEmpty()) return lanServer.toString();
    return publicServer.toString();
}
QVariantList Api::presets() {
    QVariantList items;
    const auto add = [&](const QUrl &url, const QString &name, const QString &icon) {
        if (isPreset(url))
            items.append(QVariantMap{{"address",url.toString()},{"title",name},{"icon",icon}});
    };
    add(publicServer, QStringLiteral("公网"), "globe");
    add(lanServer, QStringLiteral("网线直连"), "link");
    add(wifiServer, QStringLiteral("家庭 Wi-Fi"), "bars");
    return items;
}
QString Api::normalizedServer(const QString &input) {
    QUrl url(input.trimmed(), QUrl::StrictMode);
    if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty() || input.contains('@') ||
        url.hasFragment() || url.hasQuery() || (!url.path().isEmpty() && url.path() != "/") ||
        url.port() == 0) return {};
    const bool local = url.host() == "127.0.0.1" || url.host() == "::1";
    if (url.scheme() != "https" && !(local && url.scheme() == "http")) return {};
    if (url.host().endsWith('.')) {
        url.setHost(url.host().chopped(1));
        if (!url.isValid() || url.host().isEmpty() || url.host().endsWith('.')) return {};
    }
    if (url.port() == (url.scheme() == "https" ? 443 : 80)) url.setPort(-1);
    url.setPath({});
    if ((url.host() == publicServer.host() && url != publicServer) ||
        ((url.host() == lanServer.host() || url.host() == wifiServer.host()) && !isLan(url))) return {};
    return url.toString(QUrl::FullyEncoded);
}
QString Api::profileScope(const QString &input) {
    const auto origin = normalizedServer(input);
    if (isLan(QUrl(origin))) return pinConfigured() ? publicServer.toString() : QString{};
    return origin;
}
void Api::setServer(const QString &origin) {
    reset();
    m_origin = QUrl(normalizedServer(origin));
}
void Api::setToken(const QByteArray &token) { wipe(m_token); m_token = token; }
void Api::reset() {
    ++m_generation;
    wipe(m_token);
    m_archiveAllowed = false;
    m_fastArchive.clear();
    m_lastProbe.invalidate();
    ++m_routeGeneration;
    emit sessionReset();
    for (auto *manager : {&m_net, &m_lan}) {
        for (auto *r : manager->findChildren<QNetworkReply *>())
            if (r->isRunning() && !r->property("signout").toBool()) r->abort();
        manager->clearAccessCache();
    }
}
void Api::logout() {
    if (!m_token.isEmpty()) post("/auth/logout", {}, [](Response) {});
    reset();
}
void Api::probeHealth(Callback done) {
    request(m_origin, "GET", "/health", {}, {}, false, std::move(done), 6000);
}
void Api::get(const QString &path, Callback done) {
    request(m_origin, "GET", path, {}, {}, false, std::move(done));
}
void Api::post(const QString &path, const QJsonObject &body, Callback done) {
    request(m_origin, "POST", path, compact(body), {}, false, std::move(done));
}
void Api::remove(const QString &path, Callback done) {
    request(m_origin, "DELETE", path, {}, {}, false, std::move(done));
}
void Api::setChunkHandler(ChunkHandler handler) { m_bridge = std::move(handler); }
void Api::probeArchive() {
    if (!m_archiveAllowed || publicServer.isEmpty() || m_origin != publicServer || !pinConfigured() || m_token.isEmpty() ||
        (m_lastProbe.isValid() && m_lastProbe.elapsed() < 10000)) return;
    const auto addresses = QNetworkInterface::allAddresses();
    const auto current = ++m_routeGeneration;
    m_lastProbe.start();
    bool retained = false;
    for (const auto &candidate : {lanServer, wifiServer}) {
        if (candidate.isEmpty()) continue;
        const auto target = QHostAddress(candidate.host());
        const bool matching = std::any_of(addresses.cbegin(), addresses.cend(), [target](const auto &addr) {
            return addr.protocol() == QAbstractSocket::IPv4Protocol && addr.isInSubnet(target,24);
        });
        if (!matching) continue;
        if (candidate == m_fastArchive) retained = true;
        // Anonymous, pinned TLS probes only; never disclose authentication to
        // a same-numbered subnet at a hotel or on another residential router.
        request(candidate, "GET", "/health", {}, {}, false, [this,current,candidate](Response r) {
            if (current != m_routeGeneration) return;
            if (!r.ok() || !r.json["ok"].toBool() || r.json["version"].toInt() != 1) {
                if (candidate == m_fastArchive) m_fastArchive.clear();
                return;
            }
            if (m_fastArchive.isEmpty() || candidate == lanServer) m_fastArchive = candidate;
        }, 1800);
    }
    if (!retained) m_fastArchive.clear();
}
void Api::fetchChunk(const QByteArray &method, const QString &path, const QByteArray &body,
                     const QByteArray &sha, Callback done) {
    static const QRegularExpression route(QStringLiteral("\\A/transfers/([0-9a-f-]{36})/chunks/[0-9]{1,10}\\z"));
    if (!isId(route.match(path).captured(1)) || (method != "GET" && method != "PUT") ||
        (method == "PUT" && (body.size() > maxChunk || body.size() < 40 || sha.size() != 64))) {
        done({400, {}, {}, QStringLiteral("文件块参数无效。"), {}});
        return;
    }
    QUrl origin = m_origin;
    if (rtcArchive(origin)) {
        if (!m_archiveAllowed || m_token.isEmpty()) {
            done({403, {}, {}, QStringLiteral("请在已批准的设备上登录后重试。"), {}});
            return;
        }
        if (!m_fastArchive.isEmpty() && m_lastProbe.isValid() && m_lastProbe.elapsed() < 45000) {
            const auto local = m_fastArchive;
            request(local,method,path,body,sha,true,[this,local,done=std::move(done)](Response r) mutable {
                // Never replay an ambiguous PUT. The job reconciles its
                // authoritative received bitmap before selecting a new route.
                if (r.status == 0 && local == m_fastArchive) m_fastArchive.clear();
                done(std::move(r));
            });
            return;
        }
        const quint64 generation = m_generation;
        auto fallback = [this, generation, method, path, body, sha, done = std::move(done)](Response answer) mutable {
            if (generation != m_generation) return;
            if (!answer.noRtcRoute) {
                const bool expired = answer.status == 401;
                done(std::move(answer));
                if (expired && generation == m_generation) emit sessionExpired();
                return;
            }
            // A verified LAN route may have appeared during ICE setup.
            if (!m_fastArchive.isEmpty() && m_lastProbe.isValid() && m_lastProbe.elapsed() < 45000)
                return request(m_fastArchive,method,path,body,sha,true,std::move(done));
            done(std::move(answer));
        };
        if (m_bridge) {
            m_bridge(method, path, body, sha, std::move(fallback));
        } else {
            Response unavailable;
            unavailable.status = 403;
            unavailable.noRtcRoute = true;
            unavailable.error = QStringLiteral("直连不可用，已保留进度。请检查网络和 WebRTC 支持后重试。");
            fallback(std::move(unavailable));
        }
        return;
    }
    request(origin, method, path, body, sha, true, std::move(done));
}
void Api::fallbackFile(const QString &id, qint64 size, const QByteArray &body,
                       const QByteArray &sha, Callback done) {
    const bool put = !body.isEmpty();
    if (!m_archiveAllowed || m_token.isEmpty() || !isId(id) || size <= 0 || size > 2000000 ||
        (put ? body.size() != size + 40 || sha != sha256(body).toHex() : !sha.isEmpty())) {
        done({400, {}, {}, QStringLiteral("备用通道请求无效。"), {}});
        return;
    }
    request(m_origin, put ? "PUT" : "GET", "/transfers/" + id + "/fallback", body, sha, true,
            [size, put, done=std::move(done)](Response r) {
        if (r.ok() && (put ? !r.json["ok"].toBool() : r.data.size() != size + 40 ||
                       r.sha.size() != 64 || r.sha != sha256(r.data).toHex()))
            r.error = QStringLiteral("备用通道响应校验失败。");
        done(std::move(r));
    });
}
void Api::request(const QUrl &origin, const QByteArray &method, const QString &path,
                  const QByteArray &body, const QByteArray &sha, bool binary, Callback done, int probeTimeoutMs) {
    const bool probe = probeTimeoutMs > 0;
    static const QRegularExpression smallRoute(QStringLiteral("\\A/transfers/([0-9a-f-]{36})/fallback\\z"));
    const bool small = binary && isId(smallRoute.match(path).captured(1)) &&
        ((method == "PUT" && body.size() > 40 && body.size() <= 2000040 && sha.size() == 64) ||
         (method == "GET" && body.isEmpty() && sha.isEmpty()));
    if (origin.isEmpty() || !path.startsWith('/') || path.contains("..") || path.startsWith("//") ||
        (isLan(origin) && !pinConfigured()) || (!small && path.contains("/fallback")) ||
        (rtcArchive(origin) && ((binary && !small) || path.contains("/chunks/")))) {
        done({403, {}, {}, QStringLiteral("入口地址或内网证书指纹未配置。"), {}});
        return;
    }
    const QUrl target(origin.toString() + "/v1" + path, QUrl::StrictMode);
    if (!target.isValid() || target.host() != origin.host() || target.port() != origin.port()) {
        done({400, {}, {}, QStringLiteral("核心请求地址无效。"), {}});
        return;
    }
    QNetworkRequest req(target);
    req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    req.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
    req.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    req.setTransferTimeout(probe ? probeTimeoutMs : binary ? 90000 : 25000);
    req.setRawHeader("Accept", binary ? "application/octet-stream, application/json" : "application/json");
    req.setRawHeader("Cache-Control", "no-store");
    if (!probe && !m_token.isEmpty()) req.setRawHeader("Authorization", "Bearer " + m_token);
    if (!body.isEmpty())
        req.setHeader(QNetworkRequest::ContentTypeHeader, binary ? "application/octet-stream" : "application/json");
    if (!sha.isEmpty()) req.setRawHeader("X-Chunk-SHA256", sha);
    auto &manager = isLan(origin) ? m_lan : m_net;
    QNetworkReply *reply = method == "GET" ? manager.get(req)
        : method == "POST" ? manager.post(req, body)
        : method == "PUT" ? manager.put(req, body) : manager.deleteResource(req);
    if (probe) QTimer::singleShot(probeTimeoutMs,reply,[reply] { if (reply->isRunning()) reply->abort(); });
    const quint64 generation = m_generation;
    const bool authorized = !probe && !m_token.isEmpty();
    if (path == "/auth/logout") reply->setProperty("signout", true);
    if (isLan(origin)) {
        // Qt emits encrypted before sending HTTP bytes on a new connection.
        connect(reply, &QNetworkReply::encrypted, reply, [reply] {
            if (!pinned(reply)) {
                reply->setProperty("pinError", true);
                reply->abort();
            }
        });
        connect(reply, &QNetworkReply::sslErrors, reply, [reply](const QList<QSslError> &errors) {
            if (!pinned(reply)) return;
            for (const auto &e : errors) {
                if (e.error() != QSslError::SelfSignedCertificate &&
                    e.error() != QSslError::SelfSignedCertificateInChain &&
                    e.error() != QSslError::UnableToGetLocalIssuerCertificate &&
                    e.error() != QSslError::UnableToVerifyFirstCertificate &&
                    e.error() != QSslError::CertificateUntrusted) return;
            }
            reply->ignoreSslErrors(errors);
        });
    }
    const qsizetype limit = probe ? 1024 : small ? 2000040 : binary ? maxChunk : maxJson;
    reply->setReadBufferSize(512 * 1024);
    auto buffer = std::make_shared<QByteArray>();
    connect(reply, &QNetworkReply::readyRead, reply, [reply, buffer, limit] {
        if (reply->bytesAvailable() > limit - buffer->size()) {
            reply->setProperty("oversize", true);
            reply->abort();
            return;
        }
        buffer->append(reply->readAll());
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, buffer, done = std::move(done), authorized,
                                                    generation, limit, binary, method, probe]() mutable {
        reply->deleteLater();
        if (generation != m_generation) return;
        Response answer;
        answer.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply->property("pinError").toBool()) {
            answer.error = QStringLiteral("内网核心证书指纹不匹配。");
        } else if (reply->property("oversize").toBool() || reply->bytesAvailable() > limit - buffer->size()) {
            answer.status = 413;
            answer.error = QStringLiteral("核心响应过大，已安全终止。");
        } else {
            if (reply->isReadable()) buffer->append(reply->readAll());
            if (binary && method == "GET" && answer.ok()) {
                answer.data = std::move(*buffer);
                answer.sha = reply->rawHeader("X-Chunk-SHA256").trimmed().toLower();
            } else {
                const auto doc = QJsonDocument::fromJson(*buffer);
                answer.json = doc.object();
                if (answer.ok() && !doc.isObject() && !binary)
                    answer.error = QStringLiteral("核心返回了无效数据。");
            }
            if ((!answer.ok() || reply->error() != QNetworkReply::NoError) && answer.error.isEmpty()) {
                // Never echo HTML, raw upstream text or request IDs into the login page.
                const bool tunnelOffline = answer.status == 530 && !reply->rawHeader("CF-Ray").isEmpty()
                    && buffer->size() <= 96 && buffer->trimmed() == "error code: 1033";
                answer.error = errorMessage(answer, tunnelOffline);
            }
        }
        if (!probe) emit connectivityChanged(answer.status > 0 && !answer.gatewayUnavailable());
        const bool expired = authorized && answer.status == 401;
        done(std::move(answer));
        if (expired && generation == m_generation) emit sessionExpired();
    });
}
} // namespace PaDesk
