#include "filelink.h"
#include "crypto.h"
#include "files.h"
#include "iceguard.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QRegularExpression>
#include <rtc/peerconnection.hpp>
#include <atomic>
#include <variant>

namespace PaDesk::Network {
namespace {
using Peer = rtc::PeerConnection;
using Channel = std::shared_ptr<rtc::DataChannel>;
constexpr qsizetype frameSize = 16384;
constexpr qsizetype maxChunk = Files::chunkSize + 40;
constexpr size_t sendWindow = 512 * 1024;
constexpr int connectMs = 6500;
constexpr int idleMs = 40000;
constexpr int progressMs = 10000;
constexpr auto label = "padesk-files-v1";
constexpr auto historyLabel = "padesk-history-v1";
} // namespace

struct FileLink::Wire final : public std::enable_shared_from_this<Wire> {
    FileLink *owner = nullptr; // Qt thread only
    std::shared_ptr<Peer> peer;
    Channel channel;
    std::atomic<qsizetype> pending{0};
    std::atomic_bool overflow{false};
    bool history = false;

    template<class Work>
    static void post(const std::weak_ptr<Wire> &weak, Work work) {
        auto *app = QCoreApplication::instance();
        if (!app || weak.expired()) return;
        QMetaObject::invokeMethod(app, [weak, work = std::move(work)]() mutable {
            const auto state = weak.lock();
            if (state && state->owner && state->owner->m_wire == state)
                work(*state->owner);
        }, Qt::QueuedConnection);
    }

