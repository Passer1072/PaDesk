#include "remotehome.h"
#include <QBuffer>
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QTimer>
#include <QtEndian>
#include <atomic>
#include <cstring>
#include <deque>
#include <utility>
#ifdef PADESK_HAS_RTC
#include "network/iceguard.h"
#include <rtc/peerconnection.hpp>
#endif

namespace PaDesk {
namespace {
constexpr int sliceBytes = 15000, sliceHeader = 28, cryptoBytes = 40, maxPacket = 16384;
constexpr int bytesPerSecond = 256 * 1024;
constexpr int pictureBudget = bytesPerSecond - 8192;
constexpr int patchWireBytes(int bytes) {
    return bytes + (bytes + sliceBytes - 1) / sliceBytes * (sliceHeader + 1 + cryptoBytes);
}

QRect changedPixels(const QImage &current, const QImage &previous) {
    if (current.size() != previous.size() || previous.format() != QImage::Format_RGB32)
        return current.rect();
    int left = current.width(), right = -1, top = current.height(), bottom = -1;
    for (int y = 0; y < current.height(); ++y) {
        const auto *a = reinterpret_cast<const QRgb *>(current.constScanLine(y));
        const auto *b = reinterpret_cast<const QRgb *>(previous.constScanLine(y));
        if (std::memcmp(a, b, size_t(current.width()) * sizeof(QRgb)) == 0) continue;
        top = qMin(top, y);
        bottom = y;
        for (int x = 0; x < left; ++x)
            if (a[x] != b[x]) { left = x; break; }
        for (int x = current.width() - 1; x > right; --x)
            if (a[x] != b[x]) { right = x; break; }
    }
    if (bottom < 0) return {};
    return QRect(QPoint(left, top), QPoint(right, bottom));
}
} // namespace

Result<Screen::Patch> Screen::makePatch(QImage screen, const QImage &previous, Profile profile) {
    const auto failed = Result<Patch>::fail(QStringLiteral("无法编码中转画面。"));
    if (screen.isNull()) return {};
    if (qint64(screen.width()) * screen.height() > 33554432) return failed;
    profile.clamp();
    profile.width = qMin(profile.width, 1280);
    profile.quality = qMin(profile.quality, 70);
    for (;;) {
        const auto limit = profile.bounds();
        auto canvas = screen;
        if (canvas.width() > limit.width() || canvas.height() > limit.height())
            canvas = canvas.scaled(limit, Qt::KeepAspectRatio, Qt::FastTransformation);
        canvas = canvas.convertToFormat(QImage::Format_RGB32);
        if (canvas.isNull()) return failed;
        const auto area = changedPixels(canvas, previous);
        if (area.isEmpty()) return {};
        const auto tile = area == canvas.rect() ? canvas : canvas.copy(area);
        for (int quality = profile.quality; quality >= 20; quality -= 12) {
            QByteArray jpeg;
            QBuffer buffer(&jpeg);
            if (!buffer.open(QIODevice::WriteOnly) || !tile.save(&buffer, "JPEG", quality) || jpeg.isEmpty())
                return failed;
            if (patchWireBytes(int(jpeg.size())) <= pictureBudget)
                return {{std::move(canvas), area, std::move(jpeg)}, {}};
        }
        if (profile.width <= 640) return failed;
        profile.width = qMax(640, profile.width * 3 / 4);
    }
}

QList<QByteArray> Screen::patchPackets(const Patch &patch, quint32 frame) {
    if (!frame || patch.canvas.isNull() || patch.canvas.width() > 1280 || patch.canvas.height() > 720 ||
        patch.area.isEmpty() || !patch.canvas.rect().contains(patch.area) ||
        patch.jpeg.isEmpty() || patch.jpeg.size() > bytesPerSecond) return {};
    QList<QByteArray> packets;
    const int total = int(patch.jpeg.size());
    for (int offset = 0; offset < total; offset += sliceBytes) {
        const int size = qMin(sliceBytes, total - offset);
        QByteArray packet(sliceHeader + size, Qt::Uninitialized);
        auto *out = packet.data();
        std::memcpy(out, "PDT1", 4);
        qToBigEndian<quint32>(frame, out + 4);
        qToBigEndian<quint16>(quint16(patch.canvas.width()), out + 8);
        qToBigEndian<quint16>(quint16(patch.canvas.height()), out + 10);
        qToBigEndian<quint16>(quint16(patch.area.x()), out + 12);
        qToBigEndian<quint16>(quint16(patch.area.y()), out + 14);
        qToBigEndian<quint16>(quint16(patch.area.width()), out + 16);
        qToBigEndian<quint16>(quint16(patch.area.height()), out + 18);
        qToBigEndian<quint32>(quint32(total), out + 20);
        qToBigEndian<quint32>(quint32(offset), out + 24);
        std::memcpy(out + sliceHeader, patch.jpeg.constData() + offset, size_t(size));
        packets.append(std::move(packet));
    }
    return packets;
}

RemoteHome::RemoteHome(QObject *parent) : QObject(parent) {}
RemoteHome::~RemoteHome() { close(); }

#ifdef PADESK_HAS_RTC
struct RemoteHome::Session : std::enable_shared_from_this<Session> {
    RemoteHome *owner = nullptr; // Qt thread only
    std::shared_ptr<rtc::PeerConnection> pc;
    std::shared_ptr<rtc::DataChannel> channel;
    std::atomic<qsizetype> queued = 0;
    std::atomic_bool overflow = false;
    Offer offer;
    QString sid, grant, peer, iceId, mid;
    QByteArray key, prefix;
    bool loopback = false, gathered = false, signaled = false, lateIce = false;
    bool joined = false, ready = false, verified = false;
    quint64 tx = 0, rx = 0;
    quint32 number = 0;
    QImage acknowledged, pending;
    QElapsedTimer clock;
    int used = 0;
    std::deque<std::pair<qint64, int>> charges;
    ~Session() { wipe(key); }

