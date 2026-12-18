// Operator-only benchmark. No configurable URLs, proxies or stored credentials.
// It will register a disposable account only after validating both the pinned
// leaf certificate and the response marker on the dedicated lab-only port.
#include "lab.h"
#include "crypto.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonArray>
#include <QNetworkInterface>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QSslConfiguration>
#include <QSslError>
#include <QTimer>
#include <rtc/global.hpp>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace PaDesk::Lab {
namespace {
const QByteArray pin = QByteArray(PADESK_LAN_CERT_SHA256).toLower();
const QUrl endpoint("https://" PADESK_LAB_PEER_IPV4 ":17447/v1");

bool validSecret(const QByteArray &bytes) {
    return bytes.size() >= 32 && bytes.size() <= 128 &&
        std::all_of(bytes.begin(), bytes.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                   (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '=';
        });
}
bool pinned(QNetworkReply *reply) {
    const auto cert = reply->sslConfiguration().peerCertificate();
    return !cert.isNull() && cert.digest(QCryptographicHash::Sha256).toHex() == pin;
}

bool permitted(const QByteArray &method, const QString &path, bool rtcOnly) {
    if (method == "GET" && path == "/health") return true;
    if (method == "POST" && (path == "/auth/challenge" || path == "/auth/register" ||
        path == "/auth/logout" || path == "/transfers" || (rtcOnly && path == "/rtc/offer"))) return true;
    static const QRegularExpression transfer(
        QStringLiteral(R"(\A/transfers/([0-9a-f-]{36})/(commit|chunks/(?:[0-9]|10))\z)"));
    const auto match = transfer.match(path);
    if (!match.hasMatch() || !isId(match.captured(1))) return false;
    if (match.captured(2) == "commit") return method == "POST";
    return !rtcOnly && (method == "GET" || method == "PUT");
}

QJsonObject readJson(const QByteArray &raw) {
    auto doc = QJsonDocument::fromJson(raw);
    require(doc.isObject(),"response-format");
    return doc.object();
}
qint64 ms(qint64 ns) { return (ns + 500000) / 1000000; }
double rate(qint64 ns) {
    return std::round(double(totalSize) * 1.e11 / (1048576.0 * double(qMax<qint64>(ns,1)))) / 100.0;
}
} // namespace

Http::Http(QByteArray tag) : m_tag(std::move(tag)) {
    require(validSecret(m_tag), "missing-lab-tag");
    m_net.setProxy(QNetworkProxy::NoProxy);
    m_net.setRedirectPolicy(QNetworkRequest::ManualRedirectPolicy);
}
Http::~Http() {
    wipe(m_token);
    wipe(m_tag);
}

