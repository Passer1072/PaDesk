#include "feed.h"
#include "blockhash.h"
#include <sodium.h>
#include "filelink.h"
#include "iceguard.h"
#include "crypto.h"
#include "files.h"
#include "desk.h"
#include <QFile>
#include <QEventLoop>
#include <QProcess>
#include <QTemporaryDir>
#include <QTcpServer>
#include <QTcpSocket>

#include <QSignalSpy>
#include <QTest>

using namespace PaDesk;
using namespace PaDesk::Network;
namespace {
struct TestServer {
    QProcess proc;
    ~TestServer() {
        if (proc.state() != QProcess::NotRunning) {
            proc.kill();
            proc.waitForFinished(4000);
        }
    }
};
QVariantMap row(const QVariantList &items, const QString &key, const QString &value) {
    for (const auto &item : items) {
        if (item.toMap().value(key).toString() == value) return item.toMap();
    }
    return {};
}
template<class Ready>
bool serviceEventsUntil(Ready done, int ms) {
    // QTest's polling sleeps starve network upload callbacks on some Qt
    // builds. Use a real event loop for timing, just like the application.
    if (done()) return true;
    QEventLoop loop;
    QTimer tick, timeout;
    QObject::connect(&tick, &QTimer::timeout, &loop, [&] { if (done()) loop.quit(); });
    QObject::connect(&timeout,&QTimer::timeout,&loop,&QEventLoop::quit);
    tick.start(10);
    timeout.setSingleShot(true);
    timeout.start(ms);
    loop.exec();
    return done();
}
bool save(const QString &path, const QByteArray &bytes) {
    QFile out(path);
    return out.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
           out.write(bytes) == bytes.size() && out.flush();
}
} // namespace
class NetworkTests final : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        QVERIFY(initCrypto());
    }
    void sha256Compatibility() {
        QCOMPARE(sha256({}).toHex(),QByteArray("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
        QCOMPARE(sha256("abc").toHex(),QByteArray("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
        QCOMPARE(sha256(QByteArray(1000000,'a')).toHex(),
                 QByteArray("cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"));
        for (int n : {0,1,55,56,63,64,65,65536,524289,4194304,4194344}) {
            const auto data = randomBytes(n);
            const auto expected = QCryptographicHash::hash(data,QCryptographicHash::Sha256);
            QCOMPARE(sha256(data),expected);
            for (auto mode : {BlockHash::Backend::Automatic,BlockHash::Backend::Portable}) {
                BlockHash hash(mode);
                const auto view = QByteArrayView(data);
                for (qsizetype i=0; i<view.size(); i+=32771)
                    QVERIFY(hash.addData(view.sliced(i,qMin(qsizetype(32771),view.size()-i))));
                QCOMPARE(hash.finish(),expected);
                QVERIFY(!hash.addData(view));
                QVERIFY(hash.finish().isEmpty());
                hash.reset();
                QVERIFY(hash.addData(view));
                QCOMPARE(hash.finish(),expected);
            }
        }
    }
    void aeadCompatibility() {
        using Byte = unsigned char;
        auto in = [](const QByteArray &x) { return reinterpret_cast<const Byte *>(x.constData()); };
        const auto key = randomBytes(32);
        const QByteArray aad("01234567-89ab-4bcd-a123-456789abcdef:17");
        for (int n : {0,1,135,4194304}) {
            const auto message = randomBytes(n);
            auto cipher = encrypt(message,aad,key);
            QVERIFY(cipher);
            QCOMPARE(cipher.value.size(),n+40);
            auto again = encrypt(message,aad,key);
            QVERIFY(again && again.value.left(24)!=cipher.value.left(24));
            // Independently reconstruct the same packet with the sodium API.
            QByteArray expected(n+16,Qt::Uninitialized);
            QCOMPARE(crypto_aead_xchacha20poly1305_ietf_encrypt(
                reinterpret_cast<Byte *>(expected.data()),nullptr,in(message),message.size(),
                in(aad),aad.size(),nullptr,in(cipher.value),in(key)),0);
            QVERIFY(cipher.value.sliced(24)==expected);
            const auto clear = decrypt(cipher.value,aad,key);
            QVERIFY(clear && clear.value==message);
            QVERIFY(!decrypt(cipher.value,aad+"1",key));
            cipher.value[0] = char(cipher.value.at(0)^1);
            QVERIFY(!decrypt(cipher.value,aad,key));
            cipher.value[0] = char(cipher.value.at(0)^1);
            cipher.value[n+39] = char(cipher.value.at(n+39)^1);
            QVERIFY(!decrypt(cipher.value,aad,key));
        }
    }
    void eventCompatibility() {
        Feed feed;
        QVERIFY(feed.begin(100).endsWith("wait_ms=15000&inline=1"));
        QCOMPARE(feed.onSuccess(2), 0);
        QCOMPARE(feed.onError(400), 0);
        QCOMPARE(feed.begin(101), QString("/events?after=101&limit=50"));
        QCOMPARE(feed.onSuccess(0), -1);
        QCOMPARE(feed.onSuccess(50), 0);
        QVERIFY(feed.onError(503) >= 1000);
        QVERIFY(feed.onError(0) >= 2000);
    }
    void candidateBoundaries() {
        auto line = [](const QString &ip) { return "candidate:1 1 UDP 1 " + ip + " 42532 typ host"; };
        for (const auto *bad : {"host.local","127.0.0.1","::","::1","::ffff:127.0.0.1","224.0.0.1",
            "255.255.255.255","169.254.0.1","fe80::101","fe80::1%2","0.0.0.0","01.02.03.04"})
            QVERIFY(!safeCandidate(line(bad)));
        QVERIFY(safeCandidate(line("127.0.0.1"),true));
        QVERIFY(safeCandidate(line("192.0.2.1")));
        QVERIFY(safeCandidate(line("2001:db8::1")));
        QVERIFY(!safeCandidate(line("192.0.2.1").replace("42532","443")));
        QVERIFY(!safeCandidate(line("192.0.2.1").replace("UDP","TCP")));
        QVERIFY(!safeCandidate(line("192.0.2.1") + "\r\nother"));
        auto sdp = "v=0\r\na=" + line("192.0.2.1") + "\r\na=" + line("untrusted.local") + "\r\n";
        QVERIFY(!filterCandidates(sdp).contains("untrusted"));
    }
    void signalIsolation() {
        auto a = Identity::create();
        auto b = Identity::create();
        QJsonObject env{{"from",newId()},{"to",newId()},{"id",newId()},{"kind","files"}};
        auto clear = env;
        clear.insert("v",1);
        clear.insert("sid",newId());
        clear.insert("tid",newId());
        clear.insert("mid",newId());
        clear.insert("t","offer");
        clear.insert("at",QDateTime::currentSecsSinceEpoch());
        auto cipher = a.seal(clear,b.publicKey);
        QVERIFY(cipher);
        env.insert("payload",QString::fromLatin1(cipher.value));
        QVERIFY(b.openFileSignal(env,a.publicKey));
        QVERIFY(!b.openSignal(env,a.publicKey));
        env["kind"]="remote";
        QVERIFY(!b.openSignal(env,a.publicKey));
        env["kind"]="files";
        env["id"]=newId();
        QVERIFY(!b.openFileSignal(env,a.publicKey));
    }
    void trickleLoopback() {
        FileLink receiver(true,true), sender(false,true);
        QSignalSpy failedA(&receiver,&FileLink::failed), failedB(&sender,&FileLink::failed);
        QSignalSpy received(&receiver,&FileLink::received);
        int ice = 0;
        connect(&receiver,&FileLink::localSignal,this,[&](QString t,QJsonObject d) {
            if (t == "offer") sender.begin(d["sdp"].toString());
            if (t == "ice") {++ice;sender.candidates(d);}
        });
        connect(&sender,&FileLink::localSignal,this,[&](QString t,QJsonObject d) {
            if (t == "answer") receiver.answer(d["sdp"].toString());
            if (t == "ice") {++ice;receiver.candidates(d);}
        });
        auto bytes = randomBytes(int(Files::chunkSize) + 40);
        const auto hash = sha256(bytes).toHex();
        connect(&sender,&FileLink::requested,this,[&](int index) {sender.reply(index,bytes,hash);});
        QElapsedTimer elapsed;
        elapsed.start();
        receiver.begin();
        QTRY_VERIFY_WITH_TIMEOUT((receiver.ready() && sender.ready()) ||
                                  !failedA.empty() || !failedB.empty(),8000);
        QVERIFY(failedA.empty());
        QVERIFY(failedB.empty());
        QVERIFY(ice > 0);
        qInfo() << "Loopback ICE/DTLS/DCEP ms" << elapsed.elapsed();
        QVERIFY(receiver.request(7,Files::chunkSize));
        QVERIFY(!receiver.request(8,Files::chunkSize));
        QTRY_VERIFY_WITH_TIMEOUT(!received.empty(),10000);
        QCOMPARE(received[0][0].toInt(),7);
        QVERIFY(received[0][1].toByteArray()==bytes);
        QVERIFY(received[0][2].toByteArray()==hash);
        QVERIFY(receiver.request(8,Files::chunkSize));
        QTRY_COMPARE_WITH_TIMEOUT(received.size(),2,10000);
        receiver.close();
        sender.close();
    }
    void isolatedDelivery() {
        const auto exe = qEnvironmentVariable("PADESK_TEST_CORE");
        if (exe.isEmpty()) QSKIP("Set PADESK_TEST_CORE to run disposable account tests");
        QVERIFY(QFileInfo(exe).isFile());
        QTemporaryDir dir(QCoreApplication::applicationDirPath() + "/network-XXXXXX");
        QVERIFY(dir.isValid());
        QTcpServer listener;
        QVERIFY(listener.listen(QHostAddress::LocalHost,0));
        const auto port = listener.serverPort();
        const auto address = "127.0.0.1:" + QString::number(port);
        const auto origin = "http://" + address;
        listener.close();
        const auto bootstrap = QString::fromLatin1(randomBytes(24).toHex());
        const auto password = QString::fromLatin1(randomBytes(24).toHex());
        TestServer server;
        QProcessEnvironment env;
        for (const auto *key : {"SystemRoot","PATH","TEMP","TMP","LD_LIBRARY_PATH"})
            if (qEnvironmentVariableIsSet(key)) env.insert(key,qEnvironmentVariable(key));
        env.insert("PACORE_DATA_DIR",dir.filePath("test-storage"));
        env.insert("PACORE_LISTEN",address);
        env.insert("PACORE_BOOTSTRAP_CODE",bootstrap);
        env.insert("PACORE_FLOOR_BYTES","0");
        env.insert("PACORE_MEMBER_BYTES","6000000");
        server.proc.setProcessEnvironment(env);
        server.proc.setWorkingDirectory(dir.path());
        server.proc.setStandardOutputFile(QProcess::nullDevice());
        server.proc.setStandardErrorFile(QProcess::nullDevice());
        server.proc.start(exe,QStringList{});
        QVERIFY(server.proc.waitForStarted(5000));
        auto ready = [port] {
            QTcpSocket s;
            s.connectToHost(QHostAddress::LocalHost,port);
            return s.waitForConnected(120);
        };
        QTRY_VERIFY_WITH_TIMEOUT(ready(),10000);

        Desk send(dir.filePath("source")), receive(dir.filePath("destination"));
        send.registerAccount(origin,"first_test",password,"sender",bootstrap);
        QTRY_VERIFY_WITH_TIMEOUT(send.authenticated() && send.driveReady(),15000);
        send.createMemberInvite();
        QTRY_VERIFY_WITH_TIMEOUT(!send.inviteCode().isEmpty(),5000);
        receive.registerAccount(origin,"second_test",password,"receiver",send.inviteCode());
        QTRY_VERIFY_WITH_TIMEOUT(receive.authenticated() && receive.driveReady(),15000);
        send.clearInvite();
        send.createInvite();
        QTRY_VERIFY_WITH_TIMEOUT(!send.inviteCode().isEmpty(),5000);
        receive.acceptInvite(send.inviteCode());
        QTRY_VERIFY_WITH_TIMEOUT(receive.devices().size()==1 && send.devices().size()==1,8000);
        send.selectDevice(receive.deviceId());
        receive.selectDevice(send.deviceId());
        QTRY_VERIFY_WITH_TIMEOUT(send.selectedDevice()["online"].toBool() &&
                                  receive.selectedDevice()["online"].toBool(),5000);
        QVERIFY(!send.selectedDevice()["directAllowed"].toBool());
        QVERIFY(!receive.selectedDevice()["directAllowed"].toBool());
        if (send.transferOffers()) {
            // No permanent consent, even for the multi-block transfer. The
            // last test reverses direction to use the small member quota.
            for (const auto &scenario : {"multi","empty","immediate","decline","changed","timeout","quota"}) {
                const QString kind = scenario;
                const bool quota = kind == "quota";
                Desk &source = quota ? receive : send;
                Desk &sink = quota ? send : receive;
                const auto file = kind + ".bin";
                const auto path = dir.filePath(file);
                const auto data = randomBytes(kind == "empty" ? 0 : kind == "multi" ? 43300000 :
                                              quota ? 6100000 : kind == "timeout" ? 5000000 : 219000);
                QVERIFY(save(path,data));
                const auto reserved = source.reservedBytes();
                QElapsedTimer elapsed;
                elapsed.start();
                source.sendFilesTo({QUrl::fromLocalFile(path)},sink.deviceId());
                auto sender = [&] {return row(source.transfers(),"fileName",file);};
                auto receiver = [&] {return row(sink.transfers(),"fileName",file);};
                QVERIFY(serviceEventsUntil([&] {return sender()["state"]=="waiting" && sender()["peerOnline"].toBool();},12000));
                QCOMPARE(source.reservedBytes(),reserved);
                QCOMPARE(sender()["canCloud"].toBool(),!quota);
                const auto mid=sender()["messageId"].toString(),tid=sender()["id"].toString();
                QTRY_VERIFY_WITH_TIMEOUT(!row(sink.messages(),"id",mid).isEmpty(),7000);
                QVERIFY(receiver().isEmpty());
                const auto seq=row(sink.messages(),"id",mid)["seq"].toLongLong();
                if (kind=="decline") {
                    sink.declineAttachment(mid);
                    QTRY_COMPARE_WITH_TIMEOUT(sender()["state"].toString(),QString("declined"),12000);
                    QVERIFY(receiver().isEmpty()); continue;
                }
                if (kind=="changed") QVERIFY(save(path,QByteArray(data.size(),'x')));
                if (kind=="timeout") {
                    source.pauseTransfer(tid);
                    QTRY_COMPARE_WITH_TIMEOUT(sender()["state"].toString(),QString("paused"),5000);
                }
                if (kind=="immediate" || quota) {
                    source.sendImmediately(tid);
                    if (!quota) QTRY_COMPARE_WITH_TIMEOUT(sender()["state"].toString(),QString("hosted"),12000);
                    else QCOMPARE(sender()["state"].toString(),QString("waiting"));
                    QVERIFY(receiver().isEmpty());
                }
                sink.download(mid);
                if (kind=="changed") {
                    QTRY_COMPARE_WITH_TIMEOUT(receiver()["state"].toString(),QString("failed"),12000);
                    QCOMPARE(receiver()["directBytes"].toLongLong(),0);
                    QCOMPARE(source.reservedBytes(),reserved);
                    source.cancelTransfer(tid);
                    continue;
                }
                if (kind=="timeout") {
                    QTRY_COMPARE_WITH_TIMEOUT(receiver()["state"].toString(),QString("cloudWait"),14000);
                    QCOMPARE(sender()["state"].toString(),QString("paused"));
                    QCOMPARE(source.reservedBytes(),reserved);
                    source.resumeTransfer(tid);
                }
                QVERIFY(serviceEventsUntil([&] {return receiver()["state"]=="saved";},45000));
                const auto direct=receiver()["directBytes"].toLongLong();
                QCOMPARE(direct,kind=="immediate" || kind=="timeout" ? 0 : data.size());
                QFile output(receiver()["localPath"].toString());
                QVERIFY(output.open(QIODevice::ReadOnly));
                QVERIFY(sha256(output.readAll())==sha256(data));
                const auto delivery=elapsed.elapsed();
                QVERIFY(serviceEventsUntil([&] {return sender()["state"]==(quota?"delivered":"hosted");},45000));
                QVERIFY(!source.selectedDevice()["directAllowed"].toBool());
                QVERIFY(!sink.selectedDevice()["directAllowed"].toBool());
                QCOMPARE(row(sink.messages(),"id",mid)["seq"].toLongLong(),seq);
                if (quota) QCOMPARE(source.reservedBytes(),reserved);
                qInfo() << "Offer" << kind << "payload" << data.size() << "direct" << direct
                        << "saved_ms" << delivery << "completed_ms" << elapsed.elapsed();
            }
            receive.logout(); send.logout();
            return;
        }
        send.setDirectAllowed(receive.deviceId(),true);
        QTRY_VERIFY_WITH_TIMEOUT(send.selectedDevice()["directRequested"].toBool(),5000);
        QVERIFY(!send.selectedDevice()["directAllowed"].toBool());
        receive.setDirectAllowed(send.deviceId(),true);
        QTRY_VERIFY_WITH_TIMEOUT(send.selectedDevice()["directAllowed"].toBool() &&
                                 receive.selectedDevice()["directAllowed"].toBool(),7000);
        QVERIFY(send.selectedDevice()["capabilities"].toStringList().contains("files-direct-v1"));
        QVERIFY(receive.selectedDevice()["capabilities"].toStringList().contains("files-direct-v1"));

        for (int pass = 0; pass < 3; ++pass) {
            if (pass == 2) {
                receive.setDirectAllowed(send.deviceId(),false);
                QTRY_VERIFY_WITH_TIMEOUT(!send.selectedDevice()["directAllowed"].toBool() &&
                                         !receive.selectedDevice()["directAllowed"].toBool(),5000);
                QVERIFY(send.selectedDevice()["directRequested"].toBool());
            }
            const auto file = QString("transfer-%1.bin").arg(pass);
            const auto path = dir.filePath(file);
            const auto data = randomBytes(int(Files::chunkSize) * (pass == 0 ? 10 : 4) + 1301);
            QVERIFY(save(path,data));
            QElapsedTimer upload;
            upload.start();
            send.sendFilesTo({QUrl::fromLocalFile(path)},receive.deviceId());
            QVERIFY(serviceEventsUntil([&] {return row(send.transfers(),"fileName",file)["state"]=="hosted";},45000));
            const auto putMs = upload.elapsed();
            const auto info = row(send.transfers(),"fileName",file);
            const auto mid = info["messageId"].toString(), tid = info["id"].toString();
            QTRY_VERIFY_WITH_TIMEOUT(!row(receive.messages(),"id",mid).isEmpty(),5000);
            if (pass == 1) {
                // A changed original must not leak new bytes under an old grant.
                QVERIFY(save(path,QByteArray(data.size(),'x')));
            }
            QElapsedTimer clock;
            clock.start();
            receive.download(mid);
            QVERIFY(serviceEventsUntil([&] {return row(receive.transfers(),"id",tid)["state"]=="saved";},45000));
            const auto saved = row(receive.transfers(),"id",tid);
            QFile target(saved["localPath"].toString());
            QVERIFY(target.open(QIODevice::ReadOnly));
            QVERIFY(target.readAll()==data);
            const auto direct = saved["directBytes"].toLongLong();
            qInfo() << "Loopback transfer pass" << pass << "payload" << data.size()
                    << "direct" << direct << "put_ms" << putMs << "get_ms" << clock.elapsed();
            if (pass == 0) {
                QVERIFY(direct > 0);
                QVERIFY(direct <= data.size() - Files::chunkSize);
            } else {
                QCOMPARE(direct,0);
            }
        }
        receive.logout();
        send.logout();
    }
};

QTEST_MAIN(NetworkTests)
#include "tests.moc"
