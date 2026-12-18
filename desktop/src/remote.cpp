#include "remote.h"
#include "desk.h"
#include <QDateTime>
#include <QGuiApplication>
#include <QJsonArray>
#include <QMutex>
#include <QMutexLocker>
#include <QPointer>
#include <cmath>

namespace PaDesk {
struct ScreenBuffer {
    QMutex mutex;
    QImage image;
};
namespace {
class FrameProvider final : public QQuickImageProvider {
public:
    explicit FrameProvider(std::shared_ptr<ScreenBuffer> buffer)
        : QQuickImageProvider(QQuickImageProvider::Image), m_buffer(std::move(buffer)) {}
    QImage requestImage(const QString &, QSize *size, const QSize &) override {
        QMutexLocker lock(&m_buffer->mutex);
        if (size) *size = m_buffer->image.size();
        return m_buffer->image;
    }
private:
    std::shared_ptr<ScreenBuffer> m_buffer;
};
const auto lost = QStringLiteral("远程会话连接中断。");
const auto denied = QStringLiteral("只能连接同账号下已批准的在线设备。");
const auto protectedDesktop = QStringLiteral("桌面已锁定、切换或不可交互，共享已停止。");
} // namespace

Remote::Remote(Desk *desk) : QObject(desk), m_desk(desk), m_buffer(std::make_shared<ScreenBuffer>()) {
    m_clock.start();
    m_timer.setInterval(180);
    m_capture.setTimerType(Qt::PreciseTimer);
    m_moveTimer.setInterval(12);
    m_moveTimer.setSingleShot(true);
    connect(&m_moveTimer, &QTimer::timeout, this, &Remote::flushMove);
    connect(&m_timer, &QTimer::timeout, this, &Remote::tick);
    connect(&m_capture, &QTimer::timeout, this, &Remote::capture);
    connect(desk, &Desk::signalReceived, this, &Remote::onEvent);
    connect(desk, &Desk::devicesChanged, this, [this] {
        if (m_state != "idle" && !ownPeer(m_peer)) finish(denied, false);
    });
    connect(&desk->m_api, &Api::sessionReset, this, [this] {
        m_seen.clear();
        finish({}, false);
    });
    connect(&m_home, &RemoteHome::closed, this, [this] {
        finish(QStringLiteral("PaCore 中转连接已中断。"));
    });
    connect(&m_home, &RemoteHome::authenticated, this, &Remote::onOpened);
    connect(&m_home, &RemoteHome::input, this, &Remote::onControl);
    connect(&m_transport, &RemoteTransport::closed, this, [this] {
        if (m_homeSelected) return;
        // A failed initial negotiation may still be followed by the viewer's
        // authenticated home request. An active session always ends immediately.
        if (m_state == "connecting" && m_host && m_accepted && m_offerHome && m_clock.elapsed() < m_homeUntil) {
            m_directFailed = true;
            m_deadline = qMin(m_deadline, m_homeUntil);
            return;
        }
        finish(lost);
    });
    connect(&m_transport, &RemoteTransport::localDescription, this, [this](const QString &sdp) {
        if (m_state != "connecting" || !m_accepted || m_homeSelected || m_directFailed) return;
        signalPeer(m_role == "viewer" ? "offer" : "answer", {{"sdp", sdp}});
    });
    connect(&m_transport, &RemoteTransport::localCandidates, this, [this](const QJsonObject &batch) {
        if (m_trickle && m_accepted && m_state == "connecting") signalPeer("ice", batch);
    });
    connect(&m_transport, &RemoteTransport::opened, this, [this] {
        if (!m_homeSelected && !m_directFailed) onOpened();
    });
    connect(&m_transport, &RemoteTransport::input, this, &Remote::onControl);
    connect(&m_transport, &RemoteTransport::fragment, this, &Remote::onFragment);
    connect(&m_transport, &RemoteTransport::videoFrame, this, &Remote::onVideo);
    connect(&m_transport, &RemoteTransport::videoLoss, this, [this] {
        if (!videoActive() || m_host || m_role != "viewer") return;
        ++m_dropped;
        ++m_videoMisses;
        requestIDR();
    });
    connect(&m_transport, &RemoteTransport::keyframeRequested, this, [this] {
        if (m_video && m_host && !m_keyframe && m_recovery.accept(m_clock.elapsed())) {
            m_keyframe = true;
        }
    });
    if (auto *app = qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
        connect(app, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
            if (state != Qt::ApplicationActive && m_role == "viewer") focus(false);
        });
    }
}
Remote::~Remote() {
    m_input.close();
    if (m_host) m_host->close();
    m_transport.close();
    m_home.close();
    m_videoThread.quit();
    m_videoThread.wait();
}
QQuickImageProvider *Remote::createProvider() const { return new FrameProvider(m_buffer); }
bool Remote::ownPeer(const QString &peer) const {
    if (!m_desk->validPeer(peer)) return false;
    const auto device = m_desk->m_peers.value(peer);
    return device["mine"].toBool() && !device["pending"].toBool() &&
           (peer != m_peer || m_fingerprint.isEmpty() || device["fingerprint"].toString() == m_fingerprint);
}
bool Remote::loopback() const {
    const auto server = QUrl(m_desk->serverUrl()).host();
    return server == "127.0.0.1" || server == "::1";
}
void Remote::identify(const QString &id, const QString &session, const QString &role, bool control) {
    m_peer = id; m_sid = session; m_role = role; m_control = control;
    const auto peer = m_desk->m_peers.value(id);
    m_name = peer["name"].toString();
    m_fingerprint = peer["fingerprint"].toString();
    m_reason.clear();
    m_profile = {}; m_videoProfile = {};
    m_video = m_offerVideo = m_trickle = false;
    m_offerHome = m_homeSelected = m_directFailed = false;
    m_homeGrant.clear();
    m_homeUntil = 0;
    m_earlyIce.clear();
    m_accepted = false; m_hasOffer = false;
}
void Remote::transition(const QString &state, int timeout) {
    m_state = state;
    m_seconds = timeout;
    m_deadline = timeout ? m_clock.elapsed() + timeout * 1000 : 0;
    if (state != "idle") m_timer.start();
    if (m_desk->authenticated()) {
        const bool foreground = QGuiApplication::applicationState() == Qt::ApplicationActive;
        m_desk->m_events.setInterval(timeout > 0 ? 600 : (foreground || state == "active" ? 2000 : 8000));
    }
    emit changed();
}
void Remote::request(const QString &deviceId, bool wantControl) {
    if (m_state != "idle") return;
    if (!available() || !ownPeer(deviceId) || !m_desk->m_peers.value(deviceId)["online"].toBool())
        return m_desk->fail(denied);
    if (!m_desk->m_peers.value(deviceId)["capabilities"].toList().contains("remote-host-v1"))
        return m_desk->fail(QStringLiteral("对方没有启用受支持的远程桌面。"));
    identify(deviceId, newId(), "viewer", wantControl);
    transition("requesting", 45);
    QJsonArray formats{"jpeg-v1"};
    m_offerVideo = RemoteTransport::supportsVideo() && Screen::VideoDecoder::supported();
    if (m_offerVideo) formats.prepend("h264-rtp-v1");
    signalPeer("request", {{"control", wantControl}, {"formats", formats}, {"trickle", true}});
}
void Remote::respond(bool accept, bool allowControl) {
    if (m_state != "incoming" || m_role != "host") return;
    if (!accept || !canHost() || !ownPeer(m_peer) || m_clock.elapsed() >= m_deadline) {
        signalPeer("reject");
        return finish(QStringLiteral("已拒绝本次请求。"), false);
    }
    m_control = m_control && allowControl;
    m_host = m_hostFactory();
    // A native stop control and emergency shortcut must be active before permission is granted.
    const auto interrupted = [this, sid = m_sid] {
        QMetaObject::invokeMethod(this, [this, sid] {
            if (sid == m_sid) finish(QStringLiteral("本机已停止共享。"));
        }, Qt::QueuedConnection);
    };
    if (!m_host || !m_host->begin(m_name, m_control, interrupted) || !m_host->healthy()) {
        signalPeer("reject");
        const auto error = QStringLiteral("无法启用安全停止键或当前桌面不可共享，请以普通用户运行。");
        m_desk->fail(error);
        return finish(error, false);
    }
    m_accepted = true;
    transition("connecting", 35);
    m_video = m_offerVideo && Screen::VideoEncoder::supported();
    QJsonObject approval{{"control", m_control}, {"format", m_video ? "h264-rtp-v1" : "jpeg-v1"},
                         {"trickle", m_trickle}};
    if (m_offerHome) {
        approval.insert("home", true);
        m_homeGrant = newId();
        // The viewer decides by 12s. Allow a short margin for signalling.
        m_homeUntil = m_clock.elapsed() + 16000;
    }
    signalPeer("accept", approval);
}
void Remote::signalPeer(const QString &type, QJsonObject detail) {
    if (!ownPeer(m_peer) || !isId(m_sid)) return;
    const auto id = type == "accept" && !m_homeGrant.isEmpty() ? m_homeGrant : newId();
    detail["v"] = 1;
    detail["kind"] = "remote";
    detail["id"] = id;
    detail["from"] = m_desk->m_deviceId;
    detail["to"] = m_peer;
    detail["sid"] = m_sid;
    detail["t"] = type;
    detail["at"] = QDateTime::currentSecsSinceEpoch();
    const auto box = m_desk->m_identity.seal(detail, m_desk->m_keys.value(m_peer));
    if (!box) {
        if (type != "end" && type != "reject") finish(box.error, false);
        return;
    }
    m_desk->m_api.post("/sessions", {{"id", id}, {"kind", "remote"}, {"to", m_peer},
        {"payload", QString::fromLatin1(box.value)}}, [this, sid = m_sid, type](Response r) {
        if (m_homeSelected && (type == "answer" || type == "ice")) return;
        if (!r.ok() && m_sid == sid && type != "end" && type != "reject") finish(r.error, false);
    });
}
void Remote::onEvent(const QJsonObject &event) {
    if (!available()) return;
    const auto id = event["id"].toString(), peer = event["peer"].toString();
    if (!isId(id) || !ownPeer(peer) || m_seen.contains(id)) return;
    const qint64 now = m_clock.elapsed();
    m_seen.removeIf([now](auto it) { return now - it.value() > 125000; });
    if (m_seen.size() > 640) return;
    m_seen.insert(id, now);
    const auto handle = [this, id, peer](Response answer) {
        if (!answer.ok() || !ownPeer(peer) || answer.json["id"] != id || answer.json["from"] != peer ||
            answer.json["to"] != m_desk->m_deviceId || answer.json["kind"] != "remote") return;
        const auto message = m_desk->m_identity.openSignal(answer.json, m_desk->m_keys.value(peer));
        if (!message) return;
        const auto nowUtc = QDateTime::currentSecsSinceEpoch();
        const auto at = message.value["at"].toInteger();
        if (at < nowUtc - 45 || at > nowUtc + 15) return;
        onSignal(message.value);
    };
    if (event["signal"].isObject()) {
        const auto envelope = event["signal"].toObject();
        if (envelope["kind"] == "remote") handle({200, {}, {}, {}, envelope});
    } else m_desk->m_api.get("/sessions/" + id, handle);
}
void Remote::onSignal(const QJsonObject &payload) {
    const auto type = payload["t"].toString();
    const auto sid = payload["sid"].toString(), from = payload["from"].toString();
    if (!ownPeer(from) || !isId(sid)) return;
    if (type == "request") {
        if (m_state != "idle" || !canHost() || m_seen.contains(sid) || !payload["control"].isBool() ||
            !payload["formats"].toArray().contains("jpeg-v1")) return;
        m_seen.insert(sid, m_clock.elapsed());
        identify(from, sid, "host", payload["control"].toBool());
        m_offerHome = payload["home"].toBool();
        m_trickle = payload["trickle"].toBool();
        m_offerVideo = RemoteTransport::supportsVideo() && payload["formats"].toArray().contains("h264-rtp-v1");
        const auto left = payload["at"].toInteger() + 45 - QDateTime::currentSecsSinceEpoch();
        transition("incoming", qBound(1, int(left), 45));
        return;
    }
    if (sid != m_sid || from != m_peer || m_state == "idle") return;
    if (type == "end") return finish(QStringLiteral("对方已结束共享。"), false);
    if (type == "reject") return finish(QStringLiteral("对方拒绝了本次连接。"), false);
    if (m_clock.elapsed() > m_deadline && m_deadline) return finish(QStringLiteral("远程请求已超时。"));
    if (type == "home") return connectHome(payload);
    if (m_homeSelected || m_directFailed) return;
    if (type == "accept" && m_state == "requesting" && m_role == "viewer") {
        m_trickle = payload["trickle"].toBool();
        m_video = m_offerVideo && payload["format"] == "h264-rtp-v1";
        if ((!m_video && payload["format"] != "jpeg-v1") || !payload["control"].isBool() ||
            (payload["control"].toBool() && !m_control)) return finish(QStringLiteral("共享授权与原请求不一致。"));
        m_control = payload["control"].toBool();
        m_accepted = true;
        transition("connecting", 35);
        connectSession();
    } else if (type == "ice" && m_state == "connecting" && m_accepted && m_trickle) {
        if (m_role == "host" && !m_hasOffer) {
            if (m_earlyIce.size() >= 16 || payload["candidates"].toArray().size() > 16) return finish(lost);
            m_earlyIce.append(payload);
        } else m_transport.addCandidates(payload);
    } else if (type == "offer" && m_state == "connecting" && m_role == "host" && m_accepted && !m_hasOffer) {
        m_hasOffer = true;
        connectSession(payload["sdp"].toString());
    } else if (type == "answer" && m_state == "connecting" && m_role == "viewer" && m_accepted && !m_hasOffer) {
        m_hasOffer = true;
        m_transport.answer(payload["sdp"].toString());
    }
}
void Remote::connectSession(const QString &offer) {
    if (!m_accepted || !ownPeer(m_peer)) return finish(denied, false);
    m_transport.negotiate(m_role == "viewer", offer, loopback(), m_video, m_trickle);
    const auto pending = std::exchange(m_earlyIce, {});
    for (const auto &batch : pending) m_transport.addCandidates(batch);
}
void Remote::connectHome(const QJsonObject &payload) {
    if (m_state != "connecting" || m_role != "host" || !m_host || !m_accepted || !m_offerHome ||
        m_homeSelected || m_clock.elapsed() > m_homeUntil || payload["grant"] != m_homeGrant) return;
    if (!m_host->healthy()) return finish(protectedDesktop);
    auto key = unbase64(payload["key"].toString());
    if (key.size() != 32) {
        wipe(key);
        return finish(lost);
    }
    // The peer identity, sid, approval id and sealed key have all been
    // verified. Commit to exactly one path before any asynchronous work.
    m_homeSelected = true;
    m_transport.close();
    m_earlyIce.clear();
    m_trickle = m_video = m_offerVideo = false;
    m_profile = {960, 5, 55};
    m_host->showHomeRelay();
    transition("connecting", 25);
    m_home.start([this](const QJsonObject &offer, Api::Callback callback) {
        m_desk->m_api.post("/rtc/offer", offer, std::move(callback));
    }, loopback(), m_sid, m_homeGrant, m_peer, std::move(key));
}
void Remote::onOpened() {
    if (!m_accepted || m_state != "connecting" || !ownPeer(m_peer)) return finish(denied, false);
    if (m_deadline && m_clock.elapsed() >= m_deadline) return finish(QStringLiteral("远程请求已超时。"));
    if (m_role == "host" && (!m_host || !m_host->healthy())) return finish(protectedDesktop);
    m_lastPacket = m_lastAuth = m_lastStats = m_clock.elapsed();
    m_lastPing = m_lastStats - 2000;
    m_focused = false;
    if (m_host) {
        m_input.begin(m_control, [this](const Screen::Input &event) {
            if (!m_host || !m_host->apply(event)) {
                if (m_state == "active" && event.type != Screen::Input::Up && event.type != Screen::Input::KeyUp) {
                    const auto session = m_sid;
                    QTimer::singleShot(0, this, [this, session] { if (m_sid == session) finish(protectedDesktop); });
                }
                return false;
            }
            return true;
        });
    }
    transition("active");
    if (m_video) startVideo();
    else if (m_host) {
        m_capture.start(1000 / m_profile.fps);
        capture();
    } else {
        setQuality(m_profile.width, m_profile.fps, m_profile.quality);
    }
    checkAuthorization();
}
void Remote::checkAuthorization() {
    if (m_authPending || m_state != "active") return;
    m_authPending = true;
    m_desk->m_api.get("/devices", [this, sid = m_sid](Response r) {
        if (m_sid != sid) return;
        m_authPending = false;
        if (!r.ok()) return finish(QStringLiteral("无法继续验证设备授权。"), false);
        bool self = false, peer = false;
        for (const auto &value : r.json["devices"].toArray()) {
            const auto record = value.toObject();
            if (record["user_id"] != m_desk->m_accountId || record["status"] != "active") continue;
            const auto key = unbase64(record["public_key"].toString());
            if (record["id"] == m_desk->m_deviceId && key == m_desk->m_identity.publicKey) self = true;
            if (record["id"] == m_peer && key == m_desk->m_keys.value(m_peer)) peer = true;
        }
        if (!self || !peer) return finish(denied, false);
        m_lastAuth = m_clock.elapsed();
    });
}
void Remote::tick() {
    const auto now = m_clock.elapsed();
    if (m_host && !m_host->healthy()) return finish(protectedDesktop);
    if (m_deadline) {
        if (now >= m_deadline) {
            if (m_state == "incoming") { signalPeer("reject"); return finish(QStringLiteral("授权请求已过期。"), false); }
            return finish(QStringLiteral("远程请求已超时。"));
        }
        const int left = int((m_deadline - now + 999) / 1000);
        if (m_seconds != left) { m_seconds = left; emit changed(); }
        return;
    }
    if (m_state != "active") return;
    if (now - m_lastPacket > 10000 || now - m_lastAuth > 18000) return finish(lost);
    if (now - m_lastAuth > 8000) checkAuthorization();
    if (now - m_lastPing >= 2000) {
        m_lastPing = now;
        sendControl({{"t", "ping"}, {"n", now}});
    }
    if (now - m_lastStats >= 1000) {
        m_fps = qRound(1000.0 * m_frames / double(now - m_lastStats));
        if (m_video) reportVideo(now);
        m_frames = m_rate = 0; m_lastStats = now;
        emit changed();
    }
}
void Remote::stop() { finish(QStringLiteral("已停止远程会话。")); }
void Remote::finish(const QString &reason, bool notify) {
    if (m_state == "idle") return;
    m_capture.stop(); m_timer.stop(); m_moveTimer.stop(); m_move = {};
    m_earlyIce.clear(); m_trickle = false;
    m_input.close();
    if (m_host) { m_host->close(); m_host.reset(); }
    if (notify && !m_sid.isEmpty()) {
        if (m_state == "active") {
            if (m_homeSelected) m_home.sendControl({{"t", "end"}});
            else m_transport.sendControl({{"t", "end"}});
        }
        signalPeer("end");
    }
    m_transport.close();
    m_home.close();
    m_homeSelected = m_offerHome = m_directFailed = false;
    m_homeUntil = 0;
    m_homeGrant.clear();
    clearVideo();
    m_assembler.clear();
    m_role.clear(); m_sid.clear(); m_peer.clear(); m_name.clear(); m_fingerprint.clear();
    m_control = m_focused = m_encoding = m_decoding = m_authPending = m_accepted = m_hasOffer = false;
    m_frameNumber = 0; m_number = 0; m_width = m_height = m_fps = m_frames = m_rtt = m_rate = 0;
    m_reason = reason;
    { QMutexLocker lock(&m_buffer->mutex); m_buffer->image = {}; }
    m_frameUrl.clear();
    transition("idle");
    emit frameChanged();
}