    void attach(const Channel &dc) {
        const auto policy = dc->reliability();
        if (channel || dc->label() != (history ? historyLabel : label) || policy.unordered ||
            policy.maxPacketLifeTime || policy.maxRetransmits) return owner->rejectFrame();
        channel = dc;
        const auto weak = weak_from_this();
        auto closed = [weak] { post(weak, [](FileLink &link) { link.fail(); }); };
        dc->onClosed(closed);
        dc->onError([closed](const std::string &) { closed(); });
        dc->setBufferedAmountLowThreshold(sendWindow / 4);
        dc->onBufferedAmountLow([weak] {
            post(weak, [](FileLink &link) { link.drain(); });
        });
        dc->onOpen([weak] { post(weak, [](FileLink &link) { link.opened(); }); });
        dc->onMessage([weak](rtc::message_variant data) {
            const auto state = weak.lock();
            if (!state || state->overflow.load()) return;
            const bool binary = std::holds_alternative<rtc::binary>(data);
            const auto n = qsizetype(std::visit([](const auto &msg) { return msg.size(); }, data));
            const auto cost = n + 160;
            if (n <= 0 || n > (binary ? frameSize : 512) ||
                state->pending.fetch_add(cost) + cost > (state->history ? 17 * 1024 * 1024 : maxChunk + 192 * 1024)) {
                if (!state->overflow.exchange(true)) post(weak, [](FileLink &link) { link.fail(); });
                return;
            }
            auto bytes = std::visit([](const auto &msg) {
                return QByteArray(reinterpret_cast<const char *>(msg.data()), qsizetype(msg.size()));
            }, data);
            post(weak, [cost, binary, bytes = std::move(bytes)](FileLink &link) mutable {
                link.m_wire->pending.fetch_sub(cost);
                link.handle(binary, std::move(bytes));
            });
        });
        if (dc->isOpen()) owner->opened();
    }
};

FileLink::FileLink(bool requester, bool loopback, QObject *parent, bool history)
    : QObject(parent), m_requester(requester), m_loopback(loopback), m_history(history) {
    m_lifetime.setSingleShot(true);
    m_batch.setSingleShot(true);
    m_drain.setSingleShot(true);
    connect(&m_lifetime, &QTimer::timeout, this, &FileLink::fail);
    connect(&m_batch, &QTimer::timeout, this, &FileLink::flushLocal);
    connect(&m_drain, &QTimer::timeout, this, &FileLink::drain);
}
FileLink::~FileLink() { close(); }

void FileLink::begin(const QString &remoteOffer) {
    if (m_closed || m_wire || m_requester != remoteOffer.isEmpty()) return rejectFrame();
    m_lifetime.start(connectMs);
    try {
        auto state = std::make_shared<Wire>();
        state->owner = this;
        state->history = m_history;
        m_wire = state;
        const std::weak_ptr<Wire> weak = state;
        rtc::Configuration config;
        config.disableAutoNegotiation = true;
        config.maxMessageSize = size_t(frameSize);
        if (m_loopback) config.bindAddress = "127.0.0.1";
        else config.iceServers.emplace_back("stun:stun.cloudflare.com:3478");
        auto &pc = state->peer;
        pc = std::make_shared<Peer>(config);
        pc->onStateChange([weak](Peer::State s) {
            if (s == Peer::State::Failed || s == Peer::State::Closed || s == Peer::State::Disconnected)
                Wire::post(weak, [](FileLink &link) { link.fail(); });
        });
        pc->onLocalDescription([weak](rtc::Description description) {
            Wire::post(weak, [sdp = QString::fromStdString(description.generateSdp())](FileLink &link) {
                if (link.m_local || sdp.isEmpty() || sdp.size() > 65536) return link.rejectFrame();
                link.m_local = true;
                emit link.localSignal(link.m_requester ? "offer" : "answer", {{"sdp", sdp}});
                if (!link.m_closed && (!link.m_localIce.isEmpty() || link.m_gathered)) link.m_batch.start(0);
            });
        });
        pc->onLocalCandidate([weak](rtc::Candidate candidate) {
            Wire::post(weak, [raw = QString::fromStdString(candidate.candidate()),
                              mid = QString::fromStdString(candidate.mid())](FileLink &link) {
                if (link.ready() || link.m_sentEnd || !safeCandidate(raw, link.m_loopback)) return;
                if (link.m_localIce.size() >= 64) return link.rejectFrame();
                link.m_localIce.append(QJsonObject{{"candidate", raw}, {"sdpMid", mid},
                                                   {"sdpMLineIndex", 0}});
                if (link.m_local && !link.m_batch.isActive()) link.m_batch.start(12);
            });
        });
        pc->onGatheringStateChange([weak](Peer::GatheringState s) {
            if (s == Peer::GatheringState::Complete) Wire::post(weak, [](FileLink &link) {
                link.m_gathered = true;
                if (link.m_local) link.m_batch.start(0);
            });
        });
        pc->onDataChannel([weak](Channel channel) {
            Wire::post(weak, [channel = std::move(channel)](FileLink &link) {
                try {
                    if (link.m_requester) return link.rejectFrame();
                    link.m_wire->attach(channel);
                } catch (...) { link.fail(); }
            });
        });
        if (m_requester) {
            state->attach(pc->createDataChannel(m_history ? historyLabel : label));
            pc->setLocalDescription(rtc::Description::Type::Offer);
        } else {
            applyRemote(remoteOffer);
            if (!m_closed) pc->setLocalDescription(rtc::Description::Type::Answer);
        }
    } catch (...) { fail(); }
}

void FileLink::applyRemote(const QString &sdp) {
    const auto clean = filterCandidates(sdp, m_loopback);
    if (clean.isEmpty() || m_remote || !m_wire) return rejectFrame();
    rtc::Description description(clean.toStdString(), m_requester ?
        rtc::Description::Type::Answer : rtc::Description::Type::Offer);
    const auto fingerprint = description.fingerprint();
    if (!description.hasApplication() || description.hasAudioOrVideo() ||
        description.mediaCount() != 1 || !description.application() ||
        description.application()->isRemoved() || !description.application()->sctpPort() ||
        !fingerprint || fingerprint->algorithm < rtc::CertificateFingerprint::Algorithm::Sha256 ||
        !description.iceUfrag() || description.iceUfrag()->size() < 4 ||
        description.iceUfrag()->size() > 256 || !description.icePwd() ||
        description.icePwd()->size() < 22 || description.icePwd()->size() > 256) return rejectFrame();
    m_mid = QString::fromStdString(description.application()->mid());
    if (m_mid.isEmpty() || m_mid.size() > 64) return rejectFrame();
    m_wire->peer->setRemoteDescription(std::move(description));
    m_remote = true;
    flushRemote();
}

void FileLink::answer(const QString &sdp) {
    if (!m_requester || !m_wire || !m_local || m_closed) return rejectFrame();
    try { applyRemote(sdp); }
    catch (...) { fail(); }
}

void FileLink::candidates(const QJsonObject &payload) {
    if (m_closed || ready()) return;
    if (!payload["candidates"].isArray() || !payload["complete"].isBool()) return rejectFrame();
    const auto values = payload["candidates"].toArray();
    if (values.size() > 16) return rejectFrame();
    for (const auto &v : values) {
        const auto ice = v.toObject();
        const auto raw = ice["candidate"].toString();
        if (m_seen.contains(raw) || !safeCandidate(raw, m_loopback)) continue;
        if (m_seen.size() >= 64 || ice["sdpMLineIndex"].toInt(-1) != 0 ||
            ice["sdpMid"].toString().size() > 64) return rejectFrame();
        m_seen.insert(raw);
        m_remoteIce.append(ice);
    }
    if (m_remote) flushRemote();
}
void FileLink::flushRemote() {
    if (!m_remote || !m_wire || m_closed || m_open) return;
    try {
        for (const auto &v : std::as_const(m_remoteIce)) {
            const auto ice = v.toObject();
            if (ice["sdpMid"].toString() != m_mid) return rejectFrame();
            rtc::Candidate c(ice["candidate"].toString().toStdString(), m_mid.toStdString());
            if (c.transportType() != rtc::Candidate::TransportType::Udp ||
                (!c.isResolved() && !c.resolve(rtc::Candidate::ResolveMode::Simple))) continue;
            m_wire->peer->addRemoteCandidate(std::move(c));
        }
        m_remoteIce = {};
    } catch (...) { fail(); }
}
void FileLink::flushLocal() {
    if (m_closed || !m_local || m_open || m_sentEnd) return;
    while (!m_localIce.isEmpty() || (m_gathered && !m_sentEnd)) {
        QJsonArray batch;
        while (!m_localIce.isEmpty() && batch.size() < 16) batch.append(m_localIce.takeAt(0));
        m_sentEnd = m_gathered && m_localIce.isEmpty();
        emit localSignal("ice", {{"candidates", batch}, {"complete", m_sentEnd}});
        if (m_closed) return;
    }
}

void FileLink::opened() {
    if (m_open || m_closed || !m_wire || !m_wire->channel || !m_wire->channel->isOpen()) return;
    m_open = true;
    m_batch.stop();
    m_lifetime.start(idleMs);
    emit connected();
}

bool FileLink::request(int index, qint64 bytes) {
    if (!m_requester || !ready() || index < 0 || bytes <= 0 || bytes > Files::chunkSize ||
        m_index >= 0) return false;
    m_index = index;
    m_expected = bytes + 40;
    m_lifetime.start(progressMs);
    try {
        m_wire->channel->send(compact({{"get",index}}).toStdString());
        return true;
    } catch (...) { return false; }
}

void FileLink::handle(bool binary, QByteArray bytes) {
    if (!ready()) return fail();
    if (m_history) {
        if (!binary || bytes.isEmpty() || bytes.size() > 16384) return rejectFrame();
        m_lifetime.start(progressMs);
        emit historyFrame(bytes);
        return;
    }
    if (binary) {
        if (!m_requester || m_hash.isEmpty() || m_index < 0 ||
            bytes.size() > m_expected - m_cipher.size()) return rejectFrame();
        m_lifetime.start(progressMs);
        m_cipher.append(bytes);
        if (m_cipher.size() == m_expected) {
            const auto i = m_index;
            m_index = -1;
            m_expected = 0;
            m_lifetime.start(idleMs);
            const auto complete = std::move(m_cipher);
            const auto digest = std::move(m_hash);
            m_cipher.clear();
            m_hash.clear();
            emit received(i, complete, digest);
        }
        return;
    }
    const auto head = QJsonDocument::fromJson(bytes).object();
    if (!m_requester) {
        const auto index = head["get"].toInt(-1);
        if (m_index >= 0 || head.size() != 1 || index < 0) return rejectFrame();
        m_index = index;
        m_lifetime.start(progressMs);
        emit requested(index);
        return;
    }
    static const QRegularExpression validHash(QStringLiteral(R"(\A[0-9a-f]{64}\z)"));
    const auto digest = head["sha"].toString();
    if (!m_hash.isEmpty() || m_index < 0 || head.size() != 3 ||
        head["index"].toInt(-1) != m_index || head["size"].toInteger(-1) != m_expected ||
        !validHash.match(digest).hasMatch()) return rejectFrame();
    m_hash = digest.toLatin1();
    m_cipher.reserve(m_expected);
    m_lifetime.start(progressMs);
}

void FileLink::reply(int index, const QByteArray &cipher, const QByteArray &hash) {
    if (!ready() || m_requester || index < 0 || index != m_index || !m_cipher.isEmpty() ||
        cipher.size() < 41 || cipher.size() > maxChunk || hash.size() != 64) return rejectFrame();
    m_cipher = cipher;
    m_sent = 0;
    try {
        const auto head = compact({{"index",index},{"size",cipher.size()},{"sha",QString::fromLatin1(hash)}});
        m_wire->channel->send(head.toStdString());
        drain();
    } catch (...) { fail(); }
}

void FileLink::sendHistory(QList<QByteArray> frames) {
    if (!m_history || !ready() || !m_frames.isEmpty() || frames.isEmpty()) return rejectFrame();
    m_frames = std::move(frames);
    drain();
}
void FileLink::drain() {
    if (!ready() || (m_history ? m_frames.isEmpty() : (m_requester || m_cipher.isEmpty()))) return;
    const auto &channel = m_wire->channel;
    try {
        while (!m_frames.isEmpty()) {
            const auto &frame = m_frames.constFirst();
            if (frame.isEmpty() || frame.size() > 16384) return rejectFrame();
            if (channel->bufferedAmount() > sendWindow - size_t(frame.size())) { m_drain.start(35); return; }
            channel->send(reinterpret_cast<const rtc::byte *>(frame.constData()), size_t(frame.size()));
            m_frames.removeFirst();
            m_lifetime.start(progressMs);
        }
        while (m_sent < m_cipher.size()) {
            const auto n = qMin<qsizetype>(frameSize, m_cipher.size() - m_sent);
            if (channel->bufferedAmount() > sendWindow - size_t(n)) {
                // Low-water callbacks normally wake first. The timer also
                // covers a threshold crossing just before this branch.
                m_drain.start(35);
                return;
            }
            channel->send(reinterpret_cast<const rtc::byte *>(m_cipher.constData() + m_sent), size_t(n));
            m_sent += n;
            m_lifetime.start(progressMs);
        }
        m_index = -1;
        m_cipher.clear();
        m_drain.stop();
        m_lifetime.start(idleMs);
    } catch (...) { fail(); }
}

void FileLink::close() {
    m_frames.clear();
    m_open = false;
    m_closed = true;
    m_batch.stop();
    m_drain.stop();
    m_lifetime.stop();
    auto state = std::move(m_wire);
    if (!state) return;
    state->owner = nullptr;
    try {
        if (state->channel) state->channel->resetCallbacks();
        if (state->peer) state->peer->resetCallbacks();
        if (state->channel) state->channel->close();
        if (state->peer) state->peer->close();
    } catch (...) {}
}
void FileLink::fail() {
    if (m_closed) return;
    close();
    emit failed();
}
} // namespace PaDesk::Network