Chunk Http::request(const QByteArray &method, const QString &path, const Chunk &packet) {
    require(permitted(method,path,m_rtcOnly) && (m_verified || path == "/health"),"route-policy");
    QUrl url(endpoint);
    url.setPath("/v1" + path);
    require(url.scheme() == "https" && url.host() == peerAddress && url.port() == 17447 &&
            !url.hasQuery() && !url.hasFragment() && url.userInfo().isEmpty(),"endpoint-policy");
    QNetworkRequest req(url);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
    req.setAttribute(QNetworkRequest::CookieLoadControlAttribute,QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CookieSaveControlAttribute,QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::AuthenticationReuseAttribute,QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CacheLoadControlAttribute,QNetworkRequest::AlwaysNetwork);
    req.setAttribute(QNetworkRequest::CacheSaveControlAttribute,false);
    req.setTransferTimeout(20000);
    req.setRawHeader("Cache-Control","no-store");
    req.setRawHeader("X-PaDesk-Lab",m_tag);
    req.setRawHeader("Accept-Encoding","identity");
    if (!m_token.isEmpty()) req.setRawHeader("Authorization","Bearer " + m_token);
    if (method == "POST") req.setHeader(QNetworkRequest::ContentTypeHeader,"application/json");
    if (method == "PUT") {
        req.setHeader(QNetworkRequest::ContentTypeHeader,"application/octet-stream");
        req.setRawHeader("X-Chunk-SHA256",packet.digest);
    }
    auto *reply = method == "GET" ? m_net.get(req) :
                  method == "PUT" ? m_net.put(req,packet.body) : m_net.post(req,packet.body);
    const auto limit = method == "GET" && path.contains("/chunks/") ? blockSize + 40 : 131072;
    Chunk result;
    result.body.reserve(limit);
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(&timeout,&QTimer::timeout,reply,&QNetworkReply::abort);
    QObject::connect(reply,&QNetworkReply::encrypted,reply,[reply] {
        if (!pinned(reply)) reply->abort();
    });
    QObject::connect(reply,&QNetworkReply::sslErrors,reply,[reply](const QList<QSslError> &errors) {
        if (!pinned(reply)) return;
        for (const auto &item : errors) {
            const auto code = item.error();
            if (code != QSslError::SelfSignedCertificate && code != QSslError::SelfSignedCertificateInChain &&
                code != QSslError::CertificateUntrusted && code != QSslError::UnableToGetLocalIssuerCertificate &&
                code != QSslError::UnableToVerifyFirstCertificate) return;
        }
        reply->ignoreSslErrors(errors);
    });
    reply->setReadBufferSize(512 * 1024);
    QObject::connect(reply,&QNetworkReply::readyRead,&loop,[reply,limit,&result] {
        if (reply->bytesAvailable() > limit - result.body.size()) { reply->abort(); return; }
        result.body.append(reply->readAll());
    });
    QObject::connect(reply,&QNetworkReply::finished,&loop,&QEventLoop::quit);
    timeout.start(30000);
    if (!reply->isFinished()) loop.exec();
    timeout.stop();
    reply->deleteLater();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    require(reply->url()==url && pinned(reply),"tls-pin",status);
    require(reply->rawHeader("X-PaDesk-Lab-Only").trimmed()=="1","lab-marker",status);
    require((status==200 || status==201) && reply->error()==QNetworkReply::NoError,"http",status);
    require(reply->bytesAvailable() <= limit - result.body.size(),"reply-size");
    if (reply->isReadable()) result.body.append(reply->readAll());
    result.digest = reply->rawHeader("X-Chunk-SHA256").trimmed().toLower();
    return result;
}
void Http::checkLab() {
    const auto health = readJson(request("GET","/health").body);
    require(health["ok"].toBool() && health["version"].toInt() == 1,"health");
    m_verified = true;
}
QJsonObject Http::post(const QString &path, const QJsonObject &payload) {
    return readJson(request("POST",path,{compact(payload),{}}).body);
}
QString Http::registerSynthetic(const QByteArray &code) {
    require(m_verified && validSecret(code) && m_token.isEmpty(),"bootstrap");
    const auto who = Identity::create();
    const auto pub = QString::fromLatin1(who.publicKey.toBase64());
    auto challenge = post("/auth/challenge",{{"public_key",pub}});
    auto proof = who.prove(unbase64(challenge["box"].toString()));
    require(bool(proof) && isId(challenge["id"].toString()),"challenge");
    auto account = post("/auth/register",{
        {"username","test_" + QString::fromLatin1(randomBytes(8).toHex())},
        {"password",QString::fromLatin1(randomBytes(32).toHex())},
        {"platform","windows"},{"name","Synthetic Lab"},{"code",QString::fromLatin1(code)},
        {"challenge_id",challenge["id"]},{"public_key",pub},
        {"proof",QString::fromLatin1(proof.value.toBase64())}});
    wipe(proof.value);
    auto device = account["device"].toObject();
    auto user = account["user"].toObject();
    m_token = account["token"].toString().toLatin1();
    require(device["status"]=="active" && device["public_key"]==pub && user["role"]=="owner" &&
            isId(device["id"].toString()) && m_token.size()==64 &&
            QByteArray::fromHex(m_token).toHex()==m_token,"registration");
    require(user["quota_bytes"].toInteger()>=2*totalSize,"lab-quota");
    return device["id"].toString();
}
void Http::put(const QString &path,const Chunk &packet) {
    require(readJson(request("PUT",path,packet).body)["ok"].toBool(),"https-put");
}
Chunk Http::get(const QString &path) { return request("GET",path); }
void Http::logout() {
    if (!m_token.isEmpty()) {
        post("/auth/logout",{});
        wipe(m_token);
    }
}

