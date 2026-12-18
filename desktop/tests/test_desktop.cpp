#include "desk.h"
#include "startup.h"
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlError>
#include <QSettings>
#include <QSqlQuery>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest>
#include <sodium.h>
#include "rtc_loopback.h"
#include "remote_cases.h"
#include "home_loopback.h"
#include "cloud_cases.h"
#ifdef Q_OS_WIN
#include <windows.h>
#include <dpapi.h>
#include <io.h>
#include <winioctl.h>
#endif

using namespace PaDesk;
namespace {
QString temporaryName() { return QDir::current().filePath("padesk-test-XXXXXX"); }
bool writeBytes(const QString &path, const QByteArray &data) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.flush();
}
QByteArray readBytes(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}
QVariantMap findRow(const QVariantList &items, const QString &field, const QString &value) {
    for (const auto &entry : items) if (entry.toMap()[field].toString() == value) return entry.toMap();
    return {};
}
QJsonObject fakeRoot(const QString &name, qint64 size) {
    return {{"id", newId()}, {"name", name}, {"size", size},
            {"key", QString::fromLatin1(randomBytes(32).toBase64())},
            {"entries", QJsonArray{QJsonObject{{"path", name}, {"dir", false}, {"size", size},
                                                {"sha256", QString(64, '0')}}}}};
}
// An isolated loopback gateway for response and retry tests. No external origin is used.
void gatewayRespond(QTcpSocket *s, int code, const QByteArray &body, bool edge = true) {
    s->write("HTTP/1.1 " + QByteArray::number(code) + " Fixture\r\nConnection: close\r\n" +
             (edge ? "CF-Ray: fixture\r\n" : "") + "Content-Length: " + QByteArray::number(body.size()) +
             "\r\n\r\n" + body);
    s->disconnectFromHost();
}
void gatewayRequests(QTcpServer &server, std::function<void(QTcpSocket *, QByteArray, bool)> handle) {
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&server, handle] {
        while (auto *s = server.nextPendingConnection()) {
            QObject::connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
            QObject::connect(s, &QTcpSocket::readyRead, s, [s, handle] {
                if (!s->peek(16384).contains("\r\n\r\n")) return;
                const auto request = s->readAll();
                handle(s, request.split('\r').first(), request.toLower().contains("\r\nauthorization:"));
            });
        }
    });
}
struct TestCore {
    QProcess child;
    ~TestCore() {
        if (child.state() != QProcess::NotRunning) {
            child.kill();
            child.waitForFinished(3000);
        }
    }
};
} // namespace

#include "transfer_cases.h"

