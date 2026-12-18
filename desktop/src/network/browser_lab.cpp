// Isolated native side of web/tests/native-direct.mjs. No desktop UI, input
// events, production profile, configurable file paths or external destinations.
#include "desk.h"
#include "crypto.h"
#include "files.h"
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QNetworkProxy>
#include <QRegularExpression>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <rtc/global.hpp>
#include <windows.h>
#include <cstdio>

namespace {
using namespace PaDesk;
struct Failure { const char *stage; };
void check(bool ok,const char *stage) { if (!ok) throw Failure{stage}; }
void writeResult(const QJsonObject &object) {
    const auto json=compact(object);
    std::printf("%s\n",json.constData());
    std::fflush(stdout);
}

// Pump both Qt network and RTC callbacks while awaiting the next command. The
// parent sends one bounded JSON command at a time via a private process pipe.
template<class F> void waitFor(F done,const char *stage,int deadline=16000) {
    if (done()) return;
    QEventLoop loop;
    QTimer poll,timeout;
    poll.setInterval(10);
    timeout.setSingleShot(true);
    QObject::connect(&poll,&QTimer::timeout,&loop,[&]{ if (done()) loop.quit(); });
    QObject::connect(&timeout,&QTimer::timeout,&loop,&QEventLoop::quit);
    poll.start();
    timeout.start(deadline);
    loop.exec();
    check(done(),stage);
}
QJsonObject readCommand() {
    auto pipe=GetStdHandle(STD_INPUT_HANDLE);
    check(pipe!=INVALID_HANDLE_VALUE && GetFileType(pipe)==FILE_TYPE_PIPE,"pipe");
    QByteArray line;
    bool disconnected=false;
    waitFor([&] {
        if (disconnected || line.contains('\n') || line.size()>2048) return true;
        DWORD bytes=0,n=0;
        if (!PeekNamedPipe(pipe,nullptr,0,nullptr,&bytes,nullptr)) return disconnected=true;
        if (!bytes) return false;
        char buffer[2049];
        if (!ReadFile(pipe,buffer,qMin<DWORD>(bytes,DWORD(sizeof buffer)),&n,nullptr) || !n)
            return disconnected=true;
        line.append(buffer,n);
        return line.contains('\n') || line.size()>2048;
    },"command-timeout",60000);
    check(!disconnected && line.size()<=2048 && line.count('\n')==1 && line.endsWith('\n'),"command-size");
    const auto obj=QJsonDocument::fromJson(line).object();
    wipe(line);
    check(!obj.isEmpty(),"command-format");
    return obj;
}
QVariantMap lookup(const QVariantList &list,const QString &name) {
    for (const auto &value:list) {
        const auto row=value.toMap();
        if (row.value("fileName")==name) return row;
    }
    return {};
}
struct Sample {
    QString name;
    int size;
};
Sample sample(const QJsonObject &cmd) {
    const auto name=cmd["sample"].toString();
    if (name=="small-win") return {"fixture-small-win.bin",219000};
    if (name=="small-web") return {"fixture-small-web.bin",938000};
    static const QRegularExpression allowed(QStringLiteral(
        R"(\A(?:oneway|win|web|interrupted|revoked-win|revoked-web)\z)"));
    check(allowed.match(name).hasMatch(),"sample");
    const int blocks=(name=="oneway" || name.startsWith("revoked-")) ? 2 : 4;
    return {"fixture-"+name+".bin",blocks*int(Files::chunkSize)+317};
}
void isolatedSession(const QString &base) {
    auto init=readCommand();
    const auto origin=init["root"].toString();
    const QUrl url(origin,QUrl::StrictMode);
    const int port=url.port();
    check(init["op"]=="init" && url.isValid() && port>1024 && port<65536 &&
          (port<17440 || port>17449) && origin=="http://127.0.0.1:"+QString::number(port),"loopback-origin");
    const auto code=init["code"].toString();
    check(QRegularExpression(QStringLiteral("^[0-9a-f]{40}$")).match(code).hasMatch(),"synthetic-bootstrap");
    init={};
    Desk desk(base);
    desk.registerAccount(origin,"desktop_lab",QString::fromLatin1(randomBytes(32).toHex()),
                         "NativeFixture",code);
    waitFor([&]{ return desk.authenticated() && desk.driveReady() && !desk.busy(); },"native-register");
    check(desk.serverUrl()==origin,"server-changed");
    auto invite=[&](bool member) {
        desk.clearInvite();
        if (member) desk.createMemberInvite(); else desk.createInvite();
        waitFor([&]{return !desk.inviteCode().isEmpty() && !desk.busy();},"invite");
        const auto token=desk.inviteCode();
        desk.clearInvite();
        return token;
    };
    const auto member=invite(true),contact=invite(false);
    check(member!=contact,"separate-invites");
    // Only the fixture consumes these one-time, synthetic invitation codes.
    writeResult({{"ok",true},{"member",member},{"contact",contact}});
    QString peer;
    QSet<QString> used;
    for (;;) {
        const auto command=readCommand();
        const auto op=command["op"].toString();
        if (op=="exit") {
            desk.logout();
            writeResult({{"ok",true}});
            return;
        }
        if (op=="bind") {
            check(peer.isEmpty(),"already-bound");
            waitFor([&]{ return desk.devices().size()==1; },"pair");
            peer=desk.devices().first().toMap()["id"].toString();
            check(isId(peer),"peer");
            desk.selectDevice(peer);
            waitFor([&] {
                const auto d=desk.selectedDevice();
                return d["online"].toBool() && d["platform"]=="web" &&
                       d["capabilities"].toStringList().contains("files-direct-v1");
            },"browser-presence");
            const auto d=desk.selectedDevice();
            check(!d["mine"].toBool() && !d["directAllowed"].toBool() &&
                  !d["directRequested"].toBool() && !d["pending"].toBool(),"initial-privacy");
            writeResult({{"ok",true},{"device",desk.deviceId()},{"peer",peer},{"offers",desk.transferOffers()}});
            continue;
        }
        check(isId(peer) && desk.authenticated() && desk.selectedDevice()["id"]==peer,"active-peer");
        if (op=="ask" || op=="approved" || op=="revoked") {
            if (op=="ask") desk.setDirectAllowed(peer,true);
            const bool allowed=op=="approved";
            waitFor([&]{
                const auto d=desk.selectedDevice();
                return !desk.busy() && d["directRequested"].toBool() && d["directAllowed"].toBool()==allowed;
            },"consent");
            writeResult({{"ok",true},{"allowed",allowed}});
            continue;
        }
        const auto item=sample(command);
        if (op=="send") {
            check(!used.contains(item.name),"duplicate-send");
            used.insert(item.name);
            const auto path=QDir(base).filePath(item.name);
            const auto data=randomBytes(item.size);
            QFile file(path);
            check(file.open(QIODevice::WriteOnly|QIODevice::NewOnly) && file.write(data)==item.size &&
                  file.flush(),"synthetic-source");
            file.close();
            desk.sendFilesTo({QUrl::fromLocalFile(path)},peer);
            waitFor([&]{
                const auto t=lookup(desk.transfers(),item.name);
                return desk.transferOffers() ? t["state"]=="waiting" && t["canCloud"].toBool() : t["state"]=="hosted";
            },"announcement",30000);
            const auto row=lookup(desk.transfers(),item.name);
            const auto tid=row["id"].toString();
            check(isId(tid) && row["deviceId"]==peer && row["size"].toLongLong()==item.size,"archive-size");
            writeResult({{"ok",true},{"tid",tid},{"mid",row["messageId"].toString()},
                         {"hash",QString::fromLatin1(sha256(data).toHex())}});
        } else if (op=="hosted") {
            check(desk.transferOffers() && used.contains(item.name),"not-sent");
            waitFor([&]{
                const auto t=lookup(desk.transfers(),item.name);
                return t["state"]=="hosted" && t["delivered"].toBool();
            },"verified-and-hosted",45000);
            check(!desk.selectedDevice()["directAllowed"].toBool() &&
                  !desk.selectedDevice()["directRequested"].toBool(),"privacy");
            writeResult({{"ok",true},{"delivered",true}});
        } else if (op=="wait-file" || op=="receive") {
            check(!used.contains(item.name),"duplicate-download");
            waitFor([&]{return !lookup(desk.messages(),item.name).isEmpty();},"incoming",30000);
            const auto message=lookup(desk.messages(),item.name);
            const auto mid=message["id"].toString(),tid=message["transferId"].toString();
            check(isId(mid) && isId(tid) && message["size"].toLongLong()==item.size,"attachment-info");
            if (op=="wait-file") {
                writeResult({{"ok",true},{"tid",tid},{"mid",mid}});
                continue;
            }
            used.insert(item.name);
            desk.download(mid);
            waitFor([&]{return lookup(desk.transfers(),item.name)["state"]=="saved";},"saved",30000);
            const auto row=lookup(desk.transfers(),item.name);
            const QFileInfo info(row["localPath"].toString());
            check(row["id"]==tid && row["messageId"]==mid && row["deviceId"]==peer &&
                  info.isFile() && !info.isSymLink() && info.size()==item.size &&
                  info.canonicalPath()==QDir(base+"/PaDesk").canonicalPath(),"download-scope");
            QFile file(info.canonicalFilePath());
            check(file.open(QIODevice::ReadOnly),"download-read");
            const auto body=file.readAll();
            check(body.size()==item.size,"download-size");
            writeResult({{"ok",true},{"directBytes",row["directBytes"].toLongLong()},
                         {"hash",QString::fromLatin1(sha256(body).toHex())}});
        } else check(false,"operation");
    }
}
} // namespace

