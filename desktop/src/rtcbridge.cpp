#include "rtcbridge.h"
#include "crypto.h"
#include "network/iceguard.h"
#include <QJsonArray>
#include <QCoreApplication>
#include <QJsonDocument>
#include <QPointer>
#include <QRegularExpression>
#include <rtc/peerconnection.hpp>
#include <algorithm>
#include <atomic>
#include <variant>

namespace PaDesk {
namespace {
constexpr qsizetype frame = 16384;
constexpr qsizetype maxBlock = 4194304 + 40;
constexpr size_t highWater = 512 * 1024;
constexpr size_t lowWater = 256 * 1024;
constexpr int openingMs = 22000;
constexpr int progressMs = 90000;
constexpr int idleMs = 120000;
const QString noRoute = QStringLiteral("无法直连核心，已保留传输进度。请重试或切换到内网入口。");
const QString badFrame = QStringLiteral("核心文件通道的响应格式不正确。");
const QString interrupted = QStringLiteral("文件通道中断，已保留传输进度。可重试续传。");
} // namespace

struct RtcBridge::Session {
    RtcBridge *owner = nullptr; // Only accessed on the Qt event thread.
    std::shared_ptr<rtc::PeerConnection> peer;
    std::shared_ptr<rtc::DataChannel> channel;
    bool signaled = false, open = false;
    bool complete = false, offeredComplete = false, needsIce = false;
    QString sid, mid;
    std::atomic<qsizetype> queuedBytes = 0;
    std::atomic<bool> overflow = false;