void Remote::sendControl(const QJsonObject &payload, bool movement) {
    if (m_state != "active") return;
    if (m_homeSelected) {
        if (movement || !m_home.sendControl(payload)) finish(lost, false);
        return;
    }
    if (!m_transport.sendControl(payload, movement) && !movement) finish(lost, false);
}
void Remote::onControl(const QJsonObject &data, bool movement) {
    if (m_state != "active") return;
    if (++m_rate > 500) return finish(QStringLiteral("已停止异常的输入流量。"));
    const auto t = data["t"].toString();
    if (movement != (t == "move")) return;
    if (t == "end") return finish(QStringLiteral("对方已结束会话。"), false);
    if (t == "ping" && data["n"].isDouble()) {
        m_lastPacket = m_clock.elapsed();
        sendControl({{"t", "pong"}, {"n", data["n"]}});
        return;
    }
    if (t == "pong" && data["n"].toInteger(-1) == m_lastPing) {
        m_lastPacket = m_clock.elapsed();
        m_rtt = qMax(1, int(m_lastPacket - m_lastPing));
        return;
    }
    if (m_video && !movement && t == "fallback" && data["format"] == "jpeg-v1") return fallBack(false);
    if (!m_host || !m_host->healthy()) {
        if (m_host) finish(protectedDesktop);
        return;
    }
    if (m_video && t == "video-receiver") return adaptVideo(data);
    if (m_video && t == "idr") {
        if (!m_keyframe && m_recovery.accept(m_clock.elapsed())) m_keyframe = true;
        return;
    }
    if (t == "quality") {
        if (m_clock.elapsed() - m_lastQuality < 350) return;
        m_lastQuality = m_clock.elapsed();
        setQuality(data["width"].toInt(1280), data["fps"].toInt(12), data["quality"].toInt(62));
    } else if (t != "frame" && m_control) {
        m_input.consume(data, movement);
    }
}
void Remote::focus(bool active) {
    if (m_state != "active" || m_role != "viewer" || !m_control || m_focused == active) return;
    if (active && QGuiApplication::applicationState() != Qt::ApplicationActive) return;
    m_focused = active;
    m_moveTimer.stop();
    m_move = {};
    sendControl({{"t", "focus"}, {"active", active}});
}
void Remote::flushMove() {
    if (m_move.isEmpty() || !m_focused) return;
    const auto message = m_move;
    m_move = {};
    sendControl(message, true);
}
void Remote::pointer(const QString &action, double x, double y, int button, int steps) {
    if (!m_focused || !m_control || m_state != "active" || m_role != "viewer" ||
        !std::isfinite(x) || !std::isfinite(y) || x < 0 || x > 1 || y < 0 || y > 1) return;
    if (action == "move") {
        m_move = {{"t", "move"}, {"x", x}, {"y", y}, {"n", ++m_number}};
        if (!m_moveTimer.isActive()) m_moveTimer.start();
        return;
    }
    if (action != "down" && action != "up" && action != "wheel") return;
    if (action != "wheel" && button != 1 && button != 2 && button != 4) return;
    if (action == "wheel" && !steps) return;
    m_moveTimer.stop(); m_move = {};
    sendControl({{"t", action}, {"x", x}, {"y", y}, {"n", ++m_number},
                 {"button", button}, {"steps", qBound(-12, steps, 12)}});
}
void Remote::key(int qtKey, bool down, const QString &text, bool autoRepeat) {
    if (!m_focused || !m_control || m_state != "active" || m_role != "viewer" || (autoRepeat && !down)) return;
    const auto code = Screen::domCode(qtKey);
    if (!code.isEmpty()) sendControl({{"t", "key"}, {"code", code}, {"down", down}});
    else if (down && !text.isEmpty() && text.size() <= 8 && text.isValidUtf16())
        sendControl({{"t", "text"}, {"text", text}});
}
void Remote::setQuality(int width, int fps, int quality) {
    if (m_video) {
        m_videoProfile = {width, fps, quality};
        m_videoProfile.clamp();
        m_videoFeedback = {};
        m_recentSent = 0;
        if (m_state == "active" && m_role == "viewer")
            sendControl({{"t", "quality"}, {"width", m_videoProfile.width}, {"fps", m_videoProfile.fps},
                         {"quality", m_videoProfile.quality}});
        else m_keyframe = true;
        return;
    }
    m_profile = {width, fps, quality};
    m_profile.clamp();
    if (m_homeSelected) {
        m_profile.width = qMin(1280, m_profile.width);
        m_profile.fps = qMin(6, m_profile.fps);
        m_profile.quality = qMin(70, m_profile.quality);
    }
    if (m_state == "active" && m_role == "viewer") {
        sendControl({{"t", "quality"}, {"width", m_profile.width}, {"fps", m_profile.fps},
                     {"quality", m_profile.quality}});
    } else if (m_capture.isActive()) m_capture.setInterval((1000 + m_profile.fps - 1) / m_profile.fps);
}
void Remote::captureHome() {
    if (m_encoding || m_state != "active" || !m_host || !m_home.writable()) return;
    if (!m_host->healthy()) return finish(protectedDesktop);
    const auto source = m_host->source();
    if (!source) return finish(protectedDesktop);
    m_encoding = true;
    m_desk->worker([source, previous = m_home.previous(), profile = m_profile] {
        const auto frame = source->next();
        if (!frame) return Result<Screen::Patch>::fail(frame.error);
        return Screen::makePatch(frame.value, previous, profile);
    }, [this, sid = m_sid](const Result<Screen::Patch> &result) {
        if (sid != m_sid || m_state != "active" || !m_homeSelected) return;
        m_encoding = false;
        if (!result) return finish(result.error);
        if (!m_host || !m_host->healthy()) return finish(protectedDesktop);
        const auto status = m_home.sendPatch(result.value);
        if (status == RemoteHome::Delivery::Failed) return finish(lost);
        if (status == RemoteHome::Delivery::Sent) ++m_frames;
    });
}
void Remote::capture() {
    if (m_video) return captureVideo();
    if (m_homeSelected) return captureHome();
    if (m_encoding || m_state != "active" || !m_host || !m_transport.writable()) return;
    if (!m_host->healthy()) return finish(protectedDesktop);
    const auto source = m_host->source();
    if (!source) return finish(protectedDesktop);
    m_encoding = true;
    auto requested = m_profile;
    if (m_rtt > 250) { requested.width = qMin(960, requested.width); requested.quality = qMin(50, requested.quality); }
    const auto number = ++m_frameNumber;
    const auto stamp = quint32(m_clock.elapsed());
    m_desk->worker([source, requested, number, stamp] {
        const auto frame = source->next();
        if (!frame) return Result<Screen::Encoded>::fail(frame.error);
        if (frame.value.isNull()) return Result<Screen::Encoded>{};
        return Screen::encode(frame.value, requested, number, stamp);
    }, [this, sid = m_sid](const Result<Screen::Encoded> &result) {
        if (sid != m_sid || m_state != "active") return;
        m_encoding = false;
        if (!result) return finish(result.error);
        if (!m_host || !m_host->healthy()) return finish(protectedDesktop);
        if (!result.value.jpeg.isEmpty() && m_transport.writable() &&
            m_transport.sendFrame(Screen::fragmentFrame(result.value))) ++m_frames;
    });
}
void Remote::onFragment(const QByteArray &bytes) {
    if (m_video || m_state != "active" || m_role != "viewer") return;
    const auto frame = m_assembler.push(bytes, m_clock.elapsed());
    if (!frame || m_decoding) return;
    m_decoding = true;
    m_desk->worker([complete = *frame] { return Screen::decode(complete); },
        [this, sid = m_sid, number = frame->number](const Result<QImage> &decoded) {
        if (sid != m_sid || m_state != "active") return;
        m_decoding = false;
        if (decoded) present(decoded.value, number);
    });
}
void Remote::present(const QImage &image, quint32 number) {
    if (image.isNull()) return;
    ++m_frames;
    { QMutexLocker lock(&m_buffer->mutex); m_buffer->image = image; }
    m_width = image.width(); m_height = image.height();
    m_frameUrl = "image://padesk-remote/" + QString::number(++m_urlSerial);
    emit frameChanged();
    sendControl({{"t", "frame"}, {"n", qint64(number)}});
}
} // namespace PaDesk