    template<class Work> static void post(const std::weak_ptr<Session> &weak, Work work) {
        auto *app = QCoreApplication::instance();
        if (!app || weak.expired()) return;
        QMetaObject::invokeMethod(app, [weak, work = std::move(work)]() mutable {
            if (auto session = weak.lock(); session && session->owner) work(*session);
        }, Qt::QueuedConnection);
    }
    void fail() {
        if (!owner) return;
        auto *transport = owner;
        transport->close();
        emit transport->closed();
    }
    void connect() {
        const auto weak = weak_from_this();
        clock.start();
        rtc::Configuration config;
        config.disableAutoNegotiation = true;
        config.maxMessageSize = maxPacket;
        if (loopback) config.bindAddress = "127.0.0.1";
        else config.iceServers.emplace_back("stun:stun.cloudflare.com:3478");
        pc = std::make_shared<rtc::PeerConnection>(config);
        auto failed = [weak] { post(weak, [](Session &s) { s.fail(); }); };
        pc->onStateChange([failed](rtc::PeerConnection::State state) {
            using State = rtc::PeerConnection::State;
            if (state == State::Failed || state == State::Closed || state == State::Disconnected) failed();
        });
        pc->onGatheringStateChange([weak](rtc::PeerConnection::GatheringState state) {
            if (state == rtc::PeerConnection::GatheringState::Complete)
                post(weak, [](Session &s) { s.gathered = true; s.signal(); });
        });
        pc->onDataChannel([failed](std::shared_ptr<rtc::DataChannel>) { failed(); });
        channel = pc->createDataChannel("padesk-home-v1");
        channel->onClosed(failed);
        channel->onError([failed](const std::string &) { failed(); });
        channel->onOpen([weak] { post(weak, [](Session &s) { s.join(); }); });
        channel->onMessage([weak, failed](rtc::message_variant message) {
            const auto session = weak.lock();
            if (!session || session->overflow.load()) return;
            const auto size = qsizetype(std::visit([](const auto &m) { return m.size(); }, message));
            const auto cost = size + 192;
            const bool binary = std::holds_alternative<rtc::binary>(message);
            if (size <= 0 || size > (binary ? 4096 + 1 + cryptoBytes : 5) ||
                session->queued.fetch_add(cost) + cost > 128 * 1024) {
                if (!session->overflow.exchange(true)) failed();
                return;
            }
            auto data = std::visit([](const auto &m) {
                return QByteArray(reinterpret_cast<const char *>(m.data()), qsizetype(m.size()));
            }, message);
            post(weak, [binary, cost, data = std::move(data)](Session &s) {
                s.queued.fetch_sub(cost);
                s.receive(data, binary);
            });
        });
        pc->setLocalDescription(rtc::Description::Type::Offer);
        QTimer::singleShot(25, owner, [weak] { post(weak, [](Session &s) { s.signal(); }); });
        QTimer::singleShot(25000, owner, [weak] {
            post(weak, [](Session &s) { if (!s.verified) s.fail(); });
        });
    }
    void signal() {
        if (joined || (signaled && (!lateIce || !gathered))) return;
        try {
            const auto description = pc->localDescription();
            if (!description) {
                if (gathered) fail();
                return;
            }
            const auto sdp = Network::filterCandidates(QString::fromStdString(description->generateSdp()), loopback);
            const bool update = signaled;
            QJsonObject request{{"type", update ? "ice" : "offer"}, {"sdp", sdp}};
            if (update) request.insert("sid", iceId);
            else request.insert("trickle", true);
            if (sdp.isEmpty() || compact(request).size() > 65536) return fail();
            signaled = true;
            lateIce = false;
            offer(request, [weak = weak_from_this(), update, complete = gathered](Response response) {
                const auto session = weak.lock();
                if (!session || !session->owner || session->joined) return;
                if (!response.ok()) return session->fail();
                try {
                    if (update) session->applyIce(response.json);
                    else session->applyAnswer(response.json, complete);
                } catch (const std::exception &) { session->fail(); }
            });
        } catch (const std::exception &) { fail(); }
    }
    void applyAnswer(const QJsonObject &answer, bool complete) {
        const auto sdp = Network::filterCandidates(answer["sdp"].toString(), loopback);
        if (answer["type"] != "answer" || sdp.isEmpty() || sdp.toUtf8().size() > 65536) return fail();
        if (answer.contains("sid")) {
            static const QRegularExpression id(QStringLiteral(R"(\A[0-9a-f]{64}\z)"));
            iceId = answer["sid"].toString();
            if (!id.match(iceId).hasMatch() || !answer["complete"].isBool()) return fail();
            lateIce = !complete || !answer["complete"].toBool();
        }
        rtc::Description remote(sdp.toStdString(), rtc::Description::Type::Answer);
        const auto fingerprint = remote.fingerprint();
        if (!fingerprint || fingerprint->algorithm < rtc::CertificateFingerprint::Algorithm::Sha256 ||
            remote.mediaCount() != 1 || !remote.hasApplication() || !remote.application() ||
            remote.application()->isRemoved() || !remote.application()->sctpPort()) return fail();
        mid = QString::fromStdString(remote.application()->mid());
        pc->setRemoteDescription(std::move(remote));
        signal();
    }
    void applyIce(const QJsonObject &answer) {
        if (answer["type"] != "ice" || answer["sid"] != iceId || !answer["complete"].toBool() ||
            !answer["candidates"].isArray() || answer["candidates"].toArray().size() > 64) return fail();
        const auto remote = pc->remoteDescription();
        for (const auto &item : answer["candidates"].toArray()) {
            const auto value = item.toObject();
            const auto candidate = value["candidate"].toString();
            if (!Network::safeCandidate(candidate, loopback)) continue;
            if (value["sdpMLineIndex"].toInt(-1) != 0 || value["sdpMid"] != mid) return fail();
            rtc::Candidate ice(candidate.toStdString(), mid.toStdString());
            if (remote && remote->hasCandidate(ice)) continue;
            pc->addRemoteCandidate(std::move(ice));
        }
    }
    void join() {
        if (joined || !channel->isOpen()) return fail();
        joined = true;
        try {
            const auto hello = compact({{"v", 1}, {"role", "host"}, {"sid", sid}, {"peer", peer}, {"grant", grant}});
            channel->send(hello.toStdString());
        } catch (const std::exception &) { fail(); }
    }
    void receive(const QByteArray &data, bool binary) {
        if (!joined) return fail();
        if (!ready) {
            if (binary || data != "ready") return fail();
            ready = true;
            return;
        }
        if (!binary || data.size() <= cryptoBytes + 1 || !++rx) return fail();
        const auto plain = decrypt(data, prefix + "viewer:" + QByteArray::number(rx), key);
        if (!plain || plain.value.size() < 3 || plain.value.size() > 4097) return fail();
        const auto kind = plain.value.front();
        if (kind != 1 && kind != 2) return fail();
        const auto value = QJsonDocument::fromJson(plain.value.mid(1)).object();
        if (!value["t"].isString() || (kind == 2) != (value["t"] == "move")) return fail();
        if (!verified) {
            if (value["t"] != "ping" || value["n"].toInteger(-1) < 0) return fail();
            verified = true;
            emit owner->authenticated();
            if (!owner) return;
        }
        if (value["t"] == "frame") {
            if (pending.isNull() || value["n"].toInteger(-1) != number) return fail();
            acknowledged = std::exchange(pending, {});
        }
        emit owner->input(value, kind == 2);
    }
    int allowance() {
        const auto now = clock.elapsed();
        while (!charges.empty() && now - charges.front().first >= 1000) {
            used -= charges.front().second;
            charges.pop_front();
        }
        return bytesPerSecond - used;
    }
    bool send(char type, const QByteArray &body) {
        if (!verified || !channel->isOpen() || body.isEmpty() ||
            body.size() + 1 + cryptoBytes > qMin(maxPacket, allowance()) || !++tx) return false;
        const auto packet = encrypt(QByteArray(1, type) + body, prefix + "host:" + QByteArray::number(tx), key);
        if (!packet || packet.value.size() > maxPacket) return false;
        try {
            // libdatachannel false means accepted into its output buffer.
            channel->send(reinterpret_cast<const rtc::byte *>(packet.value.constData()), size_t(packet.value.size()));
            charges.emplace_back(clock.elapsed(), int(packet.value.size()));
            used += int(packet.value.size());
            return true;
        } catch (const std::exception &) { return false; }
    }
};

void RemoteHome::start(Offer offer, bool loopback, const QString &sid, const QString &grant,
                       const QString &peer, QByteArray key) {
    close();
    if (!offer || !isId(sid) || !isId(grant) || !isId(peer) || key.size() != 32) {
        wipe(key);
        emit closed();
        return;
    }
    auto session = std::make_shared<Session>();
    m_session = session;
    session->owner = this;
    session->offer = std::move(offer);
    session->sid = sid;
    session->grant = grant;
    session->peer = peer;
    session->loopback = loopback;
    session->key = std::move(key);
    session->prefix = "padesk-home-v1:" + sid.toUtf8() + ':' + grant.toUtf8() + ':';
    try { session->connect(); }
    catch (const std::exception &) { session->fail(); }
}
void RemoteHome::close() {
    auto session = std::move(m_session);
    if (!session) return;
    session->owner = nullptr;
    wipe(session->key);
    try {
        if (session->channel) session->channel->resetCallbacks();
        if (session->pc) session->pc->resetCallbacks();
        if (session->channel) session->channel->close();
        if (session->pc) session->pc->close();
    } catch (const std::exception &) {}
}
bool RemoteHome::sendControl(const QJsonObject &message) {
    const auto bytes = compact(message);
    return m_session && bytes.size() <= 4096 && m_session->send(1, bytes);
}
QImage RemoteHome::previous() const { return m_session ? m_session->acknowledged : QImage{}; }
bool RemoteHome::writable() const {
    return m_session && m_session->verified && m_session->pending.isNull() &&
           m_session->channel->isOpen() && m_session->channel->bufferedAmount() < 16384 &&
           m_session->allowance() > 8192;
}
RemoteHome::Delivery RemoteHome::sendPatch(const Screen::Patch &patch) {
    const auto session = m_session;
    if (!writable() || patch.jpeg.isEmpty()) return Delivery::Deferred;
    if (patch.jpeg.size() > bytesPerSecond || !session || session->number == UINT32_MAX ||
        (patch.canvas.size() != session->acknowledged.size() && patch.area != patch.canvas.rect()))
        return Delivery::Failed;
    if (patchWireBytes(int(patch.jpeg.size())) + 8192 > session->allowance()) return Delivery::Deferred;
    const auto packets = Screen::patchPackets(patch, ++session->number);
    if (packets.isEmpty()) return Delivery::Failed;
    session->pending = patch.canvas;
    const auto number = session->number;
    QTimer::singleShot(10000, this, [weak = std::weak_ptr<Session>(session), number] {
        if (const auto s = weak.lock(); s && s->owner && number == s->number && !s->pending.isNull())
            s->fail();
    });
    for (const auto &packet : packets)
        if (!session->send(3, packet)) return Delivery::Failed;
    return Delivery::Sent;
}
#else
void RemoteHome::start(Offer, bool, const QString &, const QString &, const QString &, QByteArray key) {
    wipe(key);
    emit closed();
}
void RemoteHome::close() {}
bool RemoteHome::sendControl(const QJsonObject &) { return false; }
bool RemoteHome::writable() const { return false; }
QImage RemoteHome::previous() const { return {}; }
RemoteHome::Delivery RemoteHome::sendPatch(const Screen::Patch &) { return Delivery::Failed; }
#endif
} // namespace PaDesk
