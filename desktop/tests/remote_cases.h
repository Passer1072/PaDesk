#pragma once
#include "remote_harness.h"
#include <QtEndian>

namespace PaDesk {
inline void videoChecks() {
    const Screen::VideoProfile hd, small{1280, 60, 68}, large{2560, 60, 70}, legacy{1920, 30, 68};
    QCOMPARE(hd.width, 1920);
    QCOMPARE(hd.fps, 60);
    QCOMPARE(hd.atLevel(31).width, 1280);
    QCOMPARE(hd.atLevel(31).fps, 30);
    QCOMPARE(hd.atLevel(32).fps, 60);
    QCOMPARE(hd.atLevel(40).fps, 30);
    QCOMPARE(hd.atLevel(41).fps, 30);
    QCOMPARE(small.atLevel(41).fps, 60);
    QCOMPARE(hd.atLevel(42).fps, 60);
    QCOMPARE(large.atLevel(42).width, 1920);
    QCOMPARE(hd.atLevel(50).fps, 60);
    QCOMPARE(large.atLevel(50).fps, 40);
    QCOMPARE(large.atLevel(51).fps, 60);
    QCOMPARE(large.atLevel(51).width, 2560);
    QCOMPARE(legacy.atLevel(51).fps, 30);
    QVERIFY(!Screen::VideoProfile::supportsLevel(39));
    QVERIFY(!Screen::VideoProfile::supportsLevel(49));
    Screen::VideoPacer pace;
    qint64 now = 0;
    for (int i = 0; i < 120; ++i) {
        QCOMPARE(pace.begin(now, 60), 0);
        now += 17000000; // a slightly late frame should not cost a second 16.7 ms slot
        QCOMPARE(pace.delayMs(now), 0);
    }
    now += 120000000;
    QVERIFY(pace.begin(now, 60) >= 6);
    QVERIFY(pace.delayMs(now) >= 12); // no catch-up burst after a stall
    QCOMPARE(pace.begin(now, 30), 0);
    QCOMPARE(pace.delayMs(now), 33);
    pace = {};
    now = 0;
    for (int i = 0; i < 600; ++i) {
        QCOMPARE(pace.begin(now, 60), 0);
        now += 3000000;
        now += pace.delayMs(now) * 1000000LL;
    }
    QVERIFY(qAbs(now - 10000000000LL) <= 500000); // no accumulated millisecond rounding

    Screen::VideoFeedback feedback;
    now = 0;
    auto update = [&](int sent, int seen, int lost, int rtt = 320, int elapsed = 1000) {
        return feedback.report(now += elapsed, rtt, sent, seen, lost);
    };
    QVERIFY(!update(80, 0, 0));
    for (int i = 0; i < 12; ++i) QVERIFY(!update(60, 60, 0));
    for (int i = 0; i < 12; ++i) QVERIFY(!update(1, 0, 0));
    QVERIFY(!update(73, 51, 0)); // crossed reporting boundaries
    QVERIFY(!update(47, 69, 0));
    QCOMPARE(feedback.penalty(), 0);
    QVERIFY(!update(60, 50, 10));
    QVERIFY(update(60, 50, 10));
    QCOMPARE(feedback.penalty(), 1);
    for (int i = 0; i < 7; ++i) QVERIFY(!update(60, 60, 0));
    QVERIFY(update(60, 60, 0));
    QCOMPARE(feedback.penalty(), 0);
    QVERIFY(!update(60, 52, 0, 470));
    QVERIFY(update(60, 52, 0, 470));
    QVERIFY(!update(60, 10, 0, 470, 3000));
    QVERIFY(!update(60, 10, 0, 470, 50));
    QCOMPARE(feedback.penalty(), 1);
}

inline void frameChecks() {
    QImage image(1920, 1080, QImage::Format_RGB32);
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x) image.setPixel(x, y, qRgb(x % 255, y % 255, (x ^ y) % 255));
    const auto encoded = Screen::encode(image, {}, 77, 101);
    QVERIFY2(encoded, qPrintable(encoded.error));
    QCOMPARE(encoded.value.size, QSize(1280, 720));
    auto frames = Screen::fragmentFrame(encoded.value);
    QVERIFY(frames.size() > 1 && frames.size() <= 65);
    QCOMPARE(frames.first().size(), 16384);
    QCOMPARE(frames.first().left(4), QByteArray("PDJ1"));
    QCOMPARE(qFromBigEndian<quint32>(frames.first().constData() + 4), 77U);
    Screen::Assembler assembler;
    auto malformed = frames.first();
    qToBigEndian<quint32>(0xFFFFFFFF, malformed.data() + 20);
    QVERIFY(!assembler.push(malformed, 0));
    QVERIFY(!assembler.push(frames.first().left(10), 1));
    QVERIFY(!assembler.push(frames.first().chopped(1), 2));
    QCOMPARE(assembler.pending(), 0);
    QVERIFY(!assembler.push(frames.first(), 3));
    QVERIFY(!assembler.push(frames.first(), 4));
    std::optional<Screen::Encoded> reassembled;
    for (qsizetype i = frames.size() - 1; i > 0; --i) reassembled = assembler.push(frames[i], 5);
    QVERIFY(reassembled.has_value());
    QVERIFY(encoded.value.jpeg == reassembled->jpeg);
    QCOMPARE(Screen::decode(*reassembled).value.size(), QSize(1280, 720));
    reassembled->size = QSize(1280, 600);
    QVERIFY(!Screen::decode(*reassembled));
    QVERIFY(!assembler.push(frames.first(), 10));
    QCOMPARE(assembler.pending(), 0);
    for (quint32 i = 78; i <= 100; ++i) {
        auto fragment = frames.first();
        qToBigEndian<quint32>(i, fragment.data() + 4);
        QVERIFY(!assembler.push(fragment, 20));
        QVERIFY(assembler.pending() <= 2);
    }
    auto timed = frames.first();
    qToBigEndian<quint32>(102, timed.data() + 4);
    QVERIFY(!assembler.push(timed, 1000));
    QCOMPARE(assembler.pending(), 1);
}
inline void inputChecks() {
    Screen::InputGuard gate;
    QList<Screen::Input> events;
    auto sink = [&events](const Screen::Input &event) { events.append(event); return true; };
    const QJsonObject focus{{"t", "focus"}, {"active", true}};
    const QJsonObject ctrl{{"t", "key"}, {"code", "ControlLeft"}, {"down", true}};
    const QJsonObject click{{"t", "down"}, {"button", 1}, {"n", 1}, {"x", 0.2}, {"y", 0.9}};
    gate.begin(false, sink);
    QVERIFY(!gate.consume(focus, false));
    QVERIFY(!gate.consume(ctrl, false));
    QVERIFY(events.isEmpty());
    gate.begin(true, sink);
    QVERIFY(!gate.consume(ctrl, false));
    QVERIFY(gate.consume(focus, false));
    QVERIFY(!gate.consume(ctrl, true));
    QVERIFY(gate.consume(ctrl, false));
    QVERIFY(!gate.consume({{"t", "key"}, {"code", "MetaLeft"}, {"down", true}}, false));
    QVERIFY(!gate.consume({{"t", "move"}, {"n", 5}, {"x", -1}, {"y", 1}}, true));
    QVERIFY(gate.consume({{"t", "move"}, {"n", 4}, {"x", 0.8}, {"y", 0.1}}, true));
    QVERIFY(!gate.consume({{"t", "move"}, {"n", 2}, {"x", 0.0}, {"y", 0.0}}, true));
    QVERIFY(gate.consume(click, false)); // movement may overtake ordered button events
    QVERIFY(!gate.consume(click, false));
    QVERIFY(gate.consume({{"t", "focus"}, {"active", false}}, false));
    QCOMPARE(events.size(), 5);
    QCOMPARE(events.at(3).type, Screen::Input::KeyUp);
    QCOMPARE(events.at(4).type, Screen::Input::Up);
    QVERIFY(!gate.consume(click, false));
    gate.close();
    QCOMPARE(events.size(), 5);
    gate.begin(true, sink);
    QVERIFY(gate.consume(focus, false));
    QVERIFY(gate.consume({{"t", "text"}, {"text", QStringLiteral("测试")}}, false));
    QVERIFY(!gate.consume({{"t", "text"}, {"text", "newline\n"}}, false));
    QVERIFY(!gate.consume({{"t", "wheel"}, {"x", 0.5}, {"y", 0.5}, {"steps", 99}, {"n", 2}}, false));
    QVERIFY(gate.consume(ctrl, false));
    gate.close();
    QCOMPARE(events.last().type, Screen::Input::KeyUp);
}
inline void secureSignalChecks() {
    const auto a = Identity::create(), b = Identity::create();
    const QJsonObject signal{{"id", newId()}, {"from", newId()}, {"to", newId()}, {"kind", "remote"},
                             {"t", "request"}, {"at", 100}, {"sid", newId()}, {"v", 1}};
    const auto encrypted = a.seal(signal, b.publicKey);
    QVERIFY(encrypted);
    QJsonObject envelope{{"id", signal["id"]}, {"from", signal["from"]}, {"to", signal["to"]},
                         {"payload", QString::fromLatin1(encrypted.value)}, {"kind", "remote"}};
    QCOMPARE(b.openSignal(envelope, a.publicKey).value, signal);
    envelope["from"] = newId();
    QVERIFY(!b.openSignal(envelope, a.publicKey));
    envelope["from"] = signal["from"];
    envelope["kind"] = "files";
    QVERIFY(!b.openSignal(envelope, a.publicKey));
    envelope["kind"] = "remote";
    envelope["payload"] = "invalid";
    QVERIFY(!b.openSignal(envelope, a.publicKey));
}
#ifdef PADESK_HAS_RTC
inline void remoteRoundTrip(Desk &viewer, Desk &host, const std::shared_ptr<RecordedDesktop> &log) {
    Remote *v = viewer.remote(), *h = host.remote();
    QTRY_VERIFY_WITH_TIMEOUT(viewer.selectedDevice()["capabilities"].toList().contains("remote-host-v1"), 15000);
    RemoteHarness::checkHomeApproval(h, viewer.deviceId());
    QVERIFY(!log->consented && !log->visible && log->captures.load() == 0);
    v->request(host.deviceId(), true);
    QTRY_COMPARE_WITH_TIMEOUT(h->state(), QString("incoming"), 12000);
    QVERIFY(h->control());
    QCOMPARE(h->fingerprint(), viewer.fingerprint());
    QCOMPARE(log->captures.load(), 0);
    QVERIFY(!log->visible);
    h->respond(false, false);
    QTRY_COMPARE_WITH_TIMEOUT(v->state(), QString("idle"), 12000);
    QCOMPARE(log->captures.load(), 0);
    v->request(host.deviceId(), true);
    QTRY_COMPARE_WITH_TIMEOUT(h->state(), QString("incoming"), 12000);
    h->respond(true, false); // explicit downgrade
    QTRY_COMPARE_WITH_TIMEOUT(v->state(), QString("active"), 18000);
    QTRY_COMPARE_WITH_TIMEOUT(h->state(), QString("active"), 18000);
    QVERIFY(log->visible);
    QVERIFY(!log->consented && !v->control() && !h->control());
    if (RemoteTransport::supportsVideo() && Screen::VideoEncoder::supported() && Screen::VideoDecoder::supported()) {
        QVERIFY(v->videoActive());
        QVERIFY(h->videoActive());
        QVideoSink outlet;
        v->bindVideoSink(&outlet, true);
        QTRY_VERIFY_WITH_TIMEOUT(outlet.videoFrame().isValid(), 7500);
        QCOMPARE(outlet.videoFrame().size(), QSize(320, 180));
        v->setQuality(2560, 60, 70);
        QTest::qWait(250);
        QVERIFY(v->videoActive());
        RemoteHarness::fallback(v);
        QTRY_VERIFY_WITH_TIMEOUT(!v->videoActive() && !h->videoActive(), 5000);
        QVERIFY(!outlet.videoFrame().isValid());
        QVERIFY(!v->control() && !h->control());
    }
    QTRY_VERIFY_WITH_TIMEOUT(!v->frameUrl().isEmpty(), 8000);
    QCOMPARE(v->frameWidth(), 320);
    QCOMPARE(v->frameHeight(), 180);
    std::unique_ptr<QQuickImageProvider> pixels(v->createProvider());
    QSize size;
    const auto visible = pixels->requestImage({}, &size, {});
    QCOMPARE(visible.size(), QSize(320, 180));
    RemoteHarness::attemptUnapprovedKey(v);
    QTest::qWait(100);
    QVERIFY(log->events.isEmpty());
    h->stop();
    QTRY_COMPARE_WITH_TIMEOUT(v->state(), QString("idle"), 8000);
    QVERIFY(v->frameUrl().isEmpty());
    QVERIFY(!log->visible);
    v->request(host.deviceId(), true);
    QTRY_COMPARE_WITH_TIMEOUT(h->state(), QString("incoming"), 12000);
    h->respond(true, true);
    QTRY_COMPARE_WITH_TIMEOUT(v->state(), QString("active"), 18000);
    QTRY_COMPARE_WITH_TIMEOUT(h->state(), QString("active"), 18000);
    QVERIFY(log->consented && v->control());
    RemoteHarness::focusOffscreen(v);
    v->key(Qt::Key_Control, true, {}, false);
    v->pointer("down", 0.3, 0.6, 1, 0);
    QTRY_COMPARE_WITH_TIMEOUT(log->events.size(), 2, 3000);
    v->focus(false);
    QTRY_COMPARE_WITH_TIMEOUT(log->events.size(), 4, 3000);
    QCOMPARE(log->events.at(2).type, Screen::Input::KeyUp);
    QCOMPARE(log->events.at(3).type, Screen::Input::Up);
    RemoteHarness::focusOffscreen(v);
    v->key(Qt::Key_A, true, "a", false);
    QTRY_COMPARE_WITH_TIMEOUT(log->events.size(), 5, 3000);
    QVERIFY(bool(log->emergency));
    log->emergency(); // synthetic local emergency shortcut
    QTRY_COMPARE_WITH_TIMEOUT(h->state(), QString("idle"), 3000);
    QCOMPARE(log->events.last().type, Screen::Input::KeyUp);
    QTRY_COMPARE_WITH_TIMEOUT(v->state(), QString("idle"), 8000);
    QVERIFY(!log->visible);
    const int count = log->captures.load();
    QTest::qWait(250);
    QVERIFY(log->captures.load() <= count + 1);
}
#endif
} // namespace PaDesk
