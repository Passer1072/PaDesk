// Explicit Windows-only regression target. This tool never reads a profile,
// accepts a URL, or talks to any server except the child process it starts.
#include "blockhash.h"
#include "crypto.h"
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QProcess>
#include <QRegularExpression>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <QTimer>
#include <QtEndian>
#include <sodium.h>
#include <windows.h>
#include <psapi.h>
#include <cmath>
#include <cstdio>
#include <memory>

namespace {
using namespace PaDesk;
using Network::BlockHash;
constexpr qint64 MiB = 1024 * 1024, GiB = 1024 * MiB;
constexpr qint64 block = 4 * MiB;
constexpr int tail = 135;
struct Failure { const char *stage; int status; };
void check(bool ok, const char *stage, int status = 0) {
    if (!ok) throw Failure{stage,status};
}
void emitResult(const QJsonObject &result) {
    const auto data = compact(result);
    std::printf("%s\n",data.constData());
    std::fflush(stdout);
}
qint64 peakMemory() {
    PROCESS_MEMORY_COUNTERS counters{};
    counters.cb = sizeof counters;
    check(GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof counters)!=0,"memory-counters");
    return qint64(counters.PeakWorkingSetSize);
}

struct Account {
    QByteArray token;
    QString id;
    ~Account() { wipe(token); }
};
struct Response {
    QByteArray body;
    QByteArray sha;
    QJsonObject object() const {
        const auto obj = QJsonDocument::fromJson(body);
        check(obj.isObject(),"json");
        return obj.object();
    }
};

