#include "remote.h"
#include <QMetaObject>
#include <QThread>
#include <QVideoFrame>
#include <utility>

namespace PaDesk {
// One session uses a single worker for DXGI/MFT. COM initialization, transform
// calls and disposal all occur on that worker even during an abrupt disconnect.
class VideoLane final : public QObject {
public:
    std::unique_ptr<Screen::VideoEncoder> encoder;
    std::unique_ptr<Screen::VideoDecoder> decoder;
    void clear() { encoder.reset(); decoder.reset(); }
};
void Remote::bindVideoSink(QObject *object, bool active) {
    auto *sink = qobject_cast<QVideoSink *>(object);
    if (!sink) return;
    m_sinks.removeIf([sink](const auto &existing) { return !existing || existing == sink; });
    if (active && videoActive() && m_role == "viewer") {
        m_sinks.append(sink);
        if (m_latest.isValid()) sink->setVideoFrame(m_latest);
    } else sink->setVideoFrame({});
}
void Remote::startVideo() {
    if (!m_video || m_state != "active") return;
    if (!m_lane) {
        m_lane = new VideoLane;
        m_lane->moveToThread(&m_videoThread);
        connect(&m_videoThread, &QThread::finished, m_lane, &QObject::deleteLater);
        m_videoThread.setObjectName("PaDesk Video");
        m_videoThread.start();
    }
    ++m_videoGeneration;
    m_lastVideo = m_clock.elapsed();
    m_nextCapture = m_clock.nsecsElapsed();
    m_keyframe = m_needIDR = true;
    m_capture.setSingleShot(true);
    if (m_host) captureVideo();
    else setQuality(m_videoProfile.width, m_videoProfile.fps, m_videoProfile.quality);
}
void Remote::clearVideo() {
    ++m_videoGeneration;
    m_capture.stop();
    m_capture.setSingleShot(false);
    if (m_lane) QMetaObject::invokeMethod(m_lane, [lane = m_lane] { lane->clear(); }, Qt::QueuedConnection);
    const auto oldSinks = std::exchange(m_sinks, {});
    for (const auto &sink : oldSinks) if (sink) sink->setVideoFrame({});
    m_latest = {};
    m_video = m_offerVideo = m_keyframe = m_needIDR = m_haveTimestamp = m_hardwareVideo = false;
    m_videoQueued = m_videoMisses = m_videoErrors = m_bitrateKbps = m_dropped = m_recentSent = 0;
    m_encoding = m_decoding = false;
    m_penalty = m_slow = m_stable = 0;
    m_lastTimestamp = 0;
    m_videoBytes = m_nextCapture = m_lastVideo = 0;
    m_recovery = {};
    m_lastQuality = -2000;
}
void Remote::fallBack(bool notify) {
    if (!videoActive()) return;
    if (m_host) m_input.release();
    else focus(false);
    if (notify) sendControl({{"t", "fallback"}, {"format", "jpeg-v1"}});
    if (!videoActive()) return;
    clearVideo();
    m_width = m_height = m_frames = m_fps = 0;
    m_profile = {};
    emit changed();
    emit frameChanged();
    if (m_host && m_lane) {
        // A downgrade may arrive while the host worker is still using its DXGI
        // source. Fence that work before letting a JPEG worker touch the source.
        QMetaObject::invokeMethod(m_lane, [this, generation = m_videoGeneration] {
            QMetaObject::invokeMethod(this, [this, generation] {
                if (generation != m_videoGeneration || m_video || !m_host || m_state != "active") return;
                m_capture.start(1000 / m_profile.fps);
                capture();
            }, Qt::QueuedConnection);
        }, Qt::QueuedConnection);
    } else if (!m_host) setQuality(m_profile.width, m_profile.fps, m_profile.quality);
}
Screen::VideoProfile Remote::effectiveVideoProfile() const {
    auto profile = m_videoProfile;
    const int level = m_transport.videoLevel();
    const int ceiling = level <= 32 ? 1280 : level <= 42 ? 1920 : 2560;
    const int rate = (level <= 31 || (level >= 40 && level <= 41)) ? 30 : level == 50 ? 40 : 60;
    profile.width = qMin(ceiling, profile.width);
    profile.fps = qMin(rate, profile.fps);
    if (m_penalty >= 1) profile.quality = qMax(35, profile.quality - 12);
    if (m_penalty >= 2) { profile.width = qMin(1920, profile.width); profile.fps = qMin(35, profile.fps); }
    if (m_penalty >= 3) { profile.width = qMin(1280, profile.width); profile.fps = qMin(24, profile.fps); }
    if (m_penalty >= 4) { profile.width = qMin(960, profile.width); profile.fps = qMin(15, profile.fps); }
    return profile;
}
void Remote::captureVideo() {
    if (!videoActive() || !m_host || !m_lane) return;
    if (!m_host->healthy()) return finish(QStringLiteral("共享已停止，当前桌面不可交互。"));
    const auto profile = effectiveVideoProfile();
    const auto interval = 1000000000LL / profile.fps;
    const qint64 now = m_clock.nsecsElapsed();
    m_nextCapture = qMax(m_nextCapture + interval, now + 1000000LL);
    const auto delay = int((m_nextCapture - now + 500000) / 1000000);
    m_capture.start(qMax(delay, 1));
    if (m_encoding) { ++m_dropped; return; }
    const auto source = m_host->source();
    if (!source) return finish(QStringLiteral("桌面采集已停止。"));
    m_encoding = true;
    const auto stamp = quint32(now * 9 / 100000);
    const bool key = std::exchange(m_keyframe, false);
    const auto generation = m_videoGeneration;
    QMetaObject::invokeMethod(m_lane, [this, source, key, profile, stamp, lane = m_lane, generation] {
        if (!lane->encoder) lane->encoder = std::make_unique<Screen::VideoEncoder>();
        auto packet = source->nextVideo(*lane->encoder, profile, key);
        QMetaObject::invokeMethod(this, [this, packet = std::move(packet), stamp, generation] {
            if (generation != m_videoGeneration || !videoActive() || !m_host) return;
            m_encoding = false;
            if (!m_host->healthy()) return finish(QStringLiteral("当前桌面不可共享。"));
            if (!packet) return fallBack(true);
            if (packet.value.bytes.isEmpty()) return; // no visual change
            if (!m_transport.sendVideo(packet.value.bytes, stamp, packet.value.idr)) return fallBack(true);
            ++m_frames; ++m_recentSent;
            m_lastVideo = m_clock.elapsed();
            m_videoBytes += packet.value.bytes.size();
            m_hardwareVideo = packet.value.hardware;
        }, Qt::QueuedConnection);
    }, Qt::QueuedConnection);
}
void Remote::requestIDR() {
    if (!videoActive() || m_host) return;
    m_needIDR = true;
    if (!m_recovery.request(m_clock.elapsed(), m_rtt)) return;
    m_transport.requestKeyframe();
}
void Remote::onVideo(const QByteArray &bytes, quint32 timestamp) {
    if (!videoActive() || m_role != "viewer" || !m_lane) return;
    if (m_haveTimestamp && qint32(timestamp - m_lastTimestamp) <= 0) return;
    m_haveTimestamp = true; m_lastTimestamp = timestamp;
    if (m_videoQueued >= 3) {
        ++m_dropped; ++m_videoMisses;
        requestIDR();
        return;
    }
    if (m_needIDR) {
        const auto meta = Screen::inspectVideo(bytes);
        if (!meta || !meta.value.idr || !meta.value.headers) {
            ++m_dropped; ++m_videoMisses;
            requestIDR();
            return;
        }
        m_needIDR = false;
    }
    ++m_videoQueued;
    m_videoBytes += bytes.size();
    const auto generation = m_videoGeneration;
    const qint64 accepted = m_clock.elapsed();
    QMetaObject::invokeMethod(m_lane, [this, bytes, accepted, lane = m_lane, generation] {
        if (!lane->decoder) lane->decoder = std::make_unique<Screen::VideoDecoder>();
        auto frame = lane->decoder->push(bytes);
        QMetaObject::invokeMethod(this, [this, frame = std::move(frame), accepted, generation] {
            if (generation != m_videoGeneration || !videoActive() || m_host) return;
            --m_videoQueued;
            if (!frame) {
                ++m_videoErrors; ++m_dropped; ++m_videoMisses;
                if (m_videoErrors >= 5) return fallBack(true);
                return requestIDR();
            }
            if (!frame.value.isValid()) return;
            const auto now = m_clock.elapsed();
            if (now - accepted > 140 && m_videoQueued > 0) { ++m_dropped; ++m_videoMisses; return; }
            m_videoErrors = 0;
            m_lastVideo = now;
            m_latest = frame.value;
            const bool resize = m_width != m_latest.width() || m_height != m_latest.height();
            m_width = m_latest.width(); m_height = m_latest.height();
            const auto sinks = m_sinks;
            for (const auto &sink : sinks) if (sink) sink->setVideoFrame(m_latest);
            ++m_frames;
            if (resize) emit frameChanged();
        }, Qt::QueuedConnection);
    }, Qt::QueuedConnection);
}
void Remote::reportVideo(qint64 now) {
    m_bitrateKbps = int(m_videoBytes * 8 / qMax<qint64>(1, now - m_lastStats));
    m_videoBytes = 0;
    if (now - m_lastVideo > 5500) return fallBack(true);
    if (!m_host) {
        sendControl({{"t", "video-receiver"}, {"frames", m_frames}, {"dropped", m_videoMisses}});
        m_videoMisses = 0;
    }
}
void Remote::adaptVideo(const QJsonObject &report) {
    const int seen = report["frames"].toInt(-1), lost = report["dropped"].toInt(-1);
    if (seen < 0 || seen > 180 || lost < 0 || lost > 180) return;
    const int sent = std::exchange(m_recentSent, 0);
    // A stationary screen has no frame-rate target. Only lower quality for sustained
    // pressure, and recover slowly to avoid recurrent codec resets.
    const bool congested = m_rtt > 280 || lost > 3 || (sent >= 10 && seen * 4 < sent * 3);
    m_slow = congested ? m_slow + 1 : 0;
    m_stable = !congested && sent >= 5 && m_rtt < 140 ? m_stable + 1 : 0;
    if (m_slow >= 2 && m_penalty < 4) { ++m_penalty; m_slow = 0; m_keyframe = true; }
    if (m_stable >= 8 && m_penalty > 0) { --m_penalty; m_stable = 0; m_keyframe = true; }
}
} // namespace PaDesk
