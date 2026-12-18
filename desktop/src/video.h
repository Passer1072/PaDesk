#pragma once
#include "crypto.h"
#include <QImage>
#include <QVideoFrame>
#include <memory>

namespace PaDesk::Screen {
constexpr int videoMaxWidth = 2560;
constexpr int videoMaxHeight = 1440;
constexpr int videoMaxFps = 60;
constexpr int videoMaxBytes = 2 * 1024 * 1024;
struct VideoProfile {
    int width = 1920;
    int fps = 60;
    int quality = 68;
    void clamp();
    static bool supportsLevel(int level);
    VideoProfile atLevel(int level) const;
    QSize fit(QSize source) const;
    int rate(QSize frame) const;
};

// A single capture is in flight. The next timer is armed on completion,
// using an absolute deadline so a slow encode need not skip a full tick.
class VideoPacer {
public:
    int begin(qint64 nowNs, int fps);
    int delayMs(qint64 nowNs) const;
private:
    qint64 deadline = 0, interval = 0;
};

// Each feedback message contains the decoder output and drops for one
// interval. Pair adjacent intervals before changing the encoder configuration.
class VideoFeedback {
public:
    bool report(qint64 nowMs, int rttMs, int sent, int decoded, int dropped);
    int penalty() const { return tier; }
private:
    qint64 previous = -1;
    int tier = 0, stable = 0, floorRtt = 0;
    int sentFrames = 0, decodedFrames = 0, droppedFrames = 0, samples = 0;
};
struct AccessUnit {
    QByteArray bytes;
    QSize size;
    int bitrate = 0;
    bool idr = false;
    bool hardware = false;
};
struct Bitstream {
    bool idr = false;
    bool headers = false;
    QSize size;
};
// Check bounded Annex B access units and parse their SPS before any codec allocation.
Result<Bitstream> inspectVideo(const QByteArray &data);
QByteArray normalizeVideo(const QByteArray &data);

class VideoEncoder {
public:
    explicit VideoEncoder(bool preferHardware = true);
    ~VideoEncoder();
    static bool supported();
    Result<AccessUnit> push(const QImage &frame, VideoProfile profile, bool keyframe);
    // Windows-only texture borrowed for the duration of the call. The source and
    // encoder run on the same worker. An empty result means no new access unit.
    Result<AccessUnit> pushTexture(void *bgraTexture, VideoProfile profile, bool keyframe);
    bool hardware() const;
    bool directTexture() const;
private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
class VideoDecoder {
public:
    VideoDecoder();
    ~VideoDecoder();
    static bool supported();
    Result<QVideoFrame> push(const QByteArray &annexB);
    void reset();
private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
} // namespace PaDesk::Screen