class Server {
public:
    Server(const QString &dir, qint64 size) : m_dir(dir), m_capacity(size+64*MiB) {
        const auto path = QCoreApplication::applicationDirPath();
        const QFileInfo binary(path+"/pacore-isolated-large.exe");
        check(binary.isFile() && !binary.isSymLink() && binary.canonicalPath()==QDir(path).canonicalPath(),
              "isolated-binary");
        m_child.setProgram(binary.absoluteFilePath());
        m_child.setWorkingDirectory(m_dir);
        m_child.setProcessChannelMode(QProcess::MergedChannels);
        m_http.setProxy(QNetworkProxy::NoProxy);
        m_http.setRedirectPolicy(QNetworkRequest::ManualRedirectPolicy);
    }
    ~Server() { if (m_child.state()!=QProcess::NotRunning) { m_child.kill(); m_child.waitForFinished(5000); } }
    void start(const QByteArray &bootstrap = {}) {
        check(m_child.state()==QProcess::NotRunning,"process-state");
        m_port = 0;
        QProcessEnvironment env;
        const auto root = qEnvironmentVariable("SystemRoot");
        check(!root.isEmpty(),"systemroot");
        env.insert("SystemRoot",root);
        env.insert("WINDIR",root);
        env.insert("PATH",root+"\\System32");
        env.insert("TEMP",m_dir);
        env.insert("TMP",m_dir);
        env.insert("PACORE_DATA_DIR",m_dir);
        env.insert("PACORE_LISTEN","127.0.0.1:0");
        env.insert("PACORE_ALLOWED_ORIGINS","http://127.0.0.1");
        env.insert("PACORE_CAPACITY_BYTES",QString::number(m_capacity));
        env.insert("PACORE_OWNER_BYTES",QString::number(m_capacity));
        env.insert("PACORE_MEMBER_BYTES","0");
        env.insert("PACORE_FLOOR_BYTES",QString::number(GiB));
        if (!bootstrap.isEmpty())
            env.insert("PACORE_BOOTSTRAP_DIGEST",QString::fromLatin1(sha256(bootstrap).toHex()));
        m_child.setProcessEnvironment(env);
        m_child.start();
        check(m_child.waitForStarted(10000),"start");
        QElapsedTimer timer;
        timer.start();
        QByteArray ready;
        const QRegularExpression address(QStringLiteral(R"(127\.0\.0\.1:([0-9]{1,5})\b)"));
        while (timer.elapsed()<10000 && m_child.state()!=QProcess::NotRunning && ready.size()<32768) {
            if (m_child.bytesAvailable()==0) m_child.waitForReadyRead(500);
            ready.append(m_child.readAll());
            const auto match = address.match(QString::fromLatin1(ready));
            if (match.hasMatch() && ready.contains("PaCore ready")) {
                m_port = match.captured(1).toInt();
                break;
            }
        }
        check(m_port>=1024 && m_port<=65535 && (m_port<17440 || m_port>17449),"ephemeral-port");
        check(get("/health",{})["ok"].toBool(),"loopback-health");
    }
    void stop() {
        check(m_child.state()==QProcess::Running,"child-stopped");
        m_http.clearConnectionCache();
        m_child.kill();  // Deliberately ungraceful. Only our own QProcess is terminated.
        check(m_child.waitForFinished(10000),"stop");
        m_port=0;
    }
    Response request(const QByteArray &method,const QString &path,const QByteArray &token,
                     const QByteArray &data={},int expected=200) {
        check(m_port>=1024 && m_child.state()==QProcess::Running && path.startsWith("/") &&
              !path.contains("..") && !path.contains("//"),"request-policy");
        QUrl address("http://127.0.0.1");
        address.setPort(m_port);
        address.setPath("/v1"+path);
        check(address.host()=="127.0.0.1" && address.port()==m_port && address.scheme()=="http",
              "loopback-only");
        QNetworkRequest req(address);
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
        req.setAttribute(QNetworkRequest::CookieLoadControlAttribute,QNetworkRequest::Manual);
        req.setAttribute(QNetworkRequest::CookieSaveControlAttribute,QNetworkRequest::Manual);
        req.setAttribute(QNetworkRequest::CacheLoadControlAttribute,QNetworkRequest::AlwaysNetwork);
        req.setAttribute(QNetworkRequest::CacheSaveControlAttribute,false);
        req.setTransferTimeout(15000);
        req.setRawHeader("Accept-Encoding","identity");
        if (!token.isEmpty()) req.setRawHeader("Authorization","Bearer "+token);
        if (method=="POST") req.setHeader(QNetworkRequest::ContentTypeHeader,"application/json");
        if (method=="PUT") {
            req.setHeader(QNetworkRequest::ContentTypeHeader,"application/octet-stream");
            req.setRawHeader("X-Chunk-SHA256",sha256(data).toHex());
        }
        std::unique_ptr<QNetworkReply> reply(method=="GET" ? m_http.get(req) :
            method=="PUT" ? m_http.put(req,data) : m_http.post(req,data));
        const auto limit = method=="GET" && path.contains("/chunks/") ? block+40 : 131072;
        Response result;
        result.body.reserve(limit);
        QEventLoop loop;
        QTimer timeout;
        timeout.setSingleShot(true);
        QObject::connect(&timeout,&QTimer::timeout,reply.get(),&QNetworkReply::abort);
        QObject::connect(reply.get(),&QNetworkReply::readyRead,&loop,[&] {
            if (reply->bytesAvailable()>limit-result.body.size()) {reply->abort();return;}
            result.body.append(reply->readAll());
        });
        QObject::connect(reply.get(),&QNetworkReply::finished,&loop,&QEventLoop::quit);
        reply->setReadBufferSize(256 * 1024);
        timeout.start(20000);
        if (!reply->isFinished()) loop.exec();
        timeout.stop();
        const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        check(reply->url()==address && status==expected &&
              (status>=400 || reply->error()==QNetworkReply::NoError),"http",status);
        check(reply->bytesAvailable()<=limit-result.body.size(),"body-limit");
        if (reply->isReadable()) result.body.append(reply->readAll());
        result.sha = reply->rawHeader("X-Chunk-SHA256");
        return result;
    }
    QJsonObject get(const QString &path,const QByteArray &token) {
        return request("GET",path,token).object();
    }
    QJsonObject post(const QString &path,const QByteArray &token,const QJsonObject &obj={},int expected=200) {
        return request("POST",path,token,compact(obj),expected).object();
    }
    Account signIn(const QString &username,const QString &password,const QByteArray &code={}) {
        const auto key = Identity::create();
        const auto pub = QString::fromLatin1(key.publicKey.toBase64());
        const auto challenge = post("/auth/challenge",{},{{"public_key",pub}});
        auto proof = key.prove(unbase64(challenge["box"].toString()));
        check(bool(proof) && isId(challenge["id"].toString()),"proof");
        QJsonObject credentials{{"username",username},{"password",password},{"public_key",pub},
            {"challenge_id",challenge["id"]},{"proof",QString::fromLatin1(proof.value.toBase64())},
            {"platform","windows"},{"name",code.isEmpty() ? "SyntheticReceiver" : "SyntheticSender"}};
        wipe(proof.value);
        if (!code.isEmpty()) credentials.insert("code",QString::fromLatin1(code));
        auto body = post(code.isEmpty()?"/auth/login":"/auth/register",{},credentials);
        const auto device = body["device"].toObject();
        Account out{body["token"].toString().toLatin1(),device["id"].toString()};
        check(device["status"]==(code.isEmpty()?"pending":"active") && isId(out.id) &&
              out.token.size()==64 && device["public_key"]==pub,"device");
        return out;
    }
private:
    const QString m_dir;
    const qint64 m_capacity;
    QProcess m_child;
    QNetworkAccessManager m_http;
    int m_port=0;
};

