#include "video.h"
#include <QtEndian>
#include <cmath>
#include <limits>

namespace PaDesk::Screen {
void VideoProfile::clamp() {
    width = qBound(640, width, videoMaxWidth);
    fps = qBound(5, fps, videoMaxFps);
    quality = qBound(35, quality, 85);
}
QSize VideoProfile::fit(QSize source) const {
    if (source.width() < 64 || source.height() < 64) return {};
    const int ceiling = qBound(640, width, videoMaxWidth);
    const QSize bound(ceiling, qMin(videoMaxHeight, ceiling * 9 / 16));
    if (source.width() > bound.width() || source.height() > bound.height())
        source.scale(bound, Qt::KeepAspectRatio);
    if (source.width() < 64 || source.height() < 64) return {};
    return {source.width() & ~1, source.height() & ~1};
}
int VideoProfile::rate(QSize frame) const {
    const double weight = 0.045 + (qBound(35, quality, 85) - 35) * 0.00185;
    return qBound(450000, int(double(frame.width()) * frame.height() * qBound(5, fps, 60) * weight), 30000000);
}

namespace {
constexpr auto malformed = "H.264 stream rejected";
struct Bits {
    QByteArray data;
    int index = 0;
    bool valid = true;
    quint32 take(int n) {
        if (!valid || n < 0 || n > 31 || index + n > data.size() * 8) { valid = false; return 0; }
        quint32 result = 0;
        while (n--) {
            result = (result << 1) | ((quint8(data.at(index / 8)) >> (7 - index % 8)) & 1);
            ++index;
        }
        return result;
    }
    quint32 ue() {
        int count = 0;
        while (valid && !take(1)) if (++count > 20) { valid = false; return 0; }
        return (quint32(1) << count) - 1 + take(count);
    }
};
QSize readSize(QByteArrayView nal) {
    if (nal.size() < 5 || nal.size() > 4096) return {};
    Bits bits;
    int zeros = 0;
    for (auto c : nal) {
        if (zeros >= 2 && c == 3) { zeros = 0; continue; }
        bits.data.append(c);
        zeros = c == 0 ? zeros + 1 : 0;
    }
    const auto profile = bits.take(8);
    bits.take(8); // constraints
    const auto level = bits.take(8);
    if (level < 10 || level > 52 || bits.ue() > 31) return {};
    if (profile == 100) {
        if (bits.ue() != 1 || bits.ue() != 0 || bits.ue() != 0) return {}; // 8-bit 4:2:0
        bits.take(1);
        if (bits.take(1)) return {}; // scaling matrices are not negotiated
    } else if (profile != 66 && profile != 77) return {};
    if (bits.ue() > 12) return {};
    const auto poc = bits.ue();
    if (poc == 0) { if (bits.ue() > 12) return {}; }
    else if (poc == 1) {
        bits.take(1); bits.ue(); bits.ue();
        const unsigned count = bits.ue();
        if (count > 32) return {};
        for (unsigned i = 0; i < count; ++i) bits.ue();
    } else if (poc != 2) return {};
    if (bits.ue() > 8) return {}; // bounded decoder reference allocation
    bits.take(1);
    const int width = 16 * (int(bits.ue()) + 1);
    const int height = 16 * (int(bits.ue()) + 1);
    if (width > videoMaxWidth || height > videoMaxHeight || !bits.take(1)) return {};
    bits.take(1);
    int right = 0, bottom = 0;
    if (bits.take(1)) {
        if (bits.ue() != 0) return {}; // no shifted crop origins
        right = int(bits.ue()) * 2;
        if (bits.ue() != 0) return {};
        bottom = int(bits.ue()) * 2;
    }
    if (!bits.valid || right > 14 || bottom > 14 || width - right < 64 || height - bottom < 64) return {};
    return {width - right, height - bottom};
}
int prefix(QByteArrayView bytes) {
    if (bytes.size() < 3 || bytes[0] || bytes[1]) return 0;
    if (bytes[2] == 1) return 3;
    return !bytes[2] && bytes.size() >= 4 && bytes[3] == 1 ? 4 : 0;
}
} // namespace
QByteArray normalizeVideo(const QByteArray &input) {
    if (input.isEmpty() || input.size() > videoMaxBytes) return {};
    if (prefix(input)) return input;
    QByteArray output;
    qsizetype i = 0;
    while (i + 4 < input.size()) {
        const quint32 size = qFromBigEndian<quint32>(input.constData() + i);
        i += 4;
        if (!size || size > quint32(input.size() - i)) return {};
        output.append("\0\0\0\1", 4);
        output.append(input.constData() + i, size);
        i += size;
    }
    return i == input.size() ? output : QByteArray{};
}
Result<Bitstream> inspectVideo(const QByteArray &data) {
    const auto fail = [] { return Result<Bitstream>::fail(QString::fromLatin1(malformed)); };
    if (data.isEmpty() || data.size() > videoMaxBytes) return fail();
    const QByteArrayView view(data);
    Bitstream result;
    bool sps = false, pps = false, vcl = false;
    qsizetype cursor = 0;
    int count = 0;
    while (cursor < view.size()) {
        const int start = prefix(view.sliced(cursor));
        if (!start || ++count > 512 || cursor + start >= view.size()) return fail();
        cursor += start;
        const auto header = quint8(view[cursor++]);
        const auto type = header & 31;
        if ((header & 128) || (type != 1 && type != 5 && type != 6 && type != 7 &&
            type != 8 && type != 9 && type != 12)) return fail();
        const qsizetype begin = cursor;
        const auto marker = data.indexOf(QByteArrayView("\0\0\1", 3), cursor);
        cursor = marker == -1 ? view.size() : marker > begin && !view[marker - 1] ? marker - 1 : marker;
        if (cursor <= begin) return fail();
        if (type == 7) {
            const auto size = readSize(view.sliced(begin, cursor - begin));
            if (size.isEmpty() || (sps && size != result.size) || vcl) return fail();
            result.size = size;
            sps = true;
        } else if (type == 8) {
            if (vcl || cursor - begin > 4096) return fail();
            pps = true;
        } else if (type == 5 || type == 1) {
            if (vcl && result.idr != (type == 5)) return fail();
            vcl = true; result.idr = type == 5;
        }
    }
    result.headers = sps && pps;
    if (!vcl || (sps != pps) || (sps && !result.idr)) return fail();
    return {result, {}};
}
#ifndef PADESK_HAS_MF
struct VideoEncoder::Impl {};
VideoEncoder::VideoEncoder(bool) {}
VideoEncoder::~VideoEncoder() = default;
bool VideoEncoder::supported() { return false; }
bool VideoEncoder::hardware() const { return false; }
bool VideoEncoder::directTexture() const { return false; }
Result<AccessUnit> VideoEncoder::push(const QImage &, VideoProfile, bool) {
    return Result<AccessUnit>::fail(QStringLiteral("H.264 unavailable"));
}
Result<AccessUnit> VideoEncoder::pushTexture(void *, VideoProfile, bool) {
    return Result<AccessUnit>::fail(QStringLiteral("H.264 unavailable"));
}
#ifndef PADESK_HAS_AVCODEC
struct VideoDecoder::Impl {};
VideoDecoder::VideoDecoder() = default;
VideoDecoder::~VideoDecoder() = default;
bool VideoDecoder::supported() { return false; }
Result<QVideoFrame> VideoDecoder::push(const QByteArray &) {
    return Result<QVideoFrame>::fail(QStringLiteral("H.264 unavailable"));
}
void VideoDecoder::reset() {}
#endif
#endif
} // namespace PaDesk::Screen