    template <class Work>
    static void post(const std::weak_ptr<Session> &weak, Work work) {
        auto *app = QCoreApplication::instance();
        if (!app || weak.expired()) return;
        QMetaObject::invokeMethod(app, [weak, work = std::move(work)]() mutable {
            const auto s = weak.lock();
            if (!s || !s->owner || s->owner->m_session != s) return;
            work(*s->owner);
        }, Qt::QueuedConnection);
    }
};

RtcBridge::RtcBridge(Api *api)
    : RtcBridge(api, [api](const QJsonObject &offer, Api::Callback callback) {
        api->post("/rtc/offer", offer, std::move(callback));
    }, false) {
    connect(api, &Api::sessionReset, this, &RtcBridge::clear);
    api->setChunkHandler([this](const QByteArray &method, const QString &path, const QByteArray &body,
                                const QByteArray &sha, Api::Callback callback) {
        enqueue(method, path, body, sha, std::move(callback));
    });
}
RtcBridge::RtcBridge(QObject *parent, SignalOffer offer, bool loopback)
    : QObject(parent), m_offer(std::move(offer)), m_loopback(loopback) {
    m_timeout.setSingleShot(true);
    connect(&m_timeout, &QTimer::timeout, this, [this] {
        if (m_queue.empty()) closeTransport();
        else abortChannel(m_queue.front().headerSent ? interrupted : noRoute);
    });
}
RtcBridge::~RtcBridge() { clear(); }
void RtcBridge::clear() {
    m_queue.clear();
    m_legacy = false;
    closeTransport();
}
void RtcBridge::closeTransport() {
    m_timeout.stop();
    if (!m_session) return;
    auto old = std::move(m_session);
    old->owner = nullptr;
    try {
        if (old->channel) old->channel->resetCallbacks();
        if (old->peer) old->peer->resetCallbacks();
        if (old->channel) old->channel->close();
        if (old->peer) old->peer->close();
    } catch (const std::exception &) {
        // A failed transport is already unusable. No SDP, addresses or tokens go to logs.
    }
}
void RtcBridge::enqueue(const QByteArray &method, const QString &path, const QByteArray &body,
                        const QByteArray &hash, Api::Callback done) {
    static const QRegularExpression validPath(
        QStringLiteral(R"(\A/transfers/([0-9a-f-]{36})/chunks/(?:0|[1-9][0-9]{0,9})\z)"));
    static const QRegularExpression digest(QStringLiteral(R"(\A[0-9a-f]{64}\z)"));
    if (!isId(validPath.match(path).captured(1)) ||
        (method != "GET" && method != "PUT") || (method == "GET" && (!body.isEmpty() || !hash.isEmpty())) ||
        (method == "PUT" && (body.size() < 40 || body.size() > maxBlock ||
                             !digest.match(QString::fromLatin1(hash)).hasMatch()))) {
        done({400, {}, {}, QStringLiteral("附件块参数不正确。"), {}});
        return;
    }
    if (m_queue.size() >= 4) {
        done({429, {}, {}, QStringLiteral("传输队列繁忙，请稍后重试。"), {}});
        return;
    }
    m_queue.push_back({method, path, body, hash, std::move(done), 0, false, -1, {}});
    if (m_queue.size() == 1) run();
}
void RtcBridge::run() {
    if (m_queue.empty()) {
        if (m_session) m_timeout.start(idleMs);
        return;
    }
    if (!m_session) connectChannel();
    else if (m_session->open) pump();
}
void RtcBridge::connectChannel() {
    m_timeout.start(openingMs);
    try {
        auto state = std::make_shared<Session>();
        state->owner = this;
        m_session = state;
        const std::weak_ptr<Session> weak = state;
        rtc::Configuration config;
        config.disableAutoNegotiation = true;
        config.maxMessageSize = frame;
        if (m_loopback) config.bindAddress = "127.0.0.1";
        else config.iceServers.emplace_back("stun:stun.cloudflare.com:3478");
        auto &peer = state->peer;
        peer = std::make_shared<rtc::PeerConnection>(config);
        auto failed = [weak] {
            Session::post(weak, [](RtcBridge &self) {
                self.abortChannel(self.m_queue.empty() || !self.m_queue.front().headerSent ? noRoute : interrupted);
            });
        };
        peer->onStateChange([failed](rtc::PeerConnection::State value) {
            using State = rtc::PeerConnection::State;
            if (value == State::Failed || value == State::Closed || value == State::Disconnected) failed();
        });
        peer->onGatheringStateChange([weak](rtc::PeerConnection::GatheringState value) {
            if (value == rtc::PeerConnection::GatheringState::Complete)
                Session::post(weak, [](RtcBridge &self) { self.gathered(); });
        });
        peer->onDataChannel([failed](std::shared_ptr<rtc::DataChannel>) { failed(); });
        auto &channel = state->channel;
        channel = peer->createDataChannel("pacore-files-v1");
        channel->setBufferedAmountLowThreshold(lowWater);
        channel->onOpen([weak] {
            Session::post(weak, [](RtcBridge &self) {
                self.m_session->open = true;
                self.run();
            });
        });
        channel->onClosed(failed);
        channel->onError([failed](const std::string &) { failed(); });
        channel->onBufferedAmountLow([weak] {
            Session::post(weak, [](RtcBridge &self) { self.pump(); });
        });
        channel->onMessage([weak](rtc::message_variant data) {
            const auto session = weak.lock();
            if (!session || session->overflow.load()) return;
            const bool binary = std::holds_alternative<rtc::binary>(data);
            const auto length = static_cast<qsizetype>(std::visit([](const auto &b) { return b.size(); }, data));
            // Account for the queued callback as well as bytes, including adversarial small frames.
            const auto cost = length + 128;
            if (length <= 0 || length > (binary ? frame : 4096) ||
                session->queuedBytes.fetch_add(cost) + cost > maxBlock + 128 * 1024) {
                if (!session->overflow.exchange(true))
                    Session::post(weak, [](RtcBridge &self) { self.abortChannel(badFrame, 400); });
                return;
            }
            auto bytes = std::visit([](const auto &b) {
                return QByteArray(reinterpret_cast<const char *>(b.data()), static_cast<qsizetype>(b.size()));
            }, data);
            Session::post(weak, [binary, cost, bytes = std::move(bytes)](RtcBridge &self) mutable {
                self.m_session->queuedBytes.fetch_sub(cost);
                self.receive(std::move(bytes), binary);
            });
        });
        peer->setLocalDescription(rtc::Description::Type::Offer);
        if (!m_legacy) {
            // Allow the first batch of local host candidates to arrive. Do
            // not hold a LAN path hostage to an unreachable external STUN.
            QTimer::singleShot(20, this, [weak] {
                Session::post(weak, [](RtcBridge &self) { self.gathered(false); });
            });
        }
    } catch (const std::exception &) {
        abortChannel(noRoute);
    }
}
void RtcBridge::gathered(bool complete) {
    if (!m_session || m_queue.empty() || m_session->open) return;
    if (complete) m_session->complete = true;
    if (m_session->signaled) return finishIce();
    if (!m_session->complete && m_legacy) return;
    try {
        const auto description = m_session->peer->localDescription();
        if (!description) {
            if (m_session->complete) abortChannel(noRoute);
            return;
        }
        const auto sdp = QString::fromStdString(description->generateSdp());
        QJsonObject offer{{"type", "offer"}, {"sdp", sdp}};
        const bool fast = !m_legacy;
        if (fast) offer.insert("trickle",true);
        if (sdp.isEmpty() || compact(offer).size() > 65536) return abortChannel(badFrame,400);
        m_session->offeredComplete = m_session->complete;
        m_session->signaled = true;
        const std::weak_ptr<Session> weak = m_session;
        m_offer(offer, [weak,fast](Response response) {
            const auto session = weak.lock();
            if (!session || !session->owner || session->owner->m_session != session) return;
            auto *self = session->owner;
            if (!response.ok()) {
                if (fast && response.status == 400) {
                    // A strict v1 bridge accepts a full offer without extensions.
                    self->m_legacy = true;
                    session->signaled = false;
                    self->gathered(false);
                    return;
                }
                const int status = response.status == 408 || response.status == 502 ||
                    response.status == 503 || response.status == 504 ? 0 : response.status;
                return self->abortChannel(status ? response.error : noRoute, status);
            }
            const auto sdp = Network::filterCandidates(response.json["sdp"].toString(),self->m_loopback);
            if (response.json["type"] != "answer" || sdp.isEmpty() || sdp.toUtf8().size() > 65536)
                return self->abortChannel(badFrame, 400);
            if (fast && response.json.contains("sid")) {
                static const QRegularExpression sid(QStringLiteral(R"(\A[0-9a-f]{64}\z)"));
                session->sid = response.json["sid"].toString();
                if (!sid.match(session->sid).hasMatch() || !response.json["complete"].isBool())
                    return self->abortChannel(badFrame, 400);
                session->needsIce = !session->offeredComplete || !response.json["complete"].toBool();
            }
            try {
                rtc::Description answer(sdp.toStdString(), rtc::Description::Type::Answer);
                const auto fingerprint = answer.fingerprint();
                if (!fingerprint || fingerprint->algorithm < rtc::CertificateFingerprint::Algorithm::Sha256 ||
                    answer.mediaCount() != 1 || !answer.hasApplication() || !answer.application() ||
                    answer.application()->isRemoved() || !answer.application()->sctpPort())
                    return self->abortChannel(badFrame,400);
                session->mid = QString::fromStdString(answer.application()->mid());
                session->peer->setRemoteDescription(std::move(answer));
                self->finishIce();
            } catch (const std::exception &) {
                self->abortChannel(badFrame,400);
            }
        });
    } catch (const std::exception &) { abortChannel(noRoute); }
}

void RtcBridge::finishIce() {
    if (!m_session || !m_session->complete || !m_session->needsIce || m_session->open) return;
    m_session->needsIce = false;
    const std::weak_ptr<Session> weak = m_session;
    try {
        const auto local = m_session->peer->localDescription();
        if (!local) return abortChannel(noRoute);
        QJsonObject update{{"type","ice"},{"sid",m_session->sid},
                           {"sdp",QString::fromStdString(local->generateSdp())}};
        if (compact(update).size() > 65536) return abortChannel(badFrame,400);
        m_offer(update, [weak](Response response) {
            const auto session = weak.lock();
            if (!session || !session->owner || session->owner->m_session != session || session->open) return;
            auto *self = session->owner;
            if (!response.ok()) {
                if (response.status == 401 || response.status == 403)
                    return self->abortChannel(response.error,response.status);
                return; // The first ICE candidates are still usable until the connection deadline.
            }
            const auto body = response.json;
            if (body["type"] != "ice" || body["sid"] != session->sid ||
                !body["complete"].toBool() || !body["candidates"].isArray() ||
                body["candidates"].toArray().size() > 64) return self->abortChannel(badFrame,400);
            try {
                const auto remote = session->peer->remoteDescription();
                for (const auto &value : body["candidates"].toArray()) {
                    const auto obj = value.toObject();
                    const auto raw = obj["candidate"].toString();
                    if (!Network::safeCandidate(raw,self->m_loopback)) continue;
                    if (obj["sdpMLineIndex"].toInt(-1) != 0 ||
                        obj["sdpMid"] != session->mid) return self->abortChannel(badFrame,400);
                    rtc::Candidate candidate(raw.toStdString(),session->mid.toStdString());
                    if (remote && remote->hasCandidate(candidate)) continue;
                    session->peer->addRemoteCandidate(std::move(candidate));
                }
            } catch (const std::exception &) { self->abortChannel(badFrame,400); }
        });
    } catch (const std::exception &) { abortChannel(noRoute); }
}
void RtcBridge::pump() {
    if (!m_session || !m_session->open || m_queue.empty()) return;
    auto &item = m_queue.front();
    if (item.expecting >= 0) return;
    try {
        const auto &channel = m_session->channel;
        if (!channel || !channel->isOpen()) return abortChannel(interrupted);
        if (!item.headerSent) {
            const auto header = compact({{"op", QString::fromLatin1(item.method)}, {"path", item.path},
                                         {"size", item.body.size()}, {"sha", QString::fromLatin1(item.sha)}});
            item.headerSent = true;
            channel->send(header.toStdString());
            m_timeout.start(progressMs);
        }
        const auto maxFrame = qMin(frame, static_cast<qsizetype>(channel->maxMessageSize()));
        if (maxFrame <= 0) return abortChannel(badFrame, 400);
        while (item.sent < item.body.size() && channel->bufferedAmount() < highWater) {
            const auto amount = qMin(maxFrame, item.body.size() - item.sent);
            // libdatachannel's false return means accepted into the send buffer.
            channel->send(reinterpret_cast<const rtc::byte *>(item.body.constData() + item.sent),
                          static_cast<size_t>(amount));
            item.sent += amount;
            m_timeout.start(progressMs);
        }
    } catch (const std::exception &) { abortChannel(interrupted); }
}
void RtcBridge::receive(QByteArray bytes, bool binary) {
    if (m_queue.empty() || !m_queue.front().headerSent) return abortChannel(badFrame, 400);
    auto &item = m_queue.front();
    if (item.sent != item.body.size()) return abortChannel(badFrame, 400);
    m_timeout.start(progressMs);
    if (!binary) {
        if (item.expecting >= 0) return abortChannel(badFrame, 400);
        const auto head = QJsonDocument::fromJson(bytes).object();
        const auto status = head["status"].toInt(-1);
        const auto length = head["size"].toInteger(-1);
        if (length < 0 || length > maxBlock || status < 200 || status > 599 ||
            (status >= 300 && status < 400)) return abortChannel(badFrame, 400);
        item.reply.status = status;
        if (status >= 400 || item.method == "PUT") {
            if (length != 0) return abortChannel(badFrame, 400);
            if (status >= 400) item.reply.error = status == 507 ? QStringLiteral("核心存储空间不足。")
                : QStringLiteral("核心拒绝该文件块（%1）。").arg(status);
            return complete(std::move(item.reply));
        }
        static const QRegularExpression digest(QStringLiteral(R"(\A[0-9a-f]{64}\z)"));
        const auto hash = head["sha"].toString();
        if (length < 40 || !digest.match(hash).hasMatch()) return abortChannel(badFrame, 400);
        item.reply.sha = hash.toLatin1();
        item.reply.data.reserve(length);
        item.expecting = length;
    } else {
        if (bytes.isEmpty() || bytes.size() > frame || item.expecting < 0 ||
            bytes.size() > item.expecting - item.reply.data.size()) return abortChannel(badFrame, 400);
        item.reply.data.append(bytes);
        if (item.reply.data.size() == item.expecting) complete(std::move(item.reply));
    }
}
void RtcBridge::complete(Response reply) {
    auto done = std::move(m_queue.front().done);
    m_queue.pop_front();
    m_timeout.stop();
    done(std::move(reply));
    run();
}
void RtcBridge::abortChannel(const QString &reason, int status) {
    closeTransport();
    std::deque<Operation> queue;
    queue.swap(m_queue);
    for (auto &operation : queue) {
        Response reply;
        reply.status = status;
        reply.error = reason;
        // An interrupted GET can safely switch transports. An ambiguous PUT
        // must first reconcile the server's received bitmap.
        reply.noRtcRoute = (!operation.headerSent || operation.method == "GET") && status == 0;
        operation.done(std::move(reply));
    }
}
} // namespace PaDesk
