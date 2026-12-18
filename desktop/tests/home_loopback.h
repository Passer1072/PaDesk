#pragma once
#include "remotehome.h"
#include <QtEndian>
#ifdef PADESK_HAS_RTC
#include <rtc/peerconnection.hpp>
#endif

namespace PaDesk {
inline void patchChecks() {
    QImage canvas(960, 540, QImage::Format_RGB32);
    canvas.fill(Qt::darkBlue);
    const Screen::Profile settings{960, 5, 55};
    const auto initial = Screen::makePatch(canvas, {}, settings);
    QVERIFY(initial && initial.value.area == canvas.rect());
    const auto same = Screen::makePatch(canvas, initial.value.canvas, settings);
    QVERIFY(same && same.value.jpeg.isEmpty());
    canvas.setPixel(71, 18, qRgb(170, 190, 255));
    canvas.setPixel(85, 19, qRgb(250, 252, 255));
    const auto changed = Screen::makePatch(canvas, initial.value.canvas, settings);
    QVERIFY(changed);
    QCOMPARE(changed.value.area, QRect(71, 18, 15, 2));
    QCOMPARE(QImage::fromData(changed.value.jpeg, "JPEG").size(), changed.value.area.size());
    const auto reset = Screen::makePatch(canvas, changed.value.canvas, {640, 6, 65});
    QVERIFY(reset);
    QCOMPARE(reset.value.area, QRect(0, 0, 640, 360));
    QVERIFY(Screen::patchPackets(changed.value, 0).isEmpty());
    auto block = changed.value;
    block.jpeg = QByteArray(30013, 'x');
    const auto packets = Screen::patchPackets(block, 234);
    QCOMPARE(packets.size(), 3);
    for (int n = 0; n < 3; ++n) {
        const auto *p = packets[n].constData();
        QCOMPARE(packets[n].size(), 28 + (n != 2 ? 15000 : 13));
        QCOMPARE(packets[n].left(4), QByteArray("PDT1"));
        QCOMPARE(qFromBigEndian<quint32>(p + 4), 234U);
        QCOMPARE(qFromBigEndian<quint16>(p + 8), 960U);
        QCOMPARE(qFromBigEndian<quint16>(p + 10), 540U);
        QCOMPARE(qFromBigEndian<quint16>(p + 12), 71U);
        QCOMPARE(qFromBigEndian<quint16>(p + 14), 18U);
        QCOMPARE(qFromBigEndian<quint16>(p + 16), 15U);
        QCOMPARE(qFromBigEndian<quint16>(p + 18), 2U);
        QCOMPARE(qFromBigEndian<quint32>(p + 20), 30013U);
        QCOMPARE(qFromBigEndian<quint32>(p + 24), unsigned(15000 * n));
    }
    block.jpeg = QByteArray(262145, 'x');
    QVERIFY(Screen::patchPackets(block, 3).isEmpty());
}

#ifdef PADESK_HAS_RTC
// Simulate the PaCore hop and a consenting viewer using only loopback.
struct HomePeer : std::enable_shared_from_this<HomePeer> {
    std::shared_ptr<rtc::PeerConnection> pc;
    std::shared_ptr<rtc::DataChannel> channel;
    QJsonObject hello;
    QList<QByteArray> data;
    bool invalid = false;
    ~HomePeer() {
        if (channel) { channel->resetCallbacks(); channel->close(); }
        if (pc) { pc->resetCallbacks(); pc->close(); }
    }
    void send(const QByteArray &box) {
        channel->send(reinterpret_cast<const rtc::byte *>(box.constData()), size_t(box.size()));
    }
    void offer(const QJsonObject &request, Api::Callback answer) {
        if (request["type"] != "offer" || !request["trickle"].toBool() || request.size() != 3) {
            invalid = true;
            return;
        }
        rtc::Configuration config;
        config.disableAutoNegotiation = true;
        config.bindAddress = "127.0.0.1";
        config.maxMessageSize = 16384;
        pc = std::make_shared<rtc::PeerConnection>(config);
        const auto weak = weak_from_this();
        pc->onDataChannel([weak](std::shared_ptr<rtc::DataChannel> stream) {
            stream->onMessage([weak](rtc::message_variant message) {
                QMetaObject::invokeMethod(qApp, [weak, message = std::move(message)] {
                    const auto endpoint = weak.lock();
                    if (!endpoint) return;
                    if (const auto *text = std::get_if<std::string>(&message)) {
                        if (!endpoint->hello.isEmpty()) endpoint->invalid = true;
                        endpoint->hello = QJsonDocument::fromJson(QByteArray::fromStdString(*text)).object();
                    } else {
                        const auto &bytes = std::get<rtc::binary>(message);
                        endpoint->data.append(QByteArray(reinterpret_cast<const char *>(bytes.data()), qsizetype(bytes.size())));
                    }
                }, Qt::QueuedConnection);
            });
            QMetaObject::invokeMethod(qApp, [weak, stream] {
                if (const auto endpoint = weak.lock()) {
                    const auto reliability = stream->reliability();
                    if (stream->label() != "padesk-home-v1" || reliability.unordered ||
                        reliability.maxRetransmits || reliability.maxPacketLifeTime) endpoint->invalid = true;
                    endpoint->channel = stream;
                }
            }, Qt::QueuedConnection);
        });
        pc->onGatheringStateChange([weak, answer](rtc::PeerConnection::GatheringState stage) {
            if (stage != rtc::PeerConnection::GatheringState::Complete) return;
            QMetaObject::invokeMethod(qApp, [weak, answer] {
                if (const auto endpoint = weak.lock()) {
                    const auto sdp = endpoint->pc->localDescription();
                    if (sdp) answer({200, {}, {}, {}, {{"type", "answer"}, {"sdp", QString::fromStdString(sdp->generateSdp())}}});
                }
            }, Qt::QueuedConnection);
        });
        pc->setRemoteDescription(rtc::Description(request["sdp"].toString().toStdString(), rtc::Description::Type::Offer));
        pc->setLocalDescription(rtc::Description::Type::Answer);
    }
};
inline void homeLoopbackChecks() {
    const auto sid = newId(), grant = newId(), peer = newId();
    const auto key = randomBytes(32);
    const auto aad = "padesk-home-v1:" + sid.toUtf8() + ':' + grant.toUtf8();
    const QJsonObject ping{{"t", "ping"}, {"n", 104}};
    const auto packet = [&](int n, const QJsonObject &value, char kind = 1) {
        return encrypt(QByteArray(1, kind) + compact(value), aad + ":viewer:" + QByteArray::number(n), key).value;
    };
    const QJsonObject hello{{"v", 1}, {"role", "host"}, {"sid", sid}, {"peer", peer}, {"grant", grant}};
    RemoteHome host;
    for (int test = 0; test < 4; ++test) {
        const auto viewer = std::make_shared<HomePeer>();
        QSignalSpy ready(&host, &RemoteHome::authenticated);
        QSignalSpy stopped(&host, &RemoteHome::closed);
        QSignalSpy received(&host, &RemoteHome::input);
        host.start([viewer](const QJsonObject &offer, Api::Callback answer) {
            viewer->offer(offer, std::move(answer));
        }, true, sid, grant, peer, key);
        QTRY_VERIFY_WITH_TIMEOUT(viewer->channel && !viewer->hello.isEmpty(), 5000);
        QVERIFY(!viewer->invalid);
        QCOMPARE(viewer->hello, hello);
        QVERIFY(!host.writable() && ready.isEmpty());
        viewer->channel->send(std::string("ready"));
        QTest::qWait(40);
        QVERIFY(!host.writable() && ready.isEmpty() && viewer->data.isEmpty());
        if (test < 3) {
            if (test == 0) viewer->send(packet(1, {{"t", "focus"}, {"active", true}}));
            if (test == 1) viewer->send(packet(2, ping));
            if (test == 2) viewer->channel->send(std::string("ready"));
            QTRY_COMPARE_WITH_TIMEOUT(stopped.size(), 1, 2500);
            QVERIFY(ready.isEmpty() && received.isEmpty());
            continue;
        }
        viewer->send(packet(1, ping));
        QTRY_VERIFY_WITH_TIMEOUT(host.writable() && ready.size() == 1 && received.size() == 1, 2500);
        QCOMPARE(received.first().first().toJsonObject(), ping);
        const QJsonObject pong{{"t", "pong"}, {"n", 104}};
        QVERIFY(host.sendControl(pong));
        QImage base(960, 540, QImage::Format_RGB32);
        for (int y = 0; y < base.height(); ++y)
            for (int x = 0; x < base.width(); ++x)
                base.setPixel(x, y, qRgb(x ^ y, (x + y) % 256, ((x * 327 + y * 31) % 255)));
        const auto full = Screen::makePatch(base, {}, {960, 5, 55});
        QVERIFY(full && full.value.jpeg.size() > 15000);
        const auto parts = Screen::patchPackets(full.value, 1);
        QCOMPARE(host.sendPatch(full.value), RemoteHome::Delivery::Sent);
        QCOMPARE(host.sendPatch(full.value), RemoteHome::Delivery::Deferred);
        QVERIFY(!host.writable() && host.previous().isNull());
        QTRY_COMPARE_WITH_TIMEOUT(viewer->data.size(), parts.size() + 1, 3000);
        for (int index = 0; index < viewer->data.size(); ++index) {
            const auto &box = viewer->data[index];
            QVERIFY(box.size() <= 16384);
            const auto plain = decrypt(box, aad + ":host:" + QByteArray::number(index + 1), key);
            QVERIFY(plain);
            QCOMPARE(plain.value, index == 0 ? QByteArray(1, 1) + compact(pong) : QByteArray(1, 3) + parts[index - 1]);
        }
        const auto ack = packet(2, {{"t", "frame"}, {"n", 1}});
        viewer->send(ack);
        QTRY_COMPARE_WITH_TIMEOUT(host.previous().size(), base.size(), 1500);
        QVERIFY(host.previous() == base);
        viewer->send(packet(3, {{"t", "move"}, {"x", 0.4}, {"y", 0.3}}, 2));
        QTRY_COMPARE_WITH_TIMEOUT(received.size(), 3, 1500);
        QVERIFY(received.last().last().toBool());
        viewer->send(ack); // replay in a previously verified session
        QTRY_COMPARE_WITH_TIMEOUT(stopped.size(), 1, 2000);
        QVERIFY(!viewer->invalid && !host.writable() && host.previous().isNull());
    }
}
#endif
} // namespace PaDesk
