#include "remotetransport.h"
#ifdef PADESK_SYNTHETIC_LINK
#include "route.h"
#include "synthetic_loss.h"
#endif
#include "network/iceguard.h"
#include <QCoreApplication>
#include <QJsonArray>
#include <QSet>
#include <QJsonDocument>
#include <QTimer>
#include <array>
#include <atomic>
#include <variant>
#ifdef PADESK_HAS_RTC
#include <rtc/peerconnection.hpp>
#if (defined(PADESK_HAS_MF) || defined(PADESK_HAS_AVCODEC)) && RTC_ENABLE_MEDIA
#define PADESK_RTP
#include "video.h"
#include "h264ingress.h"
#include <QRegularExpression>
#include <QRandomGenerator>
#include <rtc/h264rtppacketizer.hpp>
#include <rtc/h264rtpdepacketizer.hpp>
#include <rtc/plihandler.hpp>
#include <rtc/rtcpreceivingsession.hpp>
#include <rtc/rtcpnackresponder.hpp>
#include <rtc/rtcpsrreporter.hpp>
#endif
#endif

namespace PaDesk {
RemoteTransport::RemoteTransport(QObject *parent) : QObject(parent) {}
RemoteTransport::~RemoteTransport() { close(); }
void RemoteTransport::fail(Fault reason) {
#ifdef PADESK_SYNTHETIC_LINK
    if (!m_failure) m_failure = static_cast<int>(reason);
#else
    Q_UNUSED(reason);
#endif
    close();
    emit closed();
}

#ifdef PADESK_HAS_RTC
namespace {
enum Lane { Control, Pointer, ScreenData };
const std::array<std::string, 3> labels{"padesk-control-v1", "padesk-pointer-v1", "padesk-screen-v1"};
bool validSdp(const QString &sdp, bool video) {
    return sdp.startsWith("v=0") && sdp.toUtf8().size() <= 65536 && sdp.contains("a=fingerprint:") &&
           sdp.count("\nm=application ") == 1 && sdp.count("\nm=") == (video ? 2 : 1) &&
           sdp.count("\nm=video ") == (video ? 1 : 0) && !sdp.contains(QChar::Null);
}
} // namespace

#ifdef PADESK_RTP
#include "remote_rtp.inl"
#endif
struct RemoteTransport::Wire : std::enable_shared_from_this<Wire> {
    RemoteTransport *owner = nullptr;
    std::shared_ptr<rtc::PeerConnection> peer;
    std::array<std::shared_ptr<rtc::DataChannel>, 3> channels;
    bool viewer = false, open = false, described = false, video = false, local = false;
#ifdef PADESK_RTP
    WireVideo media;
    std::atomic_bool pendingLoss = false;
    static void noteLoss(const std::weak_ptr<Wire> &weak) {
        auto state = weak.lock();
        if (!state || state->overloaded.load() || state->pendingLoss.exchange(true)) return;
        post(weak, [](Wire &wire) {
            wire.pendingLoss.store(false);
            if (wire.open) emit wire.owner->videoLoss();
        });
    }
    static void videoFault(const std::weak_ptr<Wire> &weak, Fault reason) {
        auto state = weak.lock();
        if (state && !state->overloaded.exchange(true))
            post(weak, [reason](Wire &wire) { wire.owner->fail(reason); });
    }
    bool addVideo(const QString &offer) {
        auto spec = viewer ? std::optional<VideoSpec>(VideoSpec{}) : negotiateVideo(offer, true);
        if (!spec) return false;
        media.level = spec->level;
        const auto dir = viewer ? rtc::Description::Direction::RecvOnly : rtc::Description::Direction::SendOnly;
        rtc::Description::Video line(spec->mid, dir);
        line.addH264Codec(spec->payload, spec->profile);
        const rtc::SSRC ssrc = QRandomGenerator::system()->generate() | 1U;
        if (!viewer) line.addSSRC(ssrc, "padesk", "padesk", "screen");
        auto track = peer->addTrack(line);
        if (!track) return false;
        media.track = track;
        const auto weak = weak_from_this();
        track->onOpen([weak] { post(weak, [](Wire &wire) { wire.checkReady(); }); });
        track->onClosed([weak] { post(weak, [](Wire &wire) { wire.owner->fail(Fault::TrackClosed); }); });
        track->onError([weak](const std::string &) { post(weak, [](Wire &wire) { wire.owner->fail(Fault::TrackError); }); });
        if (viewer) {
            track->setMediaHandler(std::make_shared<rtc::H264RtpDepacketizer>(rtc::NalUnit::Separator::LongStartSequence));
            // Incoming media handlers execute in reverse. Keep RTCP on raw
            // traffic, then resequence one access unit before depacketization.
            media.ingress = std::make_shared<H264Ingress>(
                static_cast<std::uint8_t>(spec->payload), [weak] { noteLoss(weak); },
                [weak] { videoFault(weak, Fault::PacketWindow); });
            track->chainMediaHandler(media.ingress);
            track->chainMediaHandler(std::make_shared<rtc::RtcpReceivingSession>());
            track->onFrame([weak](rtc::binary packet, rtc::FrameInfo info) {
                const auto state = weak.lock();
                if (!state || state->overloaded.load()) return;
                const auto size = qsizetype(packet.size());
                if (size == 0) return noteLoss(weak);
                if (size > Screen::videoMaxBytes) return videoFault(weak, Fault::VideoSize);
                if (state->queued.fetch_add(size + 192) + size + 192 > 5 * 1024 * 1024)
                    return videoFault(weak, Fault::VideoQueue);
                QByteArray bytes(reinterpret_cast<const char *>(packet.data()), size);
                post(weak, [data = std::move(bytes), stamp = info.timestamp](Wire &wire) {
                    wire.queued.fetch_sub(data.size() + 192);
                    if (wire.open) emit wire.owner->videoFrame(data, stamp);
                });
            });
        } else {
            media.packetInfo = std::make_shared<rtc::RtpPacketizationConfig>(ssrc, "padesk",
                uint8_t(spec->payload), rtc::H264RtpPacketizer::ClockRate);
            auto packets = std::make_shared<rtc::H264RtpPacketizer>(rtc::NalUnit::Separator::StartSequence,
                                                                     media.packetInfo, 1150);
            packets->addToChain(std::make_shared<rtc::RtcpSrReporter>(media.packetInfo));
            packets->addToChain(std::make_shared<rtc::RtcpNackResponder>(512));
            packets->addToChain(std::make_shared<rtc::PliHandler>([weak] {
                post(weak, [](Wire &wire) { if (wire.open) emit wire.owner->keyframeRequested(); });
            }));
#ifdef PADESK_SYNTHETIC_LINK
            if (local && Measurement::plan != Measurement::SampleLoss::Off)
                packets->addToChain(std::make_shared<Measurement::SampleLossHandler>());
#endif
            track->setMediaHandler(packets);
        }
        return true;
    }
#endif
    std::atomic<qsizetype> queued = 0;
    std::atomic_bool overloaded = false;