QByteArray synthetic(const QByteArray &seed, qint64 offset, int n) {
    check(offset>=0 && n>=16 && n<=block,"source-range");
    // Each block can be reconstructed independently after a restart. Explicit
    // 64-bit endpoint markers make 2/4 GiB wraparound independently detectable.
    const auto key = sha256(seed+":"+QByteArray::number(offset));
    QByteArray plain(n,Qt::Uninitialized);
    randombytes_buf_deterministic(plain.data(),size_t(n),
        reinterpret_cast<const unsigned char *>(key.constData()));
    qToLittleEndian<qint64>(offset,plain.data());
    qToLittleEndian<qint64>(offset+n-1,plain.data()+n-8);
    return plain;
}

QJsonObject transfer(const QString &dir, qint64 size) {
    Server server(dir,size);
    auto code = randomBytes(32).toHex();
    server.start(code);
    const auto name = "lab_"+QString::fromLatin1(randomBytes(8).toHex());
    const auto password = QString::fromLatin1(randomBytes(32).toHex());
    const auto sender = server.signIn(name,password,code);
    wipe(code);
    const auto receiver = server.signIn(name,password);
    check(receiver.id!=sender.id,"two-distinct-devices");
    server.post("/devices/"+receiver.id+"/approve",sender.token);
    auto active = [&] {
        auto device=server.get("/auth/me",receiver.token)["device"].toObject();
        check(device["id"]==receiver.id && device["status"]=="active","receiver-approval");
    };
    active();
    const auto id = newId();
    const auto path = "/transfers/"+id;
    auto reserved = server.post("/transfers",sender.token,{{"id",id},{"to",receiver.id},{"size",size}});
    const int last = int(size/block);
    check(reserved["size"].toInteger()==size && reserved["chunk_size"].toInteger()==block &&
          reserved["chunks"].toInt()==last+1 && reserved["received"].toArray().isEmpty(),"reservation");
    const auto seed = randomBytes(32);
    auto key = randomBytes(32);
    const auto aad = [&](int i) { return id.toUtf8()+":"+QByteArray::number(i); };
    const auto uri = [&](int i) { return path+"/chunks/"+QString::number(i); };
    const auto offset = [](int i) { return qint64(i)*block; };
    const auto source = [&](int i) { return synthetic(seed,offset(i),i==last ? tail : int(block)); };
    // Deliberately leave holes before, at, and just below the highest
    // power-of-two offset. The tail is delivered first, completely out of order.
    const auto hole = [last](int i) { return i==last/2-1 || i==last/2 || i==last-1; };
    qint64 transferNs=0, uploadBytes=0, downloadBytes=0, restartNs=0;
    QElapsedTimer wall;
    auto send = [&](int i,const QByteArray &plain) {
        auto box = encrypt(plain,aad(i),key);
        check(box && box.value.size()==plain.size()+40,"seal");
        wall.start();
        const auto ack = server.request("PUT",uri(i),sender.token,box.value).object();
        transferNs += wall.nsecsElapsed();
        check(ack["ok"].toBool(),"put");
        uploadBytes += plain.size();
        if (i==0) {
            // Retry of the same ciphertext must succeed. A different valid
            // ciphertext at the same index must not replace the first.
            check(server.request("PUT",uri(i),sender.token,box.value).object()["ok"].toBool(),"idempotence");
            auto replacement=encrypt(plain,aad(i),key);
            check(replacement && replacement.value!=box.value,"fresh-nonce");
            server.request("PUT",uri(i),sender.token,replacement.value,409);
        }
    };
    auto verifyMap = [&](bool incomplete) {
        const auto t = server.get(path,sender.token);
        const auto sorted = t["received"].toArray();
        check(t["id"]==id && t["from"]==sender.id && t["to"]==receiver.id &&
              t["state"]=="uploading" && t["size"].toInteger()==size &&
              sorted.size()==last+1-(incomplete ? 3 : 0),"bitmap-size");
        int at=0;
        for(int i=0;i<=last;++i) {
            if (incomplete && hole(i)) continue;
            check(sorted.at(at++).toInt(-1)==i,"bitmap-index");
        }
    };
    const auto restart = [&] {
        wall.start();
        server.stop();
        server.start();  // No bootstrap variable, same private directory, fresh loopback port.
        active();
        restartNs += wall.nsecsElapsed();
    };
    auto progress = [&](const QString &stage,qint64 bytes) {
        emitResult({{"phase",stage},{"size",size},{"acknowledged",bytes},{"peak_working_set",peakMemory()}});
    };
    QElapsedTimer full;
    full.start();
    BlockHash expected;
    send(last,source(last));
    for (int i=0;i<=last;++i) {
        const auto bytes=source(i);
        check(expected.addData(bytes),"source-hash");
        if (i!=last && !hole(i)) send(i,bytes);
        if ((i+1)%128==0) progress("upload",uploadBytes);
    }
    const auto digest = expected.finish();
    check(digest.size()==32 && uploadBytes==size-3*block,"missing-three");
    verifyMap(true);
    const auto incomplete = server.post(path+"/commit",sender.token,{},409);
    check(incomplete["error"]=="incomplete","premature-commit");
    restart();
    verifyMap(true);
    // Only the verified missing indices are sent. A 4 GiB boundary block was
    // persisted before the ungraceful server restart and is not retransmitted.
    for (int i=last;i>=0;--i) if (hole(i)) send(i,source(i));
    check(uploadBytes==size,"resumed-bytes");
    verifyMap(false);
    const auto committed=server.post(path+"/commit",sender.token);
    check(committed["state"]=="committed" && committed["size"].toInteger()==size,"commit");
    const auto uploadMs=full.elapsed();
    progress("committed",uploadBytes);

    full.restart();
    qint64 readNs=0;
    BlockHash actual;
    int negativeAad=0;
    for (int i=0;i<=last;++i) {
        if (i==last/2) {
            restart();
            auto info = server.get(path,receiver.token);
            check(info["state"]=="committed" && info["size"].toInteger()==size,"retained-commit");
        }
        wall.start();
        const auto packet = server.request("GET",uri(i),receiver.token);
        readNs += wall.nsecsElapsed();
        const auto count = (i==last ? tail : int(block));
        check(packet.body.size()==count+40 && sha256(packet.body).toHex()==packet.sha,"chunk-checksum");
        const auto clear=decrypt(packet.body,aad(i),key);
        check(clear && clear.value.size()==count,"chunk-auth");
        const auto &bytes=clear.value;
        check(downloadBytes==offset(i) && qFromLittleEndian<qint64>(bytes.constData())==downloadBytes &&
              qFromLittleEndian<qint64>(bytes.constData()+count-8)==downloadBytes+count-1,"offset");
        check(bytes==source(i) && actual.addData(bytes),"chunk-plaintext");
        if (i==last/2 || i==last) {
            check(!decrypt(packet.body,aad(0),key),"wrong-aad");
            ++negativeAad;
        }
        downloadBytes+=count;
        if ((i+1)%128==0) progress("download",downloadBytes);
    }
    const auto downloadMs = full.elapsed();
    check(actual.finish()==digest && downloadBytes==size && negativeAad==2,"whole-file");
    wipe(key);
    server.post("/auth/logout",receiver.token);
    server.post("/auth/logout",sender.token);
    server.stop();
    const auto speed = [&](qint64 ns) { return std::round(double(size)*1e11/(double(ns)*MiB))/100.; };
    return {{"verified",true},{"payload_bytes",size},{"chunks",last+1},{"last_offset",offset(last)},
            {"last_bytes",tail},{"restarts",2},{"missing_recovered",3},{"wrong_aad_rejected",negativeAad},
            {"upload_ms",uploadMs},{"download_ms",downloadMs},{"restart_ms",restartNs/1000000},
            {"put_only_mib_s",speed(transferNs)},{"get_only_mib_s",speed(readNs)},
            {"peak_working_set_bytes",peakMemory()}};
}
} // namespace