class DesktopTests : public QObject {
    Q_OBJECT
    enum class Scenario { Desktop, Login, Account, Fallback, Legacy };
    void runCore(Scenario scenario);
private slots:
    void initTestCase() {
        QVERIFY(initCrypto());
        QVERIFY(QSqlDatabase::isDriverAvailable("QSQLITE"));
    }
    void origins() {
        QCOMPARE(Api::normalizedServer("https://CORE.example.invalid:443/"), QString("https://core.example.invalid"));
        QCOMPARE(Api::normalizedServer("http://127.0.0.1:17440"), QString("http://127.0.0.1:17440"));
        QVERIFY(!Api::isLan({}));
        QVERIFY(!Api::isPreset({}));
        const auto presets = Api::presets();
        if (presets.isEmpty()) {
            QVERIFY(Api::defaultServer().isEmpty());
        } else {
            const auto scope = presets.front().toMap()["address"].toString();
            QVERIFY(!scope.isEmpty() && Api::isPreset(QUrl(scope)));
            QCOMPARE(scope, Api::profileScope(Api::defaultServer()));
            auto wrongPort = QUrl(scope);
            wrongPort.setPort(wrongPort.port() == 444 ? 445 : 444);
            QVERIFY(Api::normalizedServer(wrongPort.toString()).isEmpty());
            for (const auto &route : presets) {
                const auto url = route.toMap()["address"].toString();
                QVERIFY(Api::isPreset(QUrl(url)));
                QCOMPARE(Api::profileScope(url + "/"), scope);
                if (url != scope) QVERIFY(Api::isLan(QUrl(url)) && Api::pinConfigured());
            }
        }
        QVERIFY(!Api::isPreset(QUrl("https://untrusted.invalid")));
        QVERIFY(Api::profileScope("https://a.invalid") != Api::profileScope("https://b.invalid"));
        for (const auto *bad : {"http://core.example.invalid", "http://192.0.2.5:17443", "https://@server.invalid",
             "file:///etc/passwd", "https://user@server.invalid", "https://example.com/v1",
             "https://example.com/#fragment", "https://example.com/?query"})
            QVERIFY(Api::normalizedServer(bad).isEmpty());
        Api api;
        api.setServer("http://127.0.0.1:1");
        int status = 0;
        api.fetchChunk("GET", "/transfers/../chunks/1", {}, {}, [&status](Response r) { status = r.status; });
        QCOMPARE(status, 400);
    }
    void archiveRoutes() {
        const auto path = "/transfers/" + newId() + "/chunks/0";
        const auto origin = QString("https://custom-archive.example.invalid");
        QCOMPARE(Api::normalizedServer(origin + "."), origin);
        QCOMPARE(Api::normalizedServer(origin + ":8443"), origin + ":8443");
        QVERIFY(!Api::isPreset(QUrl(origin)));
        Api api;
        api.setServer(origin);
        const auto fakeToken = randomBytes(32).toHex();
        api.setToken(fakeToken);
        int attempts = 0;
        Api::Callback deferred;
        api.setChunkHandler([&](const QByteArray &, const QString &, const QByteArray &,
                                const QByteArray &, Api::Callback callback) {
            ++attempts;
            deferred = std::move(callback);
        });
        QList<int> responses;
        const auto receive = [&](Response r) { responses.append(r.status); };
        api.fetchChunk("GET", path, {}, {}, receive); // Pending device.
        QCOMPARE(responses, QList<int>{403});
        QCOMPARE(attempts, 0);
        api.allowArchive(true); // Active membership regardless of role.
        api.fetchChunk("GET", path, {}, {}, receive);
        QCOMPARE(attempts, 1);
        QVERIFY(bool(deferred));
        deferred({0, {}, {}, "interrupted", {}}); // ambiguous wire result, no HTTP replay
        QCOMPARE(responses, QList<int>({403, 0}));
        api.get(path, receive); // no tunnelling through a generic metadata request
        QCOMPARE(responses, QList<int>({403, 0, 403}));
        api.fetchChunk("GET", path, {}, {}, receive);
        QCOMPARE(attempts, 2);
        api.reset();
        deferred({200, {}, {}, {}, {}});
        QCOMPARE(responses.size(), 3); // stale session discarded
        api.setToken(fakeToken);
        api.fetchChunk("GET", path, {}, {}, receive);
        QCOMPARE(responses, QList<int>({403, 0, 403, 403}));
        QCOMPARE(attempts, 2);
    }
    void bootstrapGate() {
        QTemporaryDir dir(temporaryName());
        Desk isolated(dir.path());
        QVERIFY(!isolated.bootstrapAvailable("https://malicious.invalid"));
        QVERIFY(!isolated.bootstrapAvailable("https://core.example.invalid.malicious.invalid"));
        QVERIFY(!isolated.bootstrapAvailable("https://core.example.invalid@malicious.invalid"));
        QVERIFY(!isolated.bootstrapAvailable("http://127.0.0.1:17440"));
        QVERIFY(!isolated.bootstrapAvailable("https://core.example.invalid"));
        if (isolated.serverPresets().isEmpty()) {
            QVERIFY(isolated.serverUrl().isEmpty());
            QVERIFY(!isolated.coreSshAvailable());
        }
        QVERIFY(decodeBootstrap("invalid").isEmpty());
#ifdef Q_OS_WIN
        auto plain = randomBytes(24).toHex();
        DATA_BLOB src{static_cast<DWORD>(plain.size()), reinterpret_cast<BYTE *>(plain.data())}, encrypted{};
        QVERIFY(CryptProtectData(&src, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &encrypted));
        const QByteArray stored(reinterpret_cast<char *>(encrypted.pbData), encrypted.cbData);
        LocalFree(encrypted.pbData);
        QCOMPARE(decodeBootstrap(stored), plain);
        QVERIFY(decodeBootstrap(stored.mid(1)).isEmpty());
#endif
    }
#ifdef PADESK_HAS_RTC
    void rtcTransport() {
        RtcLoopback server;
        const auto path = "/transfers/" + newId() + "/chunks/10";
        const auto block = randomBytes(4194304 + 40);
        QList<Response> replies;
        auto done = [&replies](Response r) { replies.append(std::move(r)); };
        server.put(path, block, done);
        server.get(path, done);
        QTRY_COMPARE_WITH_TIMEOUT(replies.size(), 2, 30000);
        QVERIFY2(replies.at(0).ok(), qPrintable(replies.at(0).error));
        QVERIFY2(replies.at(1).ok(), qPrintable(replies.at(1).error));
        QVERIFY(replies.at(1).data == block);
        QCOMPARE(replies.at(1).sha, sha256(block).toHex());
        QCOMPARE(server.offers(), 1);
        server.malformed();
        server.get(path, done);
        QTRY_COMPARE_WITH_TIMEOUT(replies.size(), 3, 5000);
        QCOMPARE(replies.last().status, 400);
        QVERIFY(!replies.last().noRtcRoute);
        server.get("/v1/../auth/me", done);
        QCOMPARE(replies.last().status, 400);
    }
#endif
    void cryptographicContract() {
        const auto alice = Identity::create(), bob = Identity::create(), charlie = Identity::create();
        QVERIFY(alice.valid() && bob.valid());
        const auto id = newId();
        QJsonObject payload{{"v", 1}, {"id", id}, {"from", newId()}, {"to", newId()},
                             {"kind", "text"}, {"text", QStringLiteral("多端消息 🌐")}};
        const auto box = alice.seal(payload, bob.publicKey);
        QVERIFY(box);
        QJsonObject envelope{{"id", id}, {"from", payload["from"]}, {"to", payload["to"]},
                              {"body", QString::fromLatin1(box.value)}, {"transfer_id", QJsonValue::Null}};
        QCOMPARE(bob.open(envelope, alice.publicKey).value, payload);
        QCOMPARE(alice.open(envelope, bob.publicKey).value, payload);
        QVERIFY(!charlie.open(envelope, alice.publicKey));
        envelope["id"] = newId();
        QVERIFY(!bob.open(envelope, alice.publicKey));
        envelope["id"] = id;
        envelope["transfer_id"] = newId();
        QVERIFY(!bob.open(envelope, alice.publicKey));
        envelope.remove("transfer_id");
        auto tampered = QByteArray::fromBase64(box.value);
        tampered[25] = char(tampered[25] ^ 4);
        envelope["body"] = QString::fromLatin1(tampered.toBase64());
        QVERIFY(!bob.open(envelope, alice.publicKey));
        const auto proof = randomBytes(32);
        QByteArray sealed(proof.size() + crypto_box_SEALBYTES, Qt::Uninitialized);
        QCOMPARE(crypto_box_seal(reinterpret_cast<unsigned char *>(sealed.data()),
            reinterpret_cast<const unsigned char *>(proof.constData()), proof.size(),
            reinterpret_cast<const unsigned char *>(alice.publicKey.constData())), 0);
        QCOMPARE(alice.prove(sealed).value, proof);
        QVERIFY(!bob.prove(sealed));
        QVERIFY(!alice.prove(sealed.left(10)));
        QVERIFY(!alice.openTerminalGrant(sealed));
        auto grant = QByteArray("PaDesk-SSH-grant-v1") + '\0' + proof;
        QByteArray boxedGrant(grant.size() + crypto_box_SEALBYTES, Qt::Uninitialized);
        auto sealGrant = [&] {
            return crypto_box_seal(reinterpret_cast<unsigned char *>(boxedGrant.data()),
                reinterpret_cast<const unsigned char *>(grant.constData()), grant.size(),
                reinterpret_cast<const unsigned char *>(alice.publicKey.constData()));
        };
        QCOMPARE(sealGrant(), 0);
        QCOMPARE(alice.openTerminalGrant(boxedGrant).value, proof);
        QVERIFY(!bob.openTerminalGrant(boxedGrant));
        QVERIFY(!alice.prove(boxedGrant));
        grant[0] = 'X';
        QCOMPARE(sealGrant(), 0);
        QVERIFY(!alice.openTerminalGrant(boxedGrant));
        const auto block = encrypt("sensitive", "transfer:0", alice.storageKey);
        QVERIFY(block);
        QCOMPARE(block.value.size(), 49);
        QCOMPARE(decrypt(block.value, "transfer:0", alice.storageKey).value, QByteArray("sensitive"));
        QVERIFY(!decrypt(block.value, "transfer:1", alice.storageKey));
        QVERIFY(block.value != encrypt("sensitive", "transfer:0", alice.storageKey).value);
        QVERIFY(unbase64("QQ").isEmpty());
        QCOMPARE(unbase64("QQ=="), QByteArray("A"));
    }
    void historyKeys() {
        const QString owner = "11111111-1111-4111-8111-111111111111", key = "22222222-2222-4222-8222-222222222222";
        QByteArray raw;
        for (int n=0;n<32;++n) raw.append(char(n));
        const auto identity = HistoryKey::derive(owner,key,raw);
        QCOMPARE(identity.publicKey.toBase64(),QByteArray("JcZAc8SgI2r3CEi6KBX4Zyqxx9AIzkFeXYj50V67uVA="));
        QVERIFY(HistoryKey::derive(newId(),key,raw).publicKey != identity.publicKey);
        const auto epoch = epochSecret(raw,owner,key,QString::fromLatin1(raw.toBase64()));
        QCOMPARE(epoch.size(),32);
        QVERIFY(raw != epoch);
        const auto from = newId(), to = newId(), id = newId();
        const auto author = Identity::create();
        QJsonObject msg{{"v",1},{"id",id},{"from",from},{"to",to},{"kind","text"},{"text","hello"}};
        const auto body = author.seal({{"v",1},{"kind","chat-history"},{"owner",owner},{"key_id",key},
                                      {"author",from},{"message",msg}},identity.publicKey);
        QVERIFY(body);
        QJsonObject meta{{"key_id",key},{"author",from},{"from",from},{"to",to},
                         {"public_key",QString::fromLatin1(author.publicKey.toBase64())}};
        QJsonObject wire{{"id",id},{"body",QString::fromLatin1(body.value)},{"history",meta}};
        QCOMPARE(identity.open(wire,author.publicKey,owner,key).value,msg);
        QVERIFY(!identity.open(wire,author.publicKey,newId(),key));
        QVERIFY(!identity.open(wire,author.publicKey,owner,newId()));
        QVERIFY(!identity.open(wire,Identity::create().publicKey,owner,key));
        wire["id"]=newId();
        QVERIFY(!identity.open(wire,author.publicKey,owner,key));
        wire["id"]=id;
        meta["to"]=newId(); wire["history"]=meta;
        QVERIFY(!identity.open(wire,author.publicKey,owner,key));
        const auto recipient = Identity::create();
        QJsonObject route{{"from",from},{"to",to},{"id",id},{"kind","history"}};
        auto signal = route;
        signal["v"]=1; signal["sid"]=newId(); signal["t"]="offer"; signal["at"]=QDateTime::currentSecsSinceEpoch();
        route["payload"]=QString::fromLatin1(author.seal(signal,recipient.publicKey).value);
        QVERIFY(recipient.openFileSignal(route,author.publicKey));
        signal["tid"]=newId();
        route["payload"]=QString::fromLatin1(author.seal(signal,recipient.publicKey).value);
        QVERIFY(!recipient.openFileSignal(route,author.publicKey));
    }
    void localProtection() {
        QTemporaryDir dir(temporaryName());
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("device.bin");
        const auto password = randomBytes(32).toHex();
        const auto unlocked = unlockProfile(path, password);
        QVERIFY2(unlocked, qPrintable(unlocked.error));
        QVERIFY(saveProfile(path, unlocked.value.wrapped).isEmpty());
        QVERIFY(!readBytes(path).contains(unlocked.value.identity.privateKey));
        QVERIFY(!unlockProfile(path, randomBytes(32)));
        const auto again = unlockProfile(path, password);
        QVERIFY(again);
        QCOMPARE(again.value.identity.publicKey, unlocked.value.identity.publicKey);
        QCOMPARE(again.value.identity.storageKey, unlocked.value.identity.storageKey);
        const auto key = again.value.identity.storageKey;
        Store store;
        QVERIFY(store.open(dir.path(), key).isEmpty());
        const auto id = newId(), peer = newId();
        const auto secret = QStringLiteral("a-unique-secret-not-for-SQLite-plaintext");
        QVERIFY(store.put("message", id, {{"id", id}, {"text", secret}}, peer, 5));
        QCOMPARE(store.get("message", id)["text"].toString(), secret);
        QCOMPARE(store.list("message", peer).size(), 1);
        QVERIFY(store.list("message", newId()).isEmpty());
        store.close();
        QVERIFY(!readBytes(dir.filePath("history.sqlite3")).contains(secret.toUtf8()));
        QVERIFY(!store.open(dir.path(), randomBytes(32)).isEmpty());
        store.close();
        QVERIFY(store.open(dir.path(), key).isEmpty());
        QVERIFY(store.erase("message", id));
        QVERIFY(store.get("message", id).isEmpty());
    }
    void gatewayErrors() {
        struct Sample { int code; QByteArray body; bool edge; bool online; QString message; };
        const QList<Sample> cases{
            {530, "error code: 1033\n", true, false, "Cloudflare 1033"},
            {530, "<html>unexpected 1033</html>", true, false, "HTTP 530"},
            {530, "error code: 1033", false, false, "HTTP 530"},
            {502, "<html>unexpected upstream error</html>", true, false, "HTTP 502"},
            {504, "timeout", true, false, "HTTP 504"},
            {507, "{}", false, true, QStringLiteral("存储空间不足")},
            {401, "{}", true, true, QStringLiteral("会话已过期")},
            {200, R"({"ok":true,"version":1})", true, true, {}}
        };
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        Api api;
        api.setServer("http://127.0.0.1:" + QString::number(server.serverPort()));
        QSignalSpy connectivity(&api, &Api::connectivityChanged);
        int sent = 0;
        gatewayRequests(server, [&](QTcpSocket *s, QByteArray line, bool auth) {
            QVERIFY(line.startsWith("GET /v1/health ") && !auth);
            QVERIFY(sent < cases.size());
            const auto &sample = cases.at(sent++);
            gatewayRespond(s, sample.code, sample.body, sample.edge);
        });
        QList<Response> received;
        for (const auto &sample : cases) {
            api.get("/health", [&](Response r) { received.append(r); });
            QTRY_COMPARE_WITH_TIMEOUT(received.size(), 1, 4000);
            const auto reply = received.takeFirst();
            QCOMPARE(reply.status, sample.code);
            QCOMPARE(reply.ok(), sample.code == 200);
            QVERIFY(!reply.error.contains("unexpected"));
            QVERIFY(sample.message.isEmpty() ? reply.error.isEmpty() : reply.error.contains(sample.message));
            QCOMPARE(connectivity.count(), 1);
            QCOMPARE(connectivity.takeFirst().first().toBool(), sample.online);
        }
    }
    void loginOptions() {
        QTemporaryDir dir(temporaryName());
        QVERIFY(dir.isValid());
        Desk desk(dir.path());
        QVERIFY(!desk.rememberMe() && !desk.autoLogin() && !desk.startOnBoot());
        QVERIFY(!desk.restoringLogin() && !desk.hasSavedLogin("https://test.invalid", "fixture"));
        const auto binding = randomBytes(32);
        SavedLogin value{Identity::create(), randomBytes(32).toHex(), newId(), newId(),
                         QDateTime::currentSecsSinceEpoch() + 3600, true};
#ifdef Q_OS_WIN
        QVERIFY(desk.loginOptionsAvailable());
        desk.setAutoLogin(true);
        QVERIFY(desk.rememberMe() && desk.autoLogin());
        desk.setStartOnBoot(true);
        QVERIFY(desk.startOnBoot() && !Startup::enabled(dir.path()));
        desk.setRememberMe(false);
        QVERIFY(!desk.rememberMe() && !desk.autoLogin() && desk.startOnBoot());
        desk.setRememberMe(true);
        QVERIFY(desk.rememberMe() && !desk.autoLogin());
        QVERIFY(!QFileInfo::exists(dir.filePath("login.bin")));
        auto packet = value.seal(binding);
        QVERIFY(!packet.isEmpty() && !packet.contains(value.token));
        QVERIFY(!packet.contains(value.identity.privateKey) && !packet.contains(value.identity.storageKey));
        const auto saved = SavedLogin::open(packet, binding);
        QVERIFY(saved.valid() && saved.automatic && saved.token == value.token &&
                saved.identity.publicKey == value.identity.publicKey && saved.identity.storageKey == value.identity.storageKey);
        QVERIFY(!SavedLogin::open(packet, randomBytes(32)).valid());
        packet[packet.size() / 2] ^= 1;
        QVERIFY(!SavedLogin::open(packet, binding).valid());
        value.expiresAt = QDateTime::currentSecsSinceEpoch() - 1;
        QVERIFY(value.seal(binding).isEmpty());
#else
        QVERIFY(!desk.loginOptionsAvailable());
        desk.setAutoLogin(true);
        QVERIFY(!desk.autoLogin() && !desk.rememberMe());
        QVERIFY(value.seal(binding).isEmpty());
#endif
    }
    void decimalSizeLabels() {
        QCOMPARE(Files::prettySize(0), QStringLiteral("0 B"));
        QCOMPARE(Files::prettySize(999), QStringLiteral("999 B"));
        QCOMPARE(Files::prettySize(1000), QStringLiteral("1.0 KB"));
        QCOMPARE(Files::prettySize(65536), QStringLiteral("65.5 KB"));
        QCOMPARE(Files::prettySize(85899346), QStringLiteral("85.9 MB"));
        QCOMPARE(Files::prettySize(2000000000LL), QStringLiteral("2.0 GB"));
        QCOMPARE(Files::prettySize(40000000000LL), QStringLiteral("40.0 GB"));
        QCOMPARE(Files::prettySize(50000000000LL), QStringLiteral("50.0 GB"));
    }
    void pathAndSizeGuards() {
        for (const auto *name : {"../x", "a/../b", "/x", "./file", "drive:name", "a\\b", "a//b",
                                  "C:/A/dir", "//host/share", "x/.", "folder/"})
            QVERIFY(!Files::safeRelativePath(name));
        QVERIFY(Files::safeRelativePath(QStringLiteral("报告/资料/项目.txt")));
        auto large = Files::parse(fakeRoot("mirror.img", (qint64(1) << 32) + 17));
        QVERIFY(large);
        QCOMPARE(large.value.count(), 1025);
        QCOMPARE(large.value.chunkBytes(1024), 17);
        QCOMPARE(large.value.chunkBytes(1025), -1);
        QVERIFY(!Files::parse(fakeRoot("bad", -1)));
        QVERIFY(!Files::parse(fakeRoot("bad", Files::maxSize + 1)));
        auto folder = fakeRoot("folder", 0);
        QJsonArray entries;
        for (const auto *leaf : {"folder/README", "folder/readme", "folder/NUL.txt", "folder/COM1",
                                  "folder/.. ", "folder/name.", "folder/name"}) {
            entries.append(QJsonObject{{"path", leaf}, {"size", 0}, {"dir", false},
                                       {"sha256", QString::fromLatin1(sha256({}).toHex())}});
        }
        folder["entries"] = entries;
        const auto portable = Files::parse(folder);
        QVERIFY2(portable, qPrintable(portable.error));
        QSet<QString> seen;
        for (const auto &e : portable.value.entries) {
            QVERIFY(!seen.contains(e.output.toCaseFolded()));
            QVERIFY(Files::safeRelativePath(e.output));
            seen.insert(e.output.toCaseFolded());
        }
        QVERIFY(!seen.contains("folder/nul.txt"));
        entries.append(entries.first());
        folder["entries"] = entries;
        QVERIFY(!Files::parse(folder));
        folder["entries"] = QJsonArray{QJsonObject{{"path", "folder/../../x"}, {"size", 0},
            {"sha256", QString(64, '0')}, {"dir", false}}};
        QVERIFY(!Files::parse(folder));
    }
    void imageAttachments() {
        QTemporaryDir dir(temporaryName());
        QVERIFY(dir.isValid());
        const auto path = dir.filePath(QStringLiteral("样图.png"));
        QImage image(1536, 768, QImage::Format_RGB32);
        image.fill(QColor("#357fce"));
        image.setText("Comment", "fixture-only metadata");
        QVERIFY(image.save(path));
        const auto bytes = readBytes(path);
        const auto first = Files::scan(path, newId());
        QVERIFY(first);
        QVERIFY(!first.value.thumb.isEmpty() && first.value.thumb.size() <= 16384);
        QVERIFY(!first.value.thumb.contains("fixture-only"));
        const auto decoded = QImage::fromData(first.value.thumb, "JPEG");
        QCOMPARE(decoded.size(), QSize(384, 192));
        auto wire = first.value.toJson();
        const auto incoming = Files::parse(wire);
        QVERIFY(incoming);
        QCOMPARE(incoming.value.thumb, first.value.thumb);
        QVERIFY(Files::inlineThumbnail(incoming.value).startsWith("data:image/jpeg;base64,"));
        QCOMPARE(Files::verifiedImage(path, incoming.value).value, bytes);
        QByteArray changed = bytes;
        changed[changed.size() / 2] ^= 1;
        QVERIFY(writeBytes(path, changed));
        QVERIFY(!Files::verifiedImage(path, incoming.value));
        for (const QString &bad : {QStringLiteral("https://example.invalid/no-image"), QString(22000, 'A'),
                                   QStringLiteral("/9j/+Q=="), QStringLiteral("AA==")}) {
            wire["thumb"] = bad;
            const auto legacy = Files::parse(wire);
            QVERIFY(legacy);
            QVERIFY(Files::inlineThumbnail(legacy.value).isEmpty());
        }
        wire.remove("thumb");
        const auto legacy = Files::parse(wire);
        QVERIFY(legacy && Files::inlineThumbnail(legacy.value).isEmpty());
        const auto other = dir.filePath("report.exe");
        QVERIFY(writeBytes(other, bytes));
        const auto file = Files::scan(other, newId());
        QVERIFY(file && file.value.thumb.isEmpty());
        QVERIFY(!Files::verifiedImage(other, file.value));
        const auto folder = Files::scan(dir.path(), newId());
        QVERIFY(folder && folder.value.folder() && folder.value.thumb.isEmpty());
    }
    void sparseBoundary() {
        QTemporaryDir dir(temporaryName());
        QVERIFY(dir.isValid());
        constexpr qint64 offset = qint64(1) << 32;
        const auto tail = randomBytes(17);
        const auto source = dir.filePath("sparse.img");
        QFile original(source);
        QVERIFY(original.open(QIODevice::WriteOnly));
#ifdef Q_OS_WIN
        const auto handle = reinterpret_cast<HANDLE>(_get_osfhandle(original.handle()));
        DWORD returned = 0;
        if (handle == INVALID_HANDLE_VALUE || !DeviceIoControl(handle, FSCTL_SET_SPARSE,
              nullptr, 0, nullptr, 0, &returned, nullptr))
            QSKIP("The test volume does not support sparse files");
#endif
        QVERIFY(original.seek(offset));
        QCOMPARE(original.write(tail), tail.size());
        original.close();
        QCOMPARE(QFileInfo(source).size(), offset + tail.size());
        auto parsed = Files::parse(fakeRoot("sparse.img", offset + tail.size()));
        QVERIFY(parsed);
        auto &manifest = parsed.value;
        manifest.chunkHashes.resize(manifest.count());
        manifest.chunkHashes[1024] = sha256(tail);
        const auto box = Files::readEncrypted(manifest, source, 1024);
        QVERIFY2(box, qPrintable(box.error));
        const auto opened = decrypt(box.value, manifest.aad(1024), manifest.key);
        QVERIFY(opened);
        QCOMPARE(opened.value, tail);
        QVERIFY(!decrypt(box.value, manifest.aad(0), manifest.key));
        QVERIFY(Files::saveChunk(manifest, dir.filePath("cache"), 1024, box.value, sha256(box.value).toHex()).isEmpty());
        QVERIFY(original.open(QIODevice::ReadWrite));
        QVERIFY(original.seek(offset));
        QCOMPARE(original.write(QByteArray(17, 'x')), 17);
        original.close();
        QVERIFY(!Files::readEncrypted(manifest, source, 1024));
    }
    void directoryRoundTrip() {
        QTemporaryDir dir(temporaryName());
        QVERIFY(dir.isValid());
        const auto source = dir.filePath("from/archive");
        const auto target = dir.filePath("to");
        const auto id = newId(), cache = dir.filePath("cache/" + id);
        QVERIFY(QDir().mkpath(source + "/inner/empty"));
        const auto data = randomBytes(int(Files::chunkSize) + 340);
        QVERIFY(writeBytes(source + "/a.bin", data));
        QVERIFY(writeBytes(source + "/inner/b.txt", "hello"));
        QVERIFY(writeBytes(source + "/inner/zero.txt", {}));
        const auto scanned = Files::scan(source, id);
        QVERIFY2(scanned, qPrintable(scanned.error));
        const auto &m = scanned.value;
        QCOMPARE(m.count(), 2);
        QCOMPARE(m.entries.size(), 6);
        QVERIFY(!m.toJson().contains("_hashes"));
        const auto inbound = Files::parse(m.toJson());
        QVERIFY(inbound);
        const auto last = Files::readEncrypted(m, source, 1);
        QVERIFY(last);
        QVERIFY(Files::saveChunk(inbound.value, cache, 1, last.value, sha256(last.value).toHex()).isEmpty());
        QCOMPARE(Files::available(inbound.value, cache).value, QList<int>{1});
        QVERIFY(!Files::publish(inbound.value, cache, target));
        QVERIFY(!QFileInfo::exists(target + "/archive"));
        const auto first = Files::readEncrypted(m, source, 0);
        QVERIFY(first);
        auto corrupt = first.value;
        corrupt[101] = char(corrupt[101] ^ 1);
        QVERIFY(!Files::saveChunk(m, cache, 0, corrupt, sha256(corrupt).toHex()).isEmpty());
        QVERIFY(!Files::saveChunk(m, cache, 0, first.value, "invalid").isEmpty());
        QVERIFY(Files::saveChunk(m, cache, 0, first.value, sha256(first.value).toHex()).isEmpty());
        auto wrong = inbound.value;
        for (auto &e : wrong.entries) if (!e.dir) e.hash = QByteArray(64, '0');
        QVERIFY(!Files::publish(wrong, cache, target));
        const auto saved = Files::publish(inbound.value, cache, target);
        QVERIFY2(saved, qPrintable(saved.error));
        QVERIFY(readBytes(saved.value + "/a.bin") == data);
        QCOMPARE(readBytes(saved.value + "/inner/b.txt"), QByteArray("hello"));
        QVERIFY(QFileInfo(saved.value + "/inner/empty").isDir());
        QVERIFY(QFileInfo(saved.value + "/inner/zero.txt").isFile());
        const auto copy = Files::publish(inbound.value, cache, target);
        QVERIFY(copy);
        QVERIFY(saved.value != copy.value);
        QVERIFY(writeBytes(source + "/a.bin", QByteArray(data.size(), 'x')));
        QVERIFY(!Files::readEncrypted(m, source, 0));
        Files::cleanCache(cache, m.count());
        QVERIFY(!QFileInfo::exists(cache));
    }
    void zeroLengthFile() {
        QTemporaryDir dir(temporaryName());
        const auto source = dir.filePath("nothing.txt");
        QVERIFY(writeBytes(source, {}));
        const auto scanned = Files::scan(source, newId());
        QVERIFY(scanned);
        QCOMPARE(scanned.value.count(), 0);
        const auto result = Files::publish(scanned.value, dir.filePath("empty"), dir.path());
        QVERIFY(result);
        QVERIFY(result.value != source);
        QCOMPARE(QFileInfo(result.value).size(), 0);
    }
    void remoteFrames() { frameChecks(); }
    void remoteVideo() { videoChecks(); }
    void remotePatches() { patchChecks(); }
#ifdef PADESK_HAS_RTC
    void remoteHome() { homeLoopbackChecks(); }
#endif
    void remoteInput() { inputChecks(); }
    void remoteSignals() { secureSignalChecks(); }
    void qmlLaunch() {
        QTemporaryDir dir(temporaryName());
        Desk desk(dir.path());
        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&warnings](const QList<QQmlError> &list) {
            for (const auto &error : list) warnings.append(error.toString());
        });
        engine.addImageProvider("padesk-remote", desk.remote()->createProvider());
        engine.rootContext()->setContextProperty("desk", &desk);
        engine.load(QUrl("qrc:/qml/Main.qml"));
        QVERIFY2(engine.rootObjects().size() == 1, qPrintable(warnings.join('\n')));
        QCOMPARE(engine.rootObjects().first()->objectName(), QString("paDeskWindow"));
        QTest::qWait(120);
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }
    void qmlStorage() {
        QTemporaryDir dir(temporaryName());
        QVERIFY(dir.isValid());
        Desk desk(dir.path());
        QStringList warnings;
        QQmlApplicationEngine engine;
        connect(&engine,&QQmlEngine::warnings,this,[&warnings](const QList<QQmlError> &list) {
            for (const auto &error : list) warnings.append(error.toString());
        });
        engine.rootContext()->setContextProperty("desk",&desk);
        QQmlComponent panel(&engine);
        panel.setData(R"QML(import QtQuick
import QtQuick.Controls.Basic
ApplicationWindow {
    width: 340; height: 320; visible: true
    StorageSheet { id: storage }
    SecuritySheet { id: security }
    function local() { storage.open() }
    function cloud() { storage.cloud = true }
    function list() { storage.records.open() }
    function account() { storage.records.close(); storage.close(); security.open() }
})QML",QUrl("qrc:/qml/StorageTest.qml"));
        std::unique_ptr<QObject> window(panel.create());
        QVERIFY2(window,qPrintable(panel.errorString()));
        for (const auto *method : {"local","cloud","list","account"}) {
            QVERIFY(QMetaObject::invokeMethod(window.get(),method));
            QTest::qWait(40);
            for (const auto size : {QSize(312,260),QSize(390,582),QSize(1060,736)}) {
                window->setProperty("width",size.width());
                window->setProperty("height",size.height());
                QTest::qWait(25);
            }
        }
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    }
    void isolatedPaCore() { runCore(Scenario::Desktop); }
    void smallFileFallback() { runCore(Scenario::Fallback); }
    void accountRecovery() { runCore(Scenario::Account); }
    void legacyAccountUpgrade() { runCore(Scenario::Legacy); }