    template <class Work> static void post(std::weak_ptr<Wire> weak, Work work) {
        auto *app = QCoreApplication::instance();
        if (!app || weak.expired()) return;
        QMetaObject::invokeMethod(app, [weak, work = std::move(work)]() mutable {
            auto wire = weak.lock();
            if (wire && wire->owner && wire->owner->m_wire == wire) work(*wire);
        }, Qt::QueuedConnection);
    }
#include "remote_ice.inl"
#ifdef PADESK_SYNTHETIC_LINK
    bool routeCheckQueued = false;
    unsigned routeChecks = 0;
#endif
    void checkReady() {
        if (open || !owner) return;
#ifdef PADESK_RTP
        if (video && (!media.track || !media.track->isOpen())) return;
#endif
        for (const auto &ch : channels) if (!ch || !ch->isOpen()) return;
#ifdef PADESK_SYNTHETIC_LINK
        // Some ICE implementations expose their candidate pair shortly
        // after channel-open. Never start the measurement without it.
        if (!owner->routeVerified()) {
            if (routeCheckQueued) return;
            if (++routeChecks > 12) return owner->fail(Fault::MeasurementRoute);
            routeCheckQueued = true;
            QTimer::singleShot(10, owner, [weak = weak_from_this()] {
                if (auto w = weak.lock(); w && w->owner) {
                    w->routeCheckQueued = false;
                    w->checkReady();
                }
            });
            return;
        }
#endif
        open = true;
        emit owner->opened();
    }
    void attach(std::shared_ptr<rtc::DataChannel> channel) {
        const auto name = channel->label();
        const auto found = std::find(labels.cbegin(), labels.cend(), name);
        if (found == labels.cend()) return owner->fail();
        const size_t lane = size_t(found - labels.cbegin());
        const auto reliability = channel->reliability();
        if (channels[lane] || (lane == Control && (reliability.unordered || reliability.maxRetransmits ||
            reliability.maxPacketLifeTime)) || (lane != Control && (!reliability.unordered ||
            !reliability.maxRetransmits || *reliability.maxRetransmits != (lane == Pointer ? 0U : 1U))))
            return owner->fail();
        channels[lane] = channel;
        auto weak = weak_from_this();
        channel->onOpen([weak] { post(weak, [](Wire &wire) { wire.checkReady(); }); });
        channel->onClosed([weak] { post(weak, [](Wire &wire) { wire.owner->fail(Fault::ChannelClosed); }); });
        channel->onError([weak](const std::string &) { post(weak, [](Wire &wire) { wire.owner->fail(Fault::ChannelError); }); });
        channel->onMessage([weak, lane](rtc::message_variant packet) {
            auto state = weak.lock();
            if (!state || state->overloaded.load()) return;
            const bool binary = std::holds_alternative<rtc::binary>(packet);
            const auto size = qsizetype(std::visit([](const auto &value) { return value.size(); }, packet));
            const auto cost = size + 192;
            if (size <= 0 || binary != (lane == ScreenData) || size > (binary ? 16384 : 4096) ||
                (lane == ScreenData && !state->viewer) || (lane == Pointer && state->viewer) ||
                state->queued.fetch_add(cost) + cost > 3 * 1024 * 1024) {
                if (!state->overloaded.exchange(true)) post(weak, [](Wire &wire) { wire.owner->fail(Fault::MessageLimit); });
                return;
            }
            auto bytes = std::visit([](const auto &value) {
                return QByteArray(reinterpret_cast<const char *>(value.data()), qsizetype(value.size()));
            }, packet);
            post(weak, [bytes = std::move(bytes), cost, lane](Wire &wire) {
                wire.queued.fetch_sub(cost);
                if (!wire.open) return;
                if (lane == ScreenData) { emit wire.owner->fragment(bytes); return; }
                const auto payload = QJsonDocument::fromJson(bytes);
                if (!payload.isObject() || !payload.object()["t"].isString()) return wire.owner->fail();
                emit wire.owner->input(payload.object(), lane == Pointer);
            });
        });
        checkReady();
    }
};

bool RemoteTransport::available() { return true; }
void RemoteTransport::close() {
    if (!m_wire) return;
#ifdef PADESK_SYNTHETIC_LINK
    m_nacks = measurementNacks();
    m_completed = measurementCompleted();
#endif
    const auto wire = std::move(m_wire);
    wire->owner = nullptr;
    try {
        if (wire->peer) wire->peer->resetCallbacks();
#ifdef PADESK_RTP
        wire->media.close();
#endif
        for (const auto &channel : wire->channels) if (channel) channel->resetCallbacks();
        if (wire->peer) wire->peer->close();
    } catch (const std::exception &) {}
}
void RemoteTransport::negotiate(bool viewer, const QString &offer, bool loopback, bool video, bool trickle) {
    close();
    const auto filtered = viewer ? QString{} : Network::filterCandidates(offer, loopback);
    if ((video && !supportsVideo()) || (!viewer && !validSdp(filtered, video))) return fail();
    try {
        rtc::Configuration config;
        config.maxMessageSize = 16384;
        config.disableAutoNegotiation = true;
#ifdef PADESK_SYNTHETIC_LINK
        if (trickle || !video || !Measurement::validPair(m_measureLocal, m_measurePeer)) return fail();
        config.bindAddress = m_measureLocal.toStdString();
        config.iceServers.clear();
#else
        if (loopback) config.bindAddress = "127.0.0.1";
        else config.iceServers.emplace_back("stun:stun.cloudflare.com:3478");
#endif
        auto wire = std::make_shared<Wire>();
        wire->owner = this; wire->viewer = viewer; wire->video = video; wire->local = loopback; wire->trickle = trickle;
        wire->peer = std::make_shared<rtc::PeerConnection>(config);
        m_wire = wire;
        std::weak_ptr<Wire> weak = wire;
        wire->peer->onStateChange([weak](rtc::PeerConnection::State state) {
            using State = rtc::PeerConnection::State;
            if (state == State::Failed || state == State::Disconnected || state == State::Closed) {
                const auto fault = state == State::Disconnected ? Fault::Disconnected :
                                   state == State::Failed ? Fault::PeerFailed : Fault::PeerClosed;
                Wire::post(weak, [fault](Wire &connection) { connection.owner->fail(fault); });
            }
        });
        wire->observeGathering();
        wire->peer->onDataChannel([weak](std::shared_ptr<rtc::DataChannel> channel) {
            Wire::post(weak, [channel = std::move(channel)](Wire &connection) {
                if (connection.viewer) return connection.owner->fail();
                connection.attach(channel);
            });
        });
#ifdef PADESK_RTP
        if (video && !wire->addVideo(filtered)) return fail();
#endif
        if (viewer) {
            for (size_t lane = 0; lane < labels.size(); ++lane) {
                rtc::DataChannelInit options;
                if (lane != Control) {
                    options.reliability.unordered = true;
                    options.reliability.maxRetransmits = lane == Pointer ? 0U : 1U;
                }
                wire->attach(wire->peer->createDataChannel(labels[lane], options));
                if (!m_wire) return;
            }
            wire->peer->setLocalDescription(rtc::Description::Type::Offer);
        } else {
            if (!wire->applyRemote(filtered)) return fail();
            wire->peer->setLocalDescription(rtc::Description::Type::Answer);
        }
    } catch (const std::exception &) { fail(); }
}
void RemoteTransport::addCandidates(const QJsonObject &payload) {
    if (!m_wire || !m_wire->trickle || m_wire->open) return;
    try { if (!m_wire->ingestIce(payload)) fail(); }
    catch (const std::exception &) { fail(); }
}
void RemoteTransport::answer(const QString &sdp) {
    if (!m_wire || !m_wire->viewer) return fail();
    const auto filtered = Network::filterCandidates(sdp, m_wire->local);
    if (!validSdp(filtered, m_wire->video)) return fail();
    try {
#ifdef PADESK_RTP
        if (m_wire->video) {
            const auto video = negotiateVideo(filtered, false);
            if (!video || video->mid != "screen" || video->payload != 102) return fail();
            m_wire->media.level = video->level;
            if (m_wire->media.ingress) m_wire->media.ingress->enableNack(video->nack);
        }
#endif
        if (!m_wire->applyRemote(filtered)) return fail();
    }
    catch (const std::exception &) { fail(); }
}
bool RemoteTransport::sendControl(const QJsonObject &data, bool movement) {
    if (!m_wire || !m_wire->open || (movement && !m_wire->viewer)) return false;
    const auto bytes = QJsonDocument(data).toJson(QJsonDocument::Compact);
    const auto &lane = m_wire->channels[movement ? Pointer : Control];
    if (bytes.size() > 4096 || !lane || !lane->isOpen() || lane->bufferedAmount() > (movement ? 8192 : 65536))
        return false;
    try { lane->send(bytes.toStdString()); return true; }
    catch (const std::exception &) { return false; }
}
bool RemoteTransport::writable() const {
    if (!m_wire || m_wire->viewer || !m_wire->open) return false;
    const auto &lane = m_wire->channels[ScreenData];
    return lane && lane->isOpen() && lane->bufferedAmount() <= 64 * 1024;
}
bool RemoteTransport::sendFrame(const QList<QByteArray> &packets) {
    if (!writable() || packets.isEmpty() || packets.size() > 65) return false;
    const auto &lane = m_wire->channels[ScreenData];
    try {
        for (const auto &packet : packets) {
            if (packet.isEmpty() || packet.size() > 16384 || lane->bufferedAmount() > 1152 * 1024) return false;
            lane->send(reinterpret_cast<const rtc::byte *>(packet.constData()), size_t(packet.size()));
        }
        return true;
    } catch (const std::exception &) { return false; }
}
#else
bool RemoteTransport::available() { return false; }
void RemoteTransport::close() {}
void RemoteTransport::negotiate(bool, const QString &, bool, bool, bool) { emit closed(); }
void RemoteTransport::addCandidates(const QJsonObject &) {}
void RemoteTransport::answer(const QString &) { emit closed(); }
bool RemoteTransport::sendControl(const QJsonObject &, bool) { return false; }
bool RemoteTransport::writable() const { return false; }
bool RemoteTransport::sendFrame(const QList<QByteArray> &) { return false; }
#endif
#ifdef PADESK_RTP
bool RemoteTransport::supportsVideo() { return true; }
#ifdef PADESK_SYNTHETIC_LINK
bool RemoteTransport::bindMeasurement(const QString &local, const QString &other) {
    if (m_wire || !Measurement::validPair(local, other)) return false;
    m_measureLocal = local; m_measurePeer = other;
    return true;
}
bool RemoteTransport::routeVerified() const {
    return m_wire && Measurement::routeMatches(m_wire->peer, m_measureLocal, m_measurePeer);
}
unsigned RemoteTransport::measurementNacks() const {
    return m_wire && m_wire->media.ingress ? m_wire->media.ingress->requests() : m_nacks;
}
unsigned RemoteTransport::measurementCompleted() const {
    return m_wire && m_wire->media.ingress ? m_wire->media.ingress->completedAfterRequest() : m_completed;
}
quint32 RemoteTransport::measurementBase() const {
    return m_wire && m_wire->media.packetInfo ? m_wire->media.packetInfo->startTimestamp : 0;
}
#endif
int RemoteTransport::videoLevel() const { return m_wire && m_wire->video ? m_wire->media.level : 0; }
bool RemoteTransport::sendVideo(const QByteArray &bytes, quint32 timestamp, bool idr) {
    if (!m_wire || !m_wire->open || m_wire->viewer || !m_wire->video ||
        !m_wire->media.track || !m_wire->media.track->isOpen() || !m_wire->media.packetInfo ||
        bytes.isEmpty() || bytes.size() > Screen::videoMaxBytes) return false;
    try {
        rtc::FrameInfo info(m_wire->media.packetInfo->startTimestamp + timestamp);
        info.isKeyFrame = idr;
        m_wire->media.track->sendFrame(reinterpret_cast<const rtc::byte *>(bytes.constData()), size_t(bytes.size()), info);
        return true;
    } catch (const std::exception &) { return false; }
}
void RemoteTransport::requestKeyframe() {
    if (!m_wire || !m_wire->viewer || !m_wire->media.track || !m_wire->open) return;
    try { m_wire->media.track->requestKeyframe(); } catch (const std::exception &) {}
}
#else
bool RemoteTransport::supportsVideo() { return false; }
int RemoteTransport::videoLevel() const { return 0; }
bool RemoteTransport::sendVideo(const QByteArray &, quint32, bool) { return false; }
void RemoteTransport::requestKeyframe() {}
#endif
} // namespace PaDesk


