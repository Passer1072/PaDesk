#include "desk.h"
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlError>
#include <QSettings>
#include <QSqlQuery>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QtTest>
#include <sodium.h>
#include "rtc_loopback.h"
#include "remote_cases.h"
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

class DesktopTests : public QObject {
    Q_OBJECT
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
    void isolatedPaCore();
};

void DesktopTests::isolatedPaCore() {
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
    QTRY_COMPARE_WITH_TIMEOUT(friendPc.devices().size(), 1, 10000);
    QTRY_COMPARE_WITH_TIMEOUT(alice.devices().size(), 2, 12000);
    QCOMPARE(tablet.devices().size(), 1);
    alice.remote()->request(friendPc.deviceId(), true);
    QCOMPARE(alice.remote()->state(), QString("idle"));
    alice.clearError();
    alice.forward(sent["id"].toString(), friendPc.deviceId());
    QTRY_VERIFY_WITH_TIMEOUT(!findRow(friendPc.messages(), "text", QStringLiteral("离线互传与聊天")).isEmpty(), 12000);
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
    QCOMPARE(findRow(alice.devices(), "id", friendPc.deviceId())["name"].toString(), QString("friend-pc"));
    QCOMPARE(findRow(friendPc.devices(), "id", alice.deviceId())["alias"].toString(), QString());
    alice.removeFriend(friendPc.accountId());
    QTRY_COMPARE_WITH_TIMEOUT(alice.devices().size(), 1, 10000);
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