#ifdef Q_OS_WIN
    void savedLogin() { runCore(Scenario::Login); }
#endif
};

void DesktopTests::runCore(Scenario scenario) {
    const auto executable = qEnvironmentVariable("PADESK_TEST_CORE");
    if (executable.isEmpty()) QSKIP("Set PADESK_TEST_CORE to an isolated PaCore executable for E2E tests.");
    QVERIFY(QFileInfo(executable).isFile());
    QTemporaryDir dir(temporaryName());
    QVERIFY(dir.isValid());
    QTcpServer freePort;
    QVERIFY(freePort.listen(QHostAddress::LocalHost, 0));
    const auto address = "127.0.0.1:" + QString::number(freePort.serverPort());
    const auto origin = "http://" + address;
    freePort.close();
    const auto bootstrap = QString::fromLatin1(randomBytes(24).toHex());
    const auto password = QString::fromLatin1(randomBytes(24).toHex());
    TestCore core;
    QProcessEnvironment environment;
    for (const auto *name : {"SystemRoot", "PATH", "TEMP", "TMP", "LD_LIBRARY_PATH"}) {
        if (qEnvironmentVariableIsSet(name)) environment.insert(name, qEnvironmentVariable(name));
    }
    environment.insert("PACORE_LISTEN", address);
    environment.insert("PACORE_DATA_DIR", dir.filePath("state"));
    environment.insert("PACORE_BOOTSTRAP_CODE", bootstrap);
    environment.insert("PACORE_FLOOR_BYTES", "1048576");
    if (scenario==Scenario::Legacy) environment.insert("PACORE_LOCAL_LEGACY_FIXTURE","1");
    core.child.setProcessEnvironment(environment);
    core.child.setWorkingDirectory(dir.path());
    core.child.setStandardErrorFile(QProcess::nullDevice());
    core.child.setStandardOutputFile(QProcess::nullDevice());
    core.child.start(executable, QStringList{});
    QVERIFY(core.child.waitForStarted(5000));
    QTcpSocket socket;
    auto available = [&] {
        socket.abort();
        socket.connectToHost("127.0.0.1", address.section(':', 1).toUShort());
        return socket.waitForConnected(150);
    };
    QTRY_VERIFY_WITH_TIMEOUT(available(), 10000);
    socket.abort();

    if (scenario==Scenario::Legacy) {
        // A one-off, loopback-only 0.2.7 fixture. This account has never
        // established an OPAQUE record before Desk logs in.
        const auto base=dir.filePath("previous");
        const QString user="old_user";
        const auto root=QDir(base).filePath("profiles/"+sha256(origin.toUtf8()+"\n"+user.toUtf8()).toHex());
        QVERIFY(QDir().mkpath(root));
        const auto path=QDir(root).filePath("device.bin");
        auto local=unlockProfile(path,password.toUtf8());
        QVERIFY(local);
        QVERIFY(saveProfile(path,local.value.wrapped).isEmpty());
        Api fixture;
        fixture.setServer(origin);
        QList<Response> replies;
        auto done=[&](Response r){ replies.append(std::move(r)); };
        const auto pub=QString::fromLatin1(local.value.identity.publicKey.toBase64());
        fixture.post("/auth/challenge",{{"public_key",pub}},done);
        QTRY_COMPARE_WITH_TIMEOUT(replies.size(),1,8000);
        const auto challenge=replies.takeFirst().json;
        if (challenge["opaque"].toInt()!=1) QSKIP("Needs an OPAQUE-capable test core");
        QVERIFY(challenge["required"]==false);
        auto proof=local.value.identity.prove(unbase64(challenge["box"].toString()));
        QVERIFY(proof);
#ifdef Q_OS_WIN
        const auto platform="windows";
#else
        const auto platform="linux";
#endif
        fixture.post("/auth/register",{{"username",user},{"code",bootstrap},{"name","old-client"},
            {"password",password},{"public_key",pub},{"platform",platform},{"challenge_id",challenge["id"]},
            {"proof",QString::fromLatin1(proof.value.toBase64())}},done);
        QTRY_COMPARE_WITH_TIMEOUT(replies.size(),1,8000);
        const auto id=replies.takeFirst().json["device"].toObject()["id"].toString();
        QVERIFY(isId(id));
        fixture.post("/auth/opaque/options",{{"username",user}},done);
        QTRY_COMPARE_WITH_TIMEOUT(replies.size(),1,8000);
        QVERIFY(replies.takeFirst().json["legacy_salt"].isString());
        Desk upgraded(base);
        RemoteHarness::install(upgraded.remote());
        upgraded.login(origin,user,password,"old-client");
        QTRY_VERIFY_WITH_TIMEOUT(upgraded.authenticated() && upgraded.driveReady(),15000);
        QCOMPARE(upgraded.deviceId(),id);
        QVERIFY(upgraded.canRecover());
        fixture.post("/auth/opaque/options",{{"username",user}},done);
        QTRY_COMPARE_WITH_TIMEOUT(replies.size(),1,8000);
        QVERIFY(replies.takeFirst().json["legacy_salt"].isNull());
        upgraded.logout();
        upgraded.login(origin,user,password,"old-client");
        QTRY_VERIFY_WITH_TIMEOUT(upgraded.authenticated() && upgraded.driveReady(),12000);
        QCOMPARE(upgraded.deviceId(),id);
        return;
    }

    if (scenario==Scenario::Login) {
        const auto base = dir.filePath("test-pc");
        const auto packet = QDir(base).filePath("login.bin"), ini = QDir(base).filePath("client.ini");
        const QString account = "login_demo";
        Desk owner(dir.filePath("owner"));
        RemoteHarness::install(owner.remote());
        owner.setAutoLogin(true);
        owner.setStartOnBoot(true);
        owner.registerAccount(origin, account, password, "primary", bootstrap);
        QTRY_VERIFY_WITH_TIMEOUT(owner.authenticated(), 10000);
        QVERIFY(!owner.rememberMe() && !owner.autoLogin() && !owner.startOnBoot());
        QVERIFY(!QFileInfo::exists(dir.filePath("owner/login.bin")));
        QString deviceId;
        {
            Desk pc(base);
            RemoteHarness::install(pc.remote());
            pc.setAutoLogin(true);
            pc.setStartOnBoot(true);
            pc.login(origin, account, password, "test-pc");
            QTRY_VERIFY_WITH_TIMEOUT(pc.pendingApproval(), 10000);
            QVERIFY(!QFileInfo::exists(packet) && !Startup::enabled(base) && !readBytes(ini).contains(account.toUtf8()));
            deviceId = pc.deviceId();
            owner.refresh();
            QTRY_COMPARE_WITH_TIMEOUT(owner.pendingDevices().size(), 1, 10000);
            owner.approveDevice(deviceId);
            QTRY_VERIFY_WITH_TIMEOUT(pc.authenticated(), 12000);
            QVERIFY(pc.hasSavedLogin(origin, account) && Startup::enabled(base));
            QVERIFY(!readBytes(packet).isEmpty() && !readBytes(packet).contains(password.toUtf8()));
            QVERIFY(!readBytes(ini).contains(password.toUtf8()));
        }
        {
            Desk pc(base);
            RemoteHarness::install(pc.remote());
            QVERIFY(pc.rememberMe() && pc.autoLogin() && pc.startOnBoot());
            pc.setStartOnBoot(false);
            QVERIFY(!pc.startOnBoot() && !Startup::enabled(base));
            QTRY_VERIFY_WITH_TIMEOUT(pc.authenticated(), 10000);
            QVERIFY(pc.deviceId() == deviceId && !pc.restoringLogin());
        }
        {
            Desk pc(base);
            RemoteHarness::install(pc.remote());
            pc.setAutoLogin(false);
            QVERIFY(pc.rememberMe() && !pc.autoLogin());
            const auto snapshot = readBytes(packet);
            QVERIFY(!pc.hasSavedLogin("http://127.0.0.1:1", account));
            QVERIFY(!pc.hasSavedLogin(origin, "someone_else"));
            pc.loginTargetChanged(origin, "someone_else");
            QVERIFY(!pc.rememberMe() && !pc.autoLogin());
            pc.loginTargetChanged(origin, account);
            QVERIFY(pc.hasSavedLogin(origin, account) && !pc.autoLogin());
            pc.login(origin, account, QString::fromLatin1(randomBytes(32).toHex()), "test-pc");
            QTRY_VERIFY_WITH_TIMEOUT(!pc.busy(), 10000);
            QVERIFY(!pc.authenticated() && !pc.errorText().isEmpty() && readBytes(packet) == snapshot);
            pc.login(origin, account, {}, "test-pc");
            QVERIFY(pc.restoringLogin());
            pc.cancelLogin();
            QTest::qWait(150);
            QVERIFY(!pc.restoringLogin() && !pc.authenticated() && !pc.busy());
            QVERIFY(pc.hasSavedLogin(origin, account) && readBytes(packet) == snapshot);
        }
        {
            Desk pc(base);
            RemoteHarness::install(pc.remote());
            QVERIFY(pc.rememberMe() && !pc.autoLogin());
            pc.login(origin, account, {}, "test-pc");
            QTRY_VERIFY_WITH_TIMEOUT(pc.authenticated(), 10000);
            QVERIFY(pc.deviceId() == deviceId);
            pc.logout();
            QVERIFY(!pc.rememberMe() && !pc.autoLogin() && !QFileInfo::exists(packet));
            QVERIFY(!readBytes(ini).contains(account.toUtf8()));
            pc.setRememberMe(true);
            pc.login(origin, account, password, "test-pc");
            QTRY_VERIFY_WITH_TIMEOUT(pc.authenticated(), 10000);
            QVERIFY(pc.deviceId() == deviceId && pc.hasSavedLogin(origin, account));
        }
        {
            Desk pc(base);
            RemoteHarness::install(pc.remote());
            pc.setRememberMe(false);
            QVERIFY(!QFileInfo::exists(packet) && !pc.hasSavedLogin(origin, account));
            pc.setAutoLogin(true);
            pc.login(origin, account, password, "test-pc");
            QTRY_VERIFY_WITH_TIMEOUT(pc.authenticated(), 10000);
        }
        QTRY_VERIFY_WITH_TIMEOUT(owner.devices().size() == 1, 10000);
        owner.revokeDevice(deviceId);
        QTRY_VERIFY_WITH_TIMEOUT(owner.devices().isEmpty(), 10000);
        Desk revoked(base);
        RemoteHarness::install(revoked.remote());
        QTRY_VERIFY_WITH_TIMEOUT(!revoked.hasSavedLogin(origin, account), 10000);
        QVERIFY(!revoked.authenticated() && !revoked.busy() && !QFileInfo::exists(packet));
        owner.logout();
        const auto primary = dir.filePath("owner");
        {
            Desk pc(primary);
            RemoteHarness::install(pc.remote());
            pc.setAutoLogin(true);
            pc.login(origin, account, password, "primary");
            QTRY_VERIFY_WITH_TIMEOUT(pc.authenticated(), 10000);
            QVERIFY(pc.hasSavedLogin(origin, account));
        }
        const auto profile = sha256(origin.toUtf8() + "\n" + account.toUtf8()).toHex();
        const auto key = QDir(primary).filePath("profiles/" + QString::fromLatin1(profile) + "/device.bin");
        const auto original = readBytes(key);
        QVERIFY(!original.isEmpty() && writeBytes(key, randomBytes(192)));
        {
            Desk changed(primary);
            RemoteHarness::install(changed.remote());
            QVERIFY(!changed.rememberMe() && !changed.autoLogin() && !changed.hasSavedLogin(origin, account));
        }
        QVERIFY(writeBytes(key, original));
        core.child.kill();
        QVERIFY(core.child.waitForFinished(5000));
        Desk offline(primary);
        RemoteHarness::install(offline.remote());
        int attempts = 0;
        connect(&offline, &Desk::loginOptionsChanged, &offline, [&] {
            if (offline.restoringLogin()) ++attempts;
        });
        QTRY_COMPARE_WITH_TIMEOUT(attempts, 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!offline.busy() && !offline.restoringLogin(), 12000);
        QTest::qWait(2200);
        QVERIFY(attempts == 1 && !offline.authenticated() && offline.hasSavedLogin(origin, account));
        // The same isolated server comes back after a gateway outage. Only anonymous
        // health checks are allowed until this launch verifies the saved identity again.
        int checks = 0, validations = 0;
        QPointer<QTcpSocket> ready;
        QTcpServer gateway;
        QVERIFY(gateway.listen(QHostAddress::LocalHost, address.section(':', 1).toUShort()));
        gatewayRequests(gateway, [&](QTcpSocket *s, QByteArray line, bool auth) {
            if (line.startsWith("GET /v1/auth/me ")) {
                QVERIFY(auth);
                ++validations;
                gatewayRespond(s, 530, "error code: 1033\n");
                return;
            }
            QVERIFY(line.startsWith("GET /v1/health ") && !auth);
            if (++checks == 1) gatewayRespond(s, 200, R"({"ok":true,"version":1,"upgrading":true})");
            else ready = s;
        });
        {
            Desk cancelled(primary);
            RemoteHarness::install(cancelled.remote());
            QTRY_VERIFY_WITH_TIMEOUT(cancelled.errorText().contains("1033"), 5000);
            QVERIFY(cancelled.restoringLogin() && !cancelled.online());
            cancelled.cancelLogin();
            QVERIFY(!cancelled.busy() && cancelled.hasSavedLogin(origin, account));
            cancelled.login(origin, account, {}, "primary");
            QTRY_VERIFY_WITH_TIMEOUT(!cancelled.busy() && cancelled.errorText().contains("1033"), 5000);
            QTest::qWait(4500);
            QVERIFY(validations == 2 && checks == 0 && !cancelled.authenticated());
        }
        {
            Desk recovering(primary);
            RemoteHarness::install(recovering.remote());
            QTRY_VERIFY_WITH_TIMEOUT(recovering.restoringLogin() && recovering.errorText().contains("1033"), 5000);
            QTRY_VERIFY_WITH_TIMEOUT(!ready.isNull(), 16000);
            QVERIFY(validations == 3 && checks == 2 && !recovering.authenticated());
            gateway.close();
            core.child.start(executable, QStringList{});
            QVERIFY(core.child.waitForStarted(3000));
            QTRY_VERIFY_WITH_TIMEOUT(available(), 3000);
            socket.abort();
            QVERIFY(ready);
            gatewayRespond(ready, 200, R"({"ok":true,"version":1})");
            QTRY_VERIFY_WITH_TIMEOUT(recovering.authenticated(), 8000);
            QVERIFY(!recovering.restoringLogin() && recovering.errorText().isEmpty());
            QVERIFY(recovering.hasSavedLogin(origin, account) && recovering.online());
        }
        offline.setAutoLogin(false);
        QVERIFY(offline.rememberMe() && !offline.autoLogin());
        return;
    }

    Desk alice(dir.filePath("alice")), tablet(dir.filePath("tablet")), friendPc(dir.filePath("other"));
    // Replace any native capture and input implementation before either account is created.
    auto virtualHost = RemoteHarness::install(tablet.remote());
    RemoteHarness::install(alice.remote());
    RemoteHarness::install(friendPc.remote());
    alice.registerAccount(origin, "owner_demo", password, "private-a", bootstrap);
    QTRY_VERIFY_WITH_TIMEOUT(alice.authenticated(), 10000);
    QVERIFY(alice.owner());
    const auto originalId = alice.deviceId();
    QCOMPARE(alice.serverUrl(), origin);
    if (scenario==Scenario::Fallback) {
        QTRY_VERIFY_WITH_TIMEOUT(alice.driveReady(),12000);
        TransferHarness::fallback(alice,dir);
        return;
    }
    tablet.login(origin, "owner_demo", password, "trusted-b");
    QTRY_VERIFY_WITH_TIMEOUT(tablet.pendingApproval(), 10000);
    QVERIFY(!tablet.authenticated());
    alice.refresh();
    QTRY_COMPARE_WITH_TIMEOUT(alice.pendingDevices().size(), 1, 10000);
    const auto pending = alice.pendingDevices().first().toMap();
    QCOMPARE(pending["fingerprint"].toString(), tablet.fingerprint());
    alice.approveDevice(pending["id"].toString());
    QTRY_VERIFY_WITH_TIMEOUT(tablet.authenticated(), 12000);
    QTRY_COMPARE_WITH_TIMEOUT(alice.devices().size(), 1, 10000);
    QTRY_COMPARE_WITH_TIMEOUT(tablet.devices().size(), 1, 10000);
    alice.selectDevice(tablet.deviceId());
    tablet.selectDevice(alice.deviceId());
    if (scenario==Scenario::Account) {
        if (!alice.canRecover()) QSKIP("Needs an OPAQUE-capable isolated PaCore");
        QTRY_VERIFY_WITH_TIMEOUT(alice.driveReady() && tablet.driveReady(),12000);
        const auto original = tablet.deviceId();
        alice.logoutDevice(original);
        QTRY_VERIFY_WITH_TIMEOUT(!tablet.authenticated(),12000);
        QCOMPARE(alice.devices().size(),1);
        tablet.login(origin,"owner_demo",password,"trusted-b");
        QTRY_VERIFY_WITH_TIMEOUT(tablet.authenticated() && tablet.driveReady(),12000);
        QCOMPARE(tablet.deviceId(),original);
        const auto next = QString::fromLatin1(randomBytes(24).toHex());
        QSignalSpy changed(&alice,&Desk::passwordChanged);
        alice.changePassword("wrong-password-local",next);
        QTRY_VERIFY_WITH_TIMEOUT(!alice.busy(),8000);
        QVERIFY(changed.isEmpty() && !alice.errorText().isEmpty());
        alice.changePassword(password,next);
        QTRY_COMPARE_WITH_TIMEOUT(changed.size(),1,12000);
        QTRY_VERIFY_WITH_TIMEOUT(!tablet.authenticated(),12000);
        tablet.login(origin,"owner_demo",next,"trusted-b");
        QTRY_VERIFY_WITH_TIMEOUT(!tablet.busy() && tablet.localLocked(),6000);
        tablet.loginAfterChange(origin,"owner_demo",next,"trusted-b",password);
        QTRY_VERIFY_WITH_TIMEOUT(tablet.authenticated() && tablet.driveReady(),12000);
        QCOMPARE(tablet.deviceId(),original);
        const auto standalone = dir.filePath("rotate.dat");
        const auto sample = randomBytes(31000);
        QVERIFY(writeBytes(standalone,sample));
        tablet.uploadLibraryUrls({QUrl::fromLocalFile(standalone)});
        QTRY_COMPARE_WITH_TIMEOUT(findRow(tablet.transfers(),"fileName","rotate.dat")["state"].toString(),QString("hosted"),12000);
        const auto fid=findRow(tablet.transfers(),"fileName","rotate.dat")["id"].toString();
        alice.revokeDevice(original);
        QTRY_VERIFY_WITH_TIMEOUT(alice.devices().isEmpty() && !tablet.authenticated(),12000);
        alice.logout();
        alice.login(origin,"owner_demo",next,"private-a");
        QTRY_VERIFY_WITH_TIMEOUT(alice.driveReady(),12000);
        alice.refreshDrive();
        QTRY_VERIFY_WITH_TIMEOUT(findRow(alice.library(),"id",fid)["canDownload"].toBool(),12000);
        alice.downloadLibrary(fid);
        QTRY_COMPARE_WITH_TIMEOUT(findRow(alice.transfers(),"id",fid)["state"].toString(),QString("saved"),15000);
        QCOMPARE(readBytes(findRow(alice.transfers(),"id",fid)["localPath"].toString()),sample);
        QSignalSpy emergency(&alice,&Desk::emergencyCode);
        alice.createRecoveryCode();
        QTRY_COMPARE_WITH_TIMEOUT(emergency.size(),1,10000);
        const auto code = emergency.takeFirst().first().toString();
        QVERIFY(!code.isEmpty());
        Desk replacement(dir.filePath("replacement"));
        RemoteHarness::install(replacement.remote());
        replacement.login(origin,"owner_demo",next,"recovery-c");
        QTRY_VERIFY_WITH_TIMEOUT(replacement.pendingApproval(),10000);
        replacement.requestRecovery(code);
        QTRY_VERIFY_WITH_TIMEOUT(!replacement.pendingApproval(),10000);
        QTRY_VERIFY_WITH_TIMEOUT(!alice.authenticated(),10000);
        replacement.login(origin,"owner_demo",next,"recovery-c");
        QTRY_VERIFY_WITH_TIMEOUT(replacement.authenticated() && replacement.driveReady(),12000);
        replacement.refreshDrive();
        QTRY_VERIFY_WITH_TIMEOUT(findRow(replacement.library(),"id",fid)["canDownload"].toBool(),12000);
        replacement.downloadLibrary(fid);
        QTRY_COMPARE_WITH_TIMEOUT(findRow(replacement.transfers(),"id",fid)["state"].toString(),QString("saved"),15000);
        QCOMPARE(readBytes(findRow(replacement.transfers(),"id",fid)["localPath"].toString()),sample);
        replacement.createMemberInvite();
        QTRY_VERIFY_WITH_TIMEOUT(!replacement.inviteCode().isEmpty(),8000);
        friendPc.registerAccount(origin,"member_demo",password,"old-member",replacement.inviteCode());
        QTRY_VERIFY_WITH_TIMEOUT(friendPc.driveReady() && !friendPc.owner(),12000);
        Desk applicant(dir.filePath("applicant"));
        RemoteHarness::install(applicant.remote());
        applicant.login(origin,"member_demo",password,"replacement-member");
        QTRY_VERIFY_WITH_TIMEOUT(applicant.pendingApproval() && !applicant.recoveryState().isEmpty(),12000);
        applicant.requestRecovery({});
        QTRY_COMPARE_WITH_TIMEOUT(applicant.recoveryState(),QString("pending"),10000);
        replacement.refreshRecovery();
        QTRY_COMPARE_WITH_TIMEOUT(replacement.recoveries().size(),1,8000);
        const auto claim=replacement.recoveries().first().toMap();
        QCOMPARE(claim["fingerprint"].toString(),applicant.fingerprint());
        replacement.decideRecovery(claim["id"].toString(),true);
        QTRY_VERIFY_WITH_TIMEOUT(!friendPc.authenticated() && !applicant.pendingApproval(),12000);
        applicant.login(origin,"member_demo",password,"replacement-member");
        QTRY_VERIFY_WITH_TIMEOUT(applicant.authenticated() && applicant.driveReady(),12000);
        QVERIFY(!applicant.owner());
        return;
    }
#ifdef PADESK_HAS_RTC
    remoteRoundTrip(alice, tablet, virtualHost);
    if (QTest::currentTestFailed()) return;
#endif
    alice.sendText(QStringLiteral("离线互传与聊天"));
    QTRY_VERIFY_WITH_TIMEOUT(!findRow(tablet.messages(), "text", QStringLiteral("离线互传与聊天")).isEmpty(), 12000);
    const auto sent = findRow(tablet.messages(), "text", QStringLiteral("离线互传与聊天"));
    QVERIFY(!sent["mine"].toBool());
    tablet.reply(sent["id"].toString(), "reply");
    QTRY_VERIFY_WITH_TIMEOUT(!findRow(alice.messages(), "text", "reply").isEmpty(), 12000);
    QCOMPARE(findRow(alice.messages(), "text", "reply")["replyTo"].toString(), sent["id"].toString());
    tablet.searchMessages("not-present");
    QVERIFY(tablet.messages().isEmpty());
    tablet.searchMessages("");
    QVERIFY(!tablet.messages().isEmpty());
    alice.pinDevice(tablet.deviceId(), true);
    QTRY_VERIFY_WITH_TIMEOUT(alice.selectedDevice()["pinned"].toBool(), 10000);

    const auto source = dir.filePath("parcel");
    QVERIFY(QDir().mkpath(source + "/empty"));
    const QByteArray original = randomBytes(int(Files::chunkSize * 2 + 443));
    QVERIFY(writeBytes(source + "/bytes.bin", original));
    QVERIFY(writeBytes(source + "/note.txt", QByteArrayLiteral("private note")));
    const auto tabletId = tablet.deviceId();
    tablet.logout(); // offline recipient
    QTest::qWait(100);
    alice.sendFilesTo({QUrl::fromLocalFile(source)}, tabletId);
    QTRY_VERIFY_WITH_TIMEOUT(!alice.transfers().isEmpty(), 5000);
    const auto taskId = alice.transfers().first().toMap()["id"].toString();
    const auto messageId = alice.transfers().first().toMap()["messageId"].toString();
    QVERIFY(isId(taskId) && isId(messageId));
    QTRY_COMPARE_WITH_TIMEOUT(findRow(alice.transfers(), "id", taskId)["state"].toString(), QString("hosted"), 25000);
    QTRY_VERIFY_WITH_TIMEOUT(alice.usedBytes() >= original.size(), 10000);
    alice.logout(); // sender now offline
    tablet.login(origin, "owner_demo", password, "trusted-b");
    QTRY_VERIFY_WITH_TIMEOUT(tablet.authenticated(), 10000);
    QCOMPARE(tablet.deviceId(), tabletId);
    QTRY_VERIFY_WITH_TIMEOUT(!findRow(tablet.messages(), "id", messageId).isEmpty(), 12000);
    QCOMPARE(findRow(tablet.messages(), "id", messageId)["state"].toString(), QString("received"));
    tablet.download(messageId);
    tablet.pauseTransfer(taskId);
    QTRY_COMPARE_WITH_TIMEOUT(findRow(tablet.transfers(), "id", taskId)["state"].toString(), QString("paused"), 5000);
    tablet.logout();
    tablet.login(origin, "owner_demo", password, "trusted-b");
    QTRY_VERIFY_WITH_TIMEOUT(tablet.authenticated(), 10000);
    QTRY_COMPARE_WITH_TIMEOUT(findRow(tablet.transfers(), "id", taskId)["state"].toString(), QString("paused"), 5000);
    tablet.resumeTransfer(taskId);
    QTRY_COMPARE_WITH_TIMEOUT(findRow(tablet.transfers(), "id", taskId)["state"].toString(), QString("saved"), 25000);
    const auto path = findRow(tablet.transfers(), "id", taskId)["localPath"].toString();
    QVERIFY(QFileInfo(path + "/empty").isDir());
    QVERIFY(readBytes(path + "/bytes.bin") == original);
    QCOMPARE(readBytes(path + "/note.txt"), QByteArray("private note"));

    alice.login(origin, "owner_demo", password, "private-a");
    QTRY_VERIFY_WITH_TIMEOUT(alice.authenticated(), 10000);
    QCOMPARE(alice.deviceId(), originalId);
    cloudRoundTrip(alice, tablet, dir.path(), taskId);
    if (QTest::currentTestFailed()) return;
    alice.createMemberInvite();
    QTRY_VERIFY_WITH_TIMEOUT(!alice.inviteCode().isEmpty(), 10000);
    friendPc.registerAccount(origin, "remote_friend", password, "friend-pc", alice.inviteCode());
    QTRY_VERIFY_WITH_TIMEOUT(friendPc.authenticated(), 10000);
    QVERIFY(!friendPc.owner());
    QVERIFY(friendPc.devices().isEmpty());
    alice.createInvite();
    QTRY_COMPARE_WITH_TIMEOUT(alice.inviteKind(), QString("contact"), 10000);
    friendPc.acceptInvite(alice.inviteCode());
    QTRY_COMPARE_WITH_TIMEOUT(friendPc.devices().size(), 2, 10000);
    QTRY_COMPARE_WITH_TIMEOUT(alice.devices().size(), 2, 12000);
    QTRY_COMPARE_WITH_TIMEOUT(tablet.devices().size(), 2, 12000);
    QVERIFY(alice.accountFriends() && tablet.accountFriends() && friendPc.accountFriends());
    const auto contact = findRow(tablet.devices(), "id", friendPc.deviceId());
    QVERIFY(contact["accountFriend"].toBool());
    QVERIFY(!contact["directAllowed"].toBool() && !contact["directRequested"].toBool());
    QVERIFY(!findRow(alice.devices(), "id", tablet.deviceId())["accountFriend"].toBool());
    friendPc.selectDevice(alice.deviceId());
    alice.remote()->request(friendPc.deviceId(), true);
    QCOMPARE(alice.remote()->state(), QString("idle"));
    alice.clearError();
    alice.forward(sent["id"].toString(), friendPc.deviceId());
    QTRY_VERIFY_WITH_TIMEOUT(!findRow(friendPc.messages(), "text", QStringLiteral("离线互传与聊天")).isEmpty(), 12000);
    if (alice.historySync()) {
        qInfo("Running account-history transport, storage and backup checks");
        QTRY_VERIFY_WITH_TIMEOUT(friendPc.driveReady() && tablet.driveReady() && alice.driveReady(),12000);
        alice.selectDevice(friendPc.deviceId());
        tablet.selectDevice(friendPc.deviceId());
        const auto forwarded = findRow(friendPc.messages(),"text",QStringLiteral("离线互传与聊天"))["id"].toString();
        QTRY_VERIFY_WITH_TIMEOUT(findRow(tablet.messages(),"id",forwarded)["mine"].toBool(),12000);
        QTRY_VERIFY_WITH_TIMEOUT(findRow(tablet.messages(),"id",forwarded)["archived"].toBool(),12000);
        const QString incoming = "other-device-incoming";
        friendPc.sendText(incoming);
        QTRY_VERIFY_WITH_TIMEOUT(!findRow(tablet.messages(),"text",incoming).isEmpty(),12000);
        const auto received = findRow(tablet.messages(),"text",incoming);
        QVERIFY(!received["mine"].toBool());
        const auto reply = received["id"].toString();
        QVERIFY(isId(reply));
        QTRY_VERIFY_WITH_TIMEOUT(alice.historyBytes()>0,12000);
        const auto file = dir.filePath("from-other.dat");
        const auto payload = randomBytes(3400);
        QVERIFY(writeBytes(file,payload));
        friendPc.sendFilesTo({QUrl::fromLocalFile(file)},alice.deviceId());
        QTRY_VERIFY_WITH_TIMEOUT(!findRow(tablet.messages(),"fileName","from-other.dat").isEmpty(),18000);
        const auto item = findRow(tablet.messages(),"fileName","from-other.dat");
        const auto fid = item["transferId"].toString();
        if (friendPc.transferOffers()) {
            QTRY_VERIFY_WITH_TIMEOUT(findRow(friendPc.transfers(),"id",fid)["canCloud"].toBool(),5000);
            QCOMPARE(findRow(friendPc.transfers(),"id",fid)["state"].toString(),QString("waiting"));
            QVERIFY(findRow(tablet.transfers(),"id",fid).isEmpty());
            friendPc.sendImmediately(fid);
            QTRY_COMPARE_WITH_TIMEOUT(findRow(friendPc.transfers(),"id",fid)["state"].toString(),QString("hosted"),12000);
            QVERIFY(findRow(alice.transfers(),"id",fid).isEmpty());
        }
        tablet.download(item["id"].toString());
        QTRY_COMPARE_WITH_TIMEOUT(findRow(tablet.transfers(),"id",fid)["state"].toString(),QString("saved"),15000);
        QCOMPARE(readBytes(findRow(tablet.transfers(),"id",fid)["localPath"].toString()),payload);
        const auto backup = dir.filePath("archive.padesk-backup");
        tablet.exportBackup(backup);
        QTRY_VERIFY_WITH_TIMEOUT(!tablet.storageBusy() && QFileInfo::exists(backup),10000);
        const auto data=readBytes(backup);
        QVERIFY(!data.contains(incoming.toUtf8()) && !data.contains("from-other.dat"));
        const auto broken = dir.filePath("bad.padesk-backup");
        QVERIFY(writeBytes(broken,data.left(data.size()-10)));
        tablet.clearError();
        tablet.importBackup(broken);
        QVERIFY(!tablet.errorText().isEmpty());
        tablet.clearError();
        tablet.importBackup(backup);
        QVERIFY2(tablet.errorText().isEmpty(),qPrintable(tablet.errorText()));
        friendPc.clearError();
        friendPc.importBackup(backup);
        QVERIFY(!friendPc.errorText().isEmpty());
        friendPc.clearError();
        QSignalSpy confirmation(&tablet,&Desk::storageConfirmation);
        tablet.previewStorage("cleanup",{reply},0,false);
        QTRY_COMPARE_WITH_TIMEOUT(confirmation.size(),1,8000);
        tablet.confirmStorage();
        QTRY_VERIFY_WITH_TIMEOUT(!tablet.storageBusy(),8000);
        QTRY_VERIFY_WITH_TIMEOUT(!findRow(tablet.messages(),"id",reply)["archived"].toBool(),10000);
        QCOMPARE(findRow(tablet.messages(),"id",reply)["text"].toString(),incoming);
        tablet.previewStorage("quota",{},2000000,false);
        QTRY_COMPARE_WITH_TIMEOUT(confirmation.size(),2,8000);
        tablet.confirmStorage();
        QTRY_COMPARE_WITH_TIMEOUT(tablet.storage()["chat_quota_bytes"].toLongLong(),2000000,8000);
        QTRY_VERIFY_WITH_TIMEOUT(!tablet.storageBusy(),8000);
        tablet.previewStorage("quota",{},0,true);
        QTRY_COMPARE_WITH_TIMEOUT(confirmation.size(),3,8000);
        tablet.confirmStorage();
        QTRY_VERIFY_WITH_TIMEOUT(!tablet.storage()["chat_custom"].toBool(),8000);
        friendPc.retract(reply);
        QTRY_VERIFY_WITH_TIMEOUT(findRow(tablet.messages(),"id",reply)["retracted"].toBool(),12000);
        tablet.importBackup(backup);
        QVERIFY(findRow(tablet.messages(),"id",reply)["retracted"].toBool());
        tablet.selectDevice(alice.deviceId());
#ifdef PADESK_HAS_RTC
        QTRY_VERIFY_WITH_TIMEOUT(findRow(tablet.devices(),"id",alice.deviceId())["capabilities"].toList().contains("history-direct-v1"),10000);
        const auto siblingOnly = QStringLiteral("only via sibling ") + QString(38000,QChar('x'));
        QVERIFY(alice.sendText(siblingOnly));
        QTRY_VERIFY_WITH_TIMEOUT(findRow(alice.messages(),"text",siblingOnly)["archived"].toBool(),12000);
        const auto siblingId = findRow(alice.messages(),"text",siblingOnly)["id"].toString();
        QVERIFY(isId(siblingId));
        QSignalSpy clean(&alice,&Desk::storageConfirmation);
        alice.previewStorage("cleanup",{siblingId},0,false);
        QTRY_COMPARE_WITH_TIMEOUT(clean.size(),1,8000);
        alice.confirmStorage();
        QTRY_VERIFY_WITH_TIMEOUT(!alice.storageBusy(),8000);
        QTRY_VERIFY_WITH_TIMEOUT(!findRow(alice.messages(),"id",siblingId)["archived"].toBool(),10000);
        tablet.loadStored(false,false,friendPc.deviceId());
        QVERIFY(findRow(tablet.storedMessages(),"id",siblingId).isEmpty());
        QSignalSpy signalsToAlice(&alice,&Desk::signalReceived);
        tablet.selectDevice(friendPc.deviceId());
        QTRY_VERIFY_WITH_TIMEOUT(!findRow(tablet.messages(),"id",siblingId).isEmpty(),10000);
        QVERIFY(!signalsToAlice.isEmpty());
        const auto sibling = findRow(tablet.messages(),"id",siblingId);
        QVERIFY(!sibling["archived"].toBool());
        QCOMPARE(sibling["text"].toString(),siblingOnly);
        tablet.selectDevice(alice.deviceId());
#endif
        TransferHarness::drafts(alice,friendPc,tablet,dir);
        if (QTest::currentTestFailed()) return;
        alice.selectDevice(tablet.deviceId());
    }
    alice.retract(sent["id"].toString());
    QTRY_VERIFY_WITH_TIMEOUT(findRow(tablet.messages(), "id", sent["id"].toString())["retracted"].toBool(), 12000);
    QSignalSpy preview(&alice, &Desk::cleanupReady);
    alice.deleteHosted(taskId);
    QTRY_COMPARE_WITH_TIMEOUT(preview.size(), 1, 10000);
    QCOMPARE(preview.first().first().toInt(), 1);
    alice.confirmCleanup();
    QTRY_COMPARE_WITH_TIMEOUT(findRow(alice.transfers(), "id", taskId)["state"].toString(), QString("deleted"), 10000);
    QVERIFY(readBytes(path + "/bytes.bin") == original);
    alice.renameContact(friendPc.accountId(), QStringLiteral("同学"));
    QTRY_COMPARE_WITH_TIMEOUT(findRow(alice.devices(), "id", friendPc.deviceId())["alias"].toString(), QStringLiteral("同学"), 10000);
    QTRY_COMPARE_WITH_TIMEOUT(findRow(tablet.devices(), "id", friendPc.deviceId())["alias"].toString(), QStringLiteral("同学"), 10000);
    QCOMPARE(findRow(alice.devices(), "id", friendPc.deviceId())["name"].toString(), QString("friend-pc"));
    QCOMPARE(findRow(friendPc.devices(), "id", alice.deviceId())["alias"].toString(), QString());
    alice.removeFriend(friendPc.accountId());
    QTRY_COMPARE_WITH_TIMEOUT(alice.devices().size(), 1, 10000);
    QTRY_COMPARE_WITH_TIMEOUT(tablet.devices().size(), 1, 10000);
    QTRY_VERIFY_WITH_TIMEOUT(friendPc.devices().isEmpty(), 10000);
    historyWindow(alice, tablet, origin, password);
    if (QTest::currentTestFailed()) return;
    alice.revokeDevice(tablet.deviceId());
    QTRY_VERIFY_WITH_TIMEOUT(alice.devices().isEmpty(), 10000);
    tablet.refresh();
    QTRY_VERIFY_WITH_TIMEOUT(!tablet.authenticated(), 10000);
}

int main(int argc, char **argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QT_QUICK_BACKEND", "software");
    QApplication app(argc, argv);
    QTemporaryDir settings(temporaryName());
    QCoreApplication::setOrganizationName("PaDeskTests");
    QCoreApplication::setApplicationName("PaDeskDesktopTests");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    DesktopTests suite;
    return QTest::qExec(&suite, argc, argv);
}
#include "test_desktop.moc"