int main(int argc,char **argv) {
    qInstallMessageHandler([](QtMsgType,const QMessageLogContext &,const QString &) {});
    qputenv("QT_QPA_PLATFORM","offscreen");
    QGuiApplication app(argc,argv);
    app.setQuitOnLastWindowClosed(false);
    try {
        check(argc==1 && initCrypto(),"init");
        QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
        rtc::InitLogger(rtc::LogLevel::None);
        rtc::SetThreadPoolSize(4);
        const QFileInfo root(QDir::currentPath());
        const auto lab=QDir(QCoreApplication::applicationDirPath()+"/../web-tests").canonicalPath();
        check(lab.endsWith("/build/desktop-network/web-tests",Qt::CaseInsensitive) &&
              root.canonicalPath()==lab && !root.isSymLink() &&
              QRegularExpression(QStringLiteral("^fixture-[a-zA-Z0-9]{6}$")).match(root.fileName()).hasMatch(),
              "fixture-directory");
        const auto base=root.canonicalFilePath()+"/native";
        check(QDir().mkdir(base),"fresh-profile");
        isolatedSession(base);
        check(QThreadPool::globalInstance()->waitForDone(5000),"workers");
        rtc::Cleanup().wait();
        return 0;
    } catch (const Failure &e) {
        writeResult({{"failed",QString::fromLatin1(e.stage)}});
    } catch (...) { writeResult({{"failed","native-exception"}}); }
    return 1;
}
