#include "video.h"
#if defined(PADESK_HAS_AVCODEC) && !defined(PADESK_HAS_MF)
#include <QThread>
#include <QVideoFrameFormat>
#include <cstring>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
}

namespace PaDesk::Screen {
namespace {
bool compatible() {
    // The Qt SDK may include a different FFmpeg from the system. Avoid touching
    // any C structure unless its compile-time and loaded versions agree.
    return avcodec_version() == LIBAVCODEC_VERSION_INT && avutil_version() == LIBAVUTIL_VERSION_INT;
}
QVideoFrame copyPlanes(const AVFrame &decoded, QSize expected) {
    if (decoded.width != expected.width() || decoded.height != expected.height() ||
        (decoded.flags & AV_FRAME_FLAG_CORRUPT) || decoded.decode_error_flags) return {};
    const bool nv12 = decoded.format == AV_PIX_FMT_NV12;
    if (!nv12 && decoded.format != AV_PIX_FMT_YUV420P) return {};
    QVideoFrameFormat format(expected, nv12 ? QVideoFrameFormat::Format_NV12 : QVideoFrameFormat::Format_YUV420P);
    format.setColorRange(decoded.color_range == AVCOL_RANGE_JPEG ? QVideoFrameFormat::ColorRange_Full
                                                                : QVideoFrameFormat::ColorRange_Video);
    format.setColorSpace(decoded.colorspace == AVCOL_SPC_BT470BG || decoded.colorspace == AVCOL_SPC_SMPTE170M ?
                         QVideoFrameFormat::ColorSpace_BT601 : QVideoFrameFormat::ColorSpace_BT709);
    QVideoFrame frame(format);
    if (!frame.isValid() || !frame.map(QVideoFrame::WriteOnly)) return {};
    bool complete = true;
    const int count = nv12 ? 2 : 3;
    for (int plane = 0; plane < count; ++plane) {
        const auto *from = decoded.data[plane];
        auto *to = frame.bits(plane);
        const int width = expected.width() / (plane && !nv12 ? 2 : 1);
        const int height = expected.height() / (plane ? 2 : 1);
        const int srcStride = decoded.linesize[plane], dstStride = frame.bytesPerLine(plane);
        if (!from || !to || srcStride < width || srcStride > 16384 || dstStride < width ||
            frame.mappedBytes(plane) < dstStride * height) { complete = false; break; }
        for (int y = 0; y < height; ++y)
            std::memcpy(to + y * dstStride, from + y * srcStride, size_t(width));
    }
    frame.unmap();
    return complete ? frame : QVideoFrame{};
}
} // namespace
struct VideoDecoder::Impl {
    AVCodecContext *context = nullptr;
    AVPacket *packet = nullptr;
    AVFrame *frame = nullptr;
    QSize size;
    ~Impl() { clear(); }
    void clear() {
        if (frame) av_frame_free(&frame);
        if (packet) av_packet_free(&packet);
        if (context) avcodec_free_context(&context);
        size = {};
    }
    bool start(QSize frameSize) {
        if (!compatible() || frameSize.isEmpty()) return false;
        if (context && size == frameSize) return true;
        clear();
        // Decoder only. No demuxers, URL handlers, subprocesses or device inputs.
        const auto *codec = avcodec_find_decoder(AV_CODEC_ID_H264);
        if (!codec) return false;
        context = avcodec_alloc_context3(codec);
        packet = av_packet_alloc();
        frame = av_frame_alloc();
        if (!context || !packet || !frame) return false;
        context->max_pixels = videoMaxWidth * videoMaxHeight;
        context->thread_count = qBound(1, QThread::idealThreadCount(), 6);
        context->thread_type = FF_THREAD_SLICE;
        context->flags |= AV_CODEC_FLAG_LOW_DELAY;
        context->err_recognition = AV_EF_CAREFUL | AV_EF_EXPLODE;
        if (avcodec_open2(context, codec, nullptr) < 0) return false;
        size = frameSize;
        return true;
    }
};
VideoDecoder::VideoDecoder() : m_impl(std::make_unique<Impl>()) {}
VideoDecoder::~VideoDecoder() = default;
bool VideoDecoder::supported() { return compatible() && avcodec_find_decoder(AV_CODEC_ID_H264); }
void VideoDecoder::reset() { m_impl->clear(); }
Result<QVideoFrame> VideoDecoder::push(const QByteArray &bytes) {
    auto fail = [&] {
        reset();
        return Result<QVideoFrame>::fail(QStringLiteral("无法验证 H.264 画面，正在请求关键帧。"));
    };
    const auto meta = inspectVideo(bytes);
    if (!meta) return fail();
    if (meta.value.idr && meta.value.headers) {
        if (!m_impl->start(meta.value.size)) return fail();
    } else if (!m_impl->context) return fail();
    if (av_new_packet(m_impl->packet, int(bytes.size())) < 0) return fail();
    std::memcpy(m_impl->packet->data, bytes.constData(), size_t(bytes.size()));
    const int sent = avcodec_send_packet(m_impl->context, m_impl->packet);
    av_packet_unref(m_impl->packet);
    if (sent < 0) return fail();
    const int received = avcodec_receive_frame(m_impl->context, m_impl->frame);
    if (received == AVERROR(EAGAIN)) return {};
    if (received < 0) return fail();
    auto frame = copyPlanes(*m_impl->frame, m_impl->size);
    av_frame_unref(m_impl->frame);
    if (!frame.isValid()) return fail();
    return {std::move(frame), {}};
}
} // namespace PaDesk::Screen
#endif