namespace {
QList<Chunk> seal(const QByteArray &source, const QString &id, const QByteArray &key) {
    QList<Chunk> chunks;
    for (qsizetype offset = 0; offset < source.size(); offset += blockSize) {
        const auto aad = id.toUtf8() + ":" + QByteArray::number(chunks.size());
        auto cipher = encrypt(source.mid(offset,blockSize),aad,key);
        require(bool(cipher),"encrypt");
        chunks.append({cipher.value,sha256(cipher.value).toHex()});
    }
    return chunks;
}
void verify(const Chunk &packet, const Chunk &original, const QByteArray &source, qsizetype i,
            const QString &id, const QByteArray &key) {
    require(packet.body.size()==original.body.size() && packet.digest==original.digest &&
            sha256(packet.body).toHex()==packet.digest,"ciphertext-hash");
    auto clear = decrypt(packet.body,id.toUtf8()+":"+QByteArray::number(i),key);
    require(bool(clear) && clear.value==source.mid(i*blockSize,blockSize),"plaintext-check");
}
QJsonObject measure(Http &http,const QString &device,const QByteArray &source,Rtc *rtc) {
    const auto tid = newId();
    auto key = randomBytes(32);
    auto transfer = http.post("/transfers",{{"id",tid},{"to",device},{"size",source.size()}});
    require(transfer["id"]==tid && transfer["state"]=="uploading" && transfer["chunks"].toInt()==11 &&
            transfer["chunk_size"].toInteger()==blockSize && transfer["received"].toArray().isEmpty(),"reserve");
    const auto path = "/transfers/"+tid;
    QElapsedTimer wall;
    wall.start();
    const auto chunks = seal(source,tid,key);
    const auto encryptNs = wall.nsecsElapsed();
    qint64 setupNs = 0;
    if (rtc) {
        wall.restart();
        rtc->connect(http);
        setupNs = wall.nsecsElapsed();
    }
    wall.restart();
    qint64 firstPutNs = 0, firstGetNs = 0, verifyNs = 0;
    for (qsizetype i = 0; i < chunks.size(); ++i) {
        const auto url = path + "/chunks/" + QString::number(i);
        if (rtc) rtc->put(url,chunks.at(i));
        else http.put(url,chunks.at(i));
        if (i == 0) firstPutNs = wall.nsecsElapsed();
    }
    const auto putNs = wall.nsecsElapsed();
    wall.restart();
    require(http.post(path+"/commit",{})["state"]=="committed","commit");
    const auto commitNs = wall.nsecsElapsed();
    wall.restart();
    for (qsizetype i = 0; i < chunks.size(); ++i) {
        const auto url = path + "/chunks/" + QString::number(i);
        const auto data = rtc ? rtc->get(url,chunks.at(i).body.size()) : http.get(url);
        const auto at = wall.nsecsElapsed();
        if (i == 0) firstGetNs = at;
        verify(data,chunks.at(i),source,i,tid,key);
        verifyNs += wall.nsecsElapsed() - at;
    }
    const auto getNs = wall.nsecsElapsed();
    wipe(key);
    QJsonObject stats{{"verified",true},{"payload_bytes",totalSize},{"chunks",chunks.size()},
        {"encrypt_ms",ms(encryptNs)},{"setup_ms",ms(setupNs)},{"first_put_ms",ms(firstPutNs)},
        {"first_get_ms",ms(firstGetNs)},{"put_ms",ms(putNs)},{"put_mib_s",rate(putNs)},
        {"commit_ms",ms(commitNs)},{"get_verify_ms",ms(getNs)},{"get_verify_mib_s",rate(getNs)},
        {"verify_ms",ms(verifyNs)},{"get_transport_mib_s",rate(getNs-verifyNs)}};
    if (rtc) stats.insert("sctp_rtt_ms",rtc->rttMs());
    return stats;
}
void output(const QJsonObject &record) {
    const auto text = compact(record);
    std::printf("%s\n",text.constData());
    std::fflush(stdout);
}
void selfTest() {
    require(!permitted("GET","/auth/me",false) && !permitted("GET","/transfers/../chunks/0",false) &&
            !permitted("GET","/transfers/"+newId()+"/chunks/0",true) &&
            permitted("GET","/transfers/"+newId()+"/chunks/10",false),"route-tests");
    auto source = randomBytes(int(totalSize));
    const auto key = randomBytes(32);
    const auto id = newId();
    const auto packets = seal(source,id,key);
    require(packets.size()==11 && packets.last().body.size()==175,"block-boundaries");
    for (qsizetype i = 0; i < packets.size(); ++i) verify(packets[i],packets[i],source,i,id,key);
    output({{"offlineSelfTest",true},{"payload_bytes",totalSize}});
}
} // namespace
} // namespace PaDesk::Lab

int main(int argc,char **argv) {
    using namespace PaDesk;
    using namespace PaDesk::Lab;
    qInstallMessageHandler([](QtMsgType,const QMessageLogContext &,const QString &) {});
    QCoreApplication app(argc,argv);
    try {
        require(initCrypto(),"crypto");
        if (argc==2 && QByteArray(argv[1])=="--self-test") {
            selfTest();
            return 0;
        }
        require(argc==1,"options");
        require(pin.size()==64 && !QHostAddress(localAddress).isNull() &&
                !QHostAddress(peerAddress).isNull(),"lab-not-configured");
        auto code = qgetenv("PADESK_LAB_BOOTSTRAP");
        auto tag = qgetenv("PADESK_LAB_TAG");
        qunsetenv("PADESK_LAB_BOOTSTRAP");
        qunsetenv("PADESK_LAB_TAG");
        require(validSecret(code) && validSecret(tag) && code!=tag,"missing-lab-environment");
        require(QNetworkInterface::allAddresses().contains(QHostAddress(localAddress)),"lab-interface");
        rtc::InitLogger(rtc::LogLevel::None);
        rtc::SetThreadPoolSize(4);
        Http http(std::move(tag));
        QElapsedTimer clock;
        clock.start();
        http.checkLab();
        const auto health = clock.elapsed();
        const auto device = http.registerSynthetic(code);
        wipe(code);
        output({{"ready",true},{"https_health_ms",health}});
        const auto source = randomBytes(int(totalSize));
        try {
            output({{"https",measure(http,device,source,nullptr)}});
            http.lockRtc();  // Disable HTTP chunk requests for the rest of this process.
            Rtc channel;
            output({{"webrtc",measure(http,device,source,&channel)}});
        } catch (...) {
            try { http.logout(); } catch (...) {}
            throw;
        }
        http.logout();
        rtc::Cleanup().wait();
        return 0;
    } catch (const Failure &error) {
        output({{"failed",QString::fromLatin1(error.stage)},{"http_status",error.status}});
    } catch (...) {
        output({{"failed","local-runtime"}});
    }
    return 1;
}
