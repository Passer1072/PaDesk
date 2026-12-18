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
    int fps = 30;
    int quality = 68;
    void clamp();
    QSize fit(QSize source) const;
    int rate(QSize frame) const;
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