int main(int argc,char **argv) {
    qInstallMessageHandler([](QtMsgType,const QMessageLogContext &,const QString &) {});
    QCoreApplication app(argc,argv);
    try {
        check(initCrypto(),"crypto");
        check(argc==3 && QByteArray(argv[1])=="--gib" &&
             (QByteArray(argv[2])=="1" || QByteArray(argv[2])=="4"),"expected---gib-1-or-4");
        const auto size = qint64(QByteArray(argv[2]).toInt())*GiB + tail;
        const auto parent=QDir(QCoreApplication::applicationDirPath()+"/..").canonicalPath();
        check(parent.endsWith("/build/desktop-network",Qt::CaseInsensitive),"build-directory");
        check(QStorageInfo(parent).bytesAvailable()>=size+2*GiB,"free-space");
        QTemporaryDir tmp(parent+"/large-isolated-XXXXXX");
        tmp.setAutoRemove(false);
        check(tmp.isValid(),"temporary-directory");
        const QFileInfo root(tmp.path());
        check(!root.isSymLink() && root.canonicalPath()==parent && root.fileName().startsWith("large-isolated-"),
              "temporary-parent");
        tmp.setAutoRemove(true);
        auto result = transfer(tmp.path(),size);
        check(tmp.remove(),"temporary-cleanup");
        result.insert("temp_removed",true);
        emitResult(result);
        return 0;
    } catch(const Failure &err) {
        emitResult({{"failed",QString::fromLatin1(err.stage)},{"http_status",err.status}});
    } catch(...) {
        emitResult({{"failed","runtime"}});
    }
    return 1;
}
