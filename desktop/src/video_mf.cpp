#include "video.h"
#if defined(PADESK_HAS_MF) && defined(Q_OS_WIN)
#include <QElapsedTimer>
#include <QThread>
#include <QVideoFrameFormat>
#include <algorithm>
#include <array>
#include <cstring>
#include <windows.h>
#include <wrl/client.h>
#include <d3d11.h>
#include <d3d10.h>
#include <dxgi1_2.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <codecapi.h>
#include <wmcodecdsp.h>

namespace PaDesk::Screen {
namespace {
using Microsoft::WRL::ComPtr;
const auto encoderFailure = QStringLiteral("H.264 编码器不可用，正在切换画面格式。");
const auto decoderFailure = QStringLiteral("视频帧未通过校验，正在请求关键帧。");
struct Runtime {
    bool balanced = false, ok = false;
    Runtime() {
        const auto hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        balanced = SUCCEEDED(hr);
        if (!balanced && hr != RPC_E_CHANGED_MODE) return;
        // On Windows N, the system media components can be absent.
        HMODULE module = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (module) {
            ok = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
            FreeLibrary(module);
        }
    }
    ~Runtime() {
        if (ok) MFShutdown();
        if (balanced) CoUninitialize();
    }
};
bool setUInt(ICodecAPI *api, const GUID &key, UINT32 number) {
    if (!api) return false;
    VARIANT value{};
    value.vt = VT_UI4;
    value.ulVal = number;
    return SUCCEEDED(api->SetValue(&key, &value));
}
bool setFlag(ICodecAPI *api, const GUID &key, bool enabled) {
    if (!api) return false;
    VARIANT value{};
    value.vt = VT_BOOL;
    value.boolVal = enabled ? VARIANT_TRUE : VARIANT_FALSE;
    return SUCCEEDED(api->SetValue(&key, &value));
}
ComPtr<IMFMediaType> format(const GUID &subtype, QSize size, int fps) {
    ComPtr<IMFMediaType> type;
    if (FAILED(MFCreateMediaType(type.GetAddressOf())) ||
        FAILED(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video)) ||
        FAILED(type->SetGUID(MF_MT_SUBTYPE, subtype)) ||
        FAILED(type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive)) ||
        FAILED(MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, UINT32(size.width()), UINT32(size.height()))) ||
        FAILED(MFSetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, UINT32(fps), 1)) ||
        FAILED(MFSetAttributeRatio(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1))) return {};
    type->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
    type->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
    type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
    return type;
}
ComPtr<IMFSample> memorySample(DWORD length, DWORD alignment = 0) {
    ComPtr<IMFSample> sample;
    ComPtr<IMFMediaBuffer> buffer;
    if (length == 0 || length > 32 * 1024 * 1024 || alignment > 8192 ||
        FAILED(MFCreateSample(sample.GetAddressOf())) ||
        FAILED(MFCreateAlignedMemoryBuffer(length, alignment, buffer.GetAddressOf())) ||
        FAILED(sample->AddBuffer(buffer.Get()))) return {};
    return sample;
}
template<class Fill>
ComPtr<IMFSample> filledSample(DWORD length, Fill fill) {
    auto sample = memorySample(length);
    ComPtr<IMFMediaBuffer> buffer;
    BYTE *data = nullptr;
    if (!sample || FAILED(sample->GetBufferByIndex(0, buffer.GetAddressOf())) ||
        FAILED(buffer->Lock(&data, nullptr, nullptr))) return {};
    fill(data);
    buffer->Unlock();
    return SUCCEEDED(buffer->SetCurrentLength(length)) ? sample : nullptr;
}
struct Transform {
    ComPtr<IMFTransform> mft;
    ComPtr<ICodecAPI> api;
    ComPtr<IMFMediaEventGenerator> events;
    ComPtr<IMFActivate> activation;
    int inputs = 0, outputs = 0;
    bool active = false;
    ~Transform() { close(); }
    void close() {
        if (mft && active) {
            mft->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
            mft->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
        }
        if (activation) activation->ShutdownObject();
        api.Reset(); events.Reset(); mft.Reset(); activation.Reset();
        active = false;
        inputs = outputs = 0;
    }
    bool setup() {
        ComPtr<IMFAttributes> attributes;
        if (SUCCEEDED(mft->GetAttributes(attributes.GetAddressOf()))) {
            UINT32 async = 0;
            attributes->GetUINT32(MF_TRANSFORM_ASYNC, &async);
            if (async && (FAILED(attributes->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE)) ||
                          FAILED(mft.As(&events)))) return false;
            attributes->SetUINT32(MF_LOW_LATENCY, TRUE);
        }
        mft.As(&api);
        setFlag(api.Get(), CODECAPI_AVLowLatencyMode, true);
        return true;
    }
    bool begin() {
        active = SUCCEEDED(mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0)) &&
                 SUCCEEDED(mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0));
        return active;
    }
    bool pump() {
        if (!events) return true;
        for (int n = 0; n < 32; ++n) {
            ComPtr<IMFMediaEvent> event;
            const auto hr = events->GetEvent(MF_EVENT_FLAG_NO_WAIT, event.GetAddressOf());
            if (hr == MF_E_NO_EVENTS_AVAILABLE) return true;
            MediaEventType type = MEUnknown;
            HRESULT status = S_OK;
            if (FAILED(hr) || FAILED(event->GetType(&type)) || FAILED(event->GetStatus(&status)) ||
                FAILED(status) || type == MEError) return false;
            if (type == METransformNeedInput) ++inputs;
            if (type == METransformHaveOutput) ++outputs;
        }
        return inputs <= 32 && outputs <= 32;
    }
    HRESULT read(ComPtr<IMFSample> &out) {
        MFT_OUTPUT_STREAM_INFO info{};
        if (FAILED(mft->GetOutputStreamInfo(0, &info))) return E_FAIL;
        ComPtr<IMFSample> allocated;
        if (!(info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES))) {
            allocated = memorySample(info.cbSize, info.cbAlignment ? info.cbAlignment - 1 : 0);
            if (!allocated) return E_FAIL;
        }
        MFT_OUTPUT_DATA_BUFFER output{};
        output.pSample = allocated.Get();
        DWORD flags = 0;
        const auto hr = mft->ProcessOutput(0, 1, &output, &flags);
        if (output.pEvents) output.pEvents->Release();
        if (output.pSample && output.pSample != allocated.Get()) out.Attach(output.pSample);
        else out = allocated;
        return hr;
    }
};
// BT.709 limited-range 4:2:0. This path is used only if D3D11 conversion is
// unavailable. One chroma sample represents the average of a full 2x2 cell.
void convertNV12(const QImage &frame, BYTE *out) {
    const int width = frame.width(), height = frame.height();
    for (int y = 0; y < height; y += 2) {
        const auto *a = frame.constScanLine(y);
        const auto *b = frame.constScanLine(y + 1);
        auto *lumaA = out + y * width, *lumaB = lumaA + width;
        auto *uv = out + width * height + width * (y / 2);
        for (int x = 0; x < width; x += 2, a += 8, b += 8) {
            auto Y = [](const BYTE *p) { return BYTE(16 + ((47*p[2] + 157*p[1] + 16*p[0] + 128) >> 8)); };
            lumaA[x] = Y(a); lumaA[x+1] = Y(a+4);
            lumaB[x] = Y(b); lumaB[x+1] = Y(b+4);
            const int blue = a[0] + a[4] + b[0] + b[4];
            const int green = a[1] + a[5] + b[1] + b[5];
            const int red = a[2] + a[6] + b[2] + b[6];
            uv[x] = BYTE(128 + ((112*blue - 86*green - 26*red + 512) >> 10));
            uv[x+1] = BYTE(128 + ((112*red - 102*green - 10*blue + 512) >> 10));
        }
    }
}
} // namespace

#include "video_d3d11.inl"
struct VideoEncoder::Impl {
    Runtime runtime;
    TextureConverter gpu;
    bool useGpu = false, allowDirect = true;
    Transform transform;
    QSize dimensions;
    int fps = 0, bitrate = 0, empty = 0;
    bool preferHardware = true, accelerated = false;
    qint64 index = 0;
    QByteArray headers;
    bool configure(QSize size, int frames, int rate) {
        if (!transform.setup()) return false;
        gpu.direct = false;
        if (useGpu && allowDirect && transform.activation) gpu.attach(transform.mft.Get());
        auto *api = transform.api.Get();
        setUInt(api, CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_CBR);
        setUInt(api, CODECAPI_AVEncCommonMeanBitRate, UINT32(rate));
        setUInt(api, CODECAPI_AVEncCommonQualityVsSpeed, 10);
        setUInt(api, CODECAPI_AVEncMPVDefaultBPictureCount, 0);
        setUInt(api, CODECAPI_AVEncMPVGOPSize, UINT32(frames * 2));
        auto output = format(MFVideoFormat_H264, size, frames);
        auto input = format(MFVideoFormat_NV12, size, frames);
        if (!input || !output || FAILED(output->SetUINT32(MF_MT_AVG_BITRATE, UINT32(rate))) ||
            FAILED(output->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Base)) ||
            FAILED(transform.mft->SetOutputType(0, output.Get(), 0)) ||
            FAILED(transform.mft->SetInputType(0, input.Get(), 0)) || !transform.begin()) return false;
        ComPtr<IMFMediaType> negotiated;
        if (SUCCEEDED(transform.mft->GetOutputCurrentType(0, negotiated.GetAddressOf()))) {
            UINT32 length = 0;
            if (SUCCEEDED(negotiated->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &length)) && length <= 8192 && length) {
                headers.resize(length);
                if (FAILED(negotiated->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER,
                    reinterpret_cast<UINT8 *>(headers.data()), length, nullptr))) headers.clear();
                headers = normalizeVideo(headers);
            }
        }
        dimensions = size; fps = frames; bitrate = rate; index = 0; empty = 0;
        return true;
    }
    bool init(QSize size, VideoProfile profile, bool texture = false) {
        if (!runtime.ok || size.isEmpty()) return false;
        const auto rate = profile.rate(size);
        if (transform.active && dimensions == size && profile.fps == fps && rate == bitrate && useGpu == texture) return true;
        useGpu = texture;
        transform.close(); accelerated = false; headers.clear();
        if (preferHardware) {
            IMFActivate **items = nullptr;
            UINT32 count = 0;
            MFT_REGISTER_TYPE_INFO in{MFMediaType_Video, MFVideoFormat_NV12};
            MFT_REGISTER_TYPE_INFO out{MFMediaType_Video, MFVideoFormat_H264};
            const auto result = MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER,
                MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER, &in, &out, &items, &count);
            if (SUCCEEDED(result)) {
                for (UINT32 i = 0; i < count; ++i) {
                    if (!accelerated) {
                        transform.activation = items[i];
                        if (SUCCEEDED(items[i]->ActivateObject(IID_PPV_ARGS(&transform.mft))) &&
                            configure(size, profile.fps, rate)) accelerated = true;
                        else transform.close();
                    }
                    items[i]->Release();
                }
                CoTaskMemFree(items);
            }
            if (accelerated) return true;
        }
        return SUCCEEDED(CoCreateInstance(CLSID_CMSH264EncoderMFT, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&transform.mft))) && configure(size, profile.fps, rate);
    }
    Result<AccessUnit> process(const ComPtr<IMFSample> &input, bool key) {
        const auto fail = Result<AccessUnit>::fail(encoderFailure);
        if (!input || !transform.active) return fail;
        if (transform.events) {
            if (!transform.pump()) return fail;
            if (!transform.inputs && !transform.outputs) {
                QElapsedTimer timer;
                timer.start();
                while (!transform.inputs && !transform.outputs && timer.elapsed() < 6) {
                    QThread::usleep(400);
                    if (!transform.pump()) return fail;
                }
            }
        }
        if (!transform.events || transform.inputs > 0) {
            if (key && index > 0) setUInt(transform.api.Get(), CODECAPI_AVEncVideoForceKeyFrame, 1);
            input->SetSampleTime(index * 10000000LL / fps);
            input->SetSampleDuration(10000000LL / fps);
            if (!index) input->SetUINT32(MFSampleExtension_Discontinuity, TRUE);
            if (FAILED(transform.mft->ProcessInput(0, input.Get(), 0))) return fail;
            ++index;
            if (transform.events) --transform.inputs;
        }
        if (transform.events) {
            QElapsedTimer timer;
            timer.start();
            // This is a bound, not fixed latency. Continue immediately on the hardware
            // event, while tolerating occasional scheduler or display-driver stalls.
            while (!transform.outputs && timer.elapsed() < (index <= 2 ? 80 : 35)) {
                if (!transform.pump()) return fail;
                if (transform.outputs) break;
                QThread::usleep(350);
            }
            if (!transform.outputs) return ++empty < 16 ? Result<AccessUnit>{} : fail;
            --transform.outputs;
        }
        ComPtr<IMFSample> output;
        const auto hr = transform.read(output);
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) return ++empty < 16 ? Result<AccessUnit>{} : fail;
        if (FAILED(hr) || !output) return fail;
        ComPtr<IMFMediaBuffer> data;
        if (FAILED(output->ConvertToContiguousBuffer(data.GetAddressOf()))) return fail;
        BYTE *ptr = nullptr;
        DWORD length = 0;
        if (FAILED(data->Lock(&ptr, nullptr, &length))) return fail;
        const QByteArray annex = length <= videoMaxBytes ? QByteArray(reinterpret_cast<char *>(ptr), length) : QByteArray{};
        data->Unlock();
        auto bytes = normalizeVideo(annex);
        auto meta = inspectVideo(bytes);
        if (meta && meta.value.idr && !meta.value.headers && !headers.isEmpty()) {
            bytes.prepend(headers);
            meta = inspectVideo(bytes);
        }
        if (!meta || (meta.value.idr && (!meta.value.headers || meta.value.size != dimensions))) return fail;
        empty = 0;
        return {{std::move(bytes), dimensions, bitrate, meta.value.idr, accelerated}, {}};
    }
};
VideoEncoder::VideoEncoder(bool preferHardware) : m_impl(std::make_unique<Impl>()) {
    m_impl->preferHardware = preferHardware;
}
VideoEncoder::~VideoEncoder() = default;
bool VideoEncoder::supported() {
    Runtime runtime;
    ComPtr<IMFTransform> encoder;
    return runtime.ok && SUCCEEDED(CoCreateInstance(CLSID_CMSH264EncoderMFT, nullptr,
                                  CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&encoder)));
}
bool VideoEncoder::hardware() const { return m_impl->accelerated; }
bool VideoEncoder::directTexture() const { return m_impl->useGpu && m_impl->gpu.direct; }
Result<AccessUnit> VideoEncoder::push(const QImage &input, VideoProfile profile, bool keyframe) {
    profile.clamp();
    const auto size = profile.fit(input.size());
    if (size.isEmpty() || !m_impl->init(size, profile)) return Result<AccessUnit>::fail(encoderFailure);
    QImage frame = size == input.size() ? input : input.scaled(size, Qt::IgnoreAspectRatio, Qt::FastTransformation);
    if (frame.format() != QImage::Format_RGB32 && frame.format() != QImage::Format_ARGB32)
        frame = frame.convertToFormat(QImage::Format_RGB32);
    if (frame.isNull()) return Result<AccessUnit>::fail(encoderFailure);
    const auto sample = filledSample(DWORD(size.width() * size.height() * 3 / 2),
                                     [&](BYTE *dst) { convertNV12(frame, dst); });
    auto output = m_impl->process(sample, keyframe);
    if (!output && m_impl->accelerated) {
        m_impl->transform.close();
        m_impl->preferHardware = false;
        if (!m_impl->init(size, profile)) return Result<AccessUnit>::fail(encoderFailure);
        return m_impl->process(sample, true);
    }
    return output;
}
Result<AccessUnit> VideoEncoder::pushTexture(void *native, VideoProfile profile, bool keyframe) {
    auto *texture = static_cast<ID3D11Texture2D *>(native);
    const auto fail = Result<AccessUnit>::fail(encoderFailure);
    if (!texture) return fail;
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    profile.clamp();
    const auto size = profile.fit(QSize(int(desc.Width), int(desc.Height)));
    if (!m_impl->gpu.setup(texture, size, profile.fps) || !m_impl->init(size, profile, true)) return fail;
    auto result = m_impl->process(m_impl->gpu.convert(texture), keyframe);
    if (!result && m_impl->gpu.direct) {
        m_impl->allowDirect = false;
        m_impl->transform.close();
        if (!m_impl->init(size, profile, true)) return fail;
        result = m_impl->process(m_impl->gpu.convert(texture), true);
    }
    return result;
}

struct VideoDecoder::Impl {
    Runtime runtime;
    Transform transform;
    int stride = 0, rows = 0;
    QSize dimensions;
    qint64 index = 0;
    bool outputType() {
        for (DWORD n = 0; n < 64; ++n) {
            ComPtr<IMFMediaType> type;
            if (FAILED(transform.mft->GetOutputAvailableType(0, n, type.GetAddressOf()))) break;
            GUID subtype{};
            if (FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype)) || subtype != MFVideoFormat_NV12) continue;
            UINT32 w = 0, h = 0, pitch = 0;
            if (FAILED(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &w, &h)) ||
                int(w) < dimensions.width() || int(h) < dimensions.height() ||
                w > videoMaxWidth || h > videoMaxHeight || int(w) - dimensions.width() > 15 ||
                int(h) - dimensions.height() > 15) return false;
            if (FAILED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &pitch))) pitch = w;
            if (pitch < w || pitch > 8192 || FAILED(transform.mft->SetOutputType(0, type.Get(), 0))) return false;
            stride = int(pitch); rows = int(h);
            return true;
        }
        return false;
    }
    bool init(QSize size) {
        if (!runtime.ok || size.isEmpty()) return false;
        if (transform.active && dimensions == size) return true;
        transform.close();
        dimensions = size;
        index = 0;
        if (FAILED(CoCreateInstance(CLSID_CMSH264DecoderMFT, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&transform.mft))) || !transform.setup()) return false;
        const auto input = format(MFVideoFormat_H264, size, 60);
        return input && SUCCEEDED(transform.mft->SetInputType(0, input.Get(), 0)) &&
            outputType() && transform.begin();
    }
    QVideoFrame yuv(IMFSample *sample) const {
        ComPtr<IMFMediaBuffer> data;
        if (!sample || FAILED(sample->ConvertToContiguousBuffer(data.GetAddressOf()))) return {};
        QVideoFrameFormat format(dimensions, QVideoFrameFormat::Format_NV12);
        format.setColorRange(QVideoFrameFormat::ColorRange_Video);
        format.setColorSpace(QVideoFrameFormat::ColorSpace_BT709);
        QVideoFrame frame(format);
        if (!frame.isValid() || !frame.map(QVideoFrame::WriteOnly)) return {};
        BYTE *ptr = nullptr;
        DWORD available = 0;
        if (FAILED(data->Lock(&ptr, nullptr, &available))) { frame.unmap(); return {}; }
        bool ok = available >= DWORD(stride * rows * 3 / 2);
        if (ok) {
            for (int plane = 0; plane < 2; ++plane) {
                auto *dst = frame.bits(plane);
                const auto *src = ptr + (plane ? stride * rows : 0);
                const auto pitch = frame.bytesPerLine(plane);
                const int height = dimensions.height() / (plane ? 2 : 1);
                if (!dst || pitch < dimensions.width() || frame.mappedBytes(plane) < pitch * height) {
                    ok = false; break;
                }
                if (pitch == stride && pitch == dimensions.width()) {
                    std::memcpy(dst, src, size_t(pitch) * height);
                } else {
                    for (int y = 0; y < height; ++y)
                        std::memcpy(dst + pitch * y, src + stride * y, size_t(dimensions.width()));
                }
            }
        }
        data->Unlock();
        frame.unmap();
        return ok ? frame : QVideoFrame{};
    }
};
VideoDecoder::VideoDecoder() : m_impl(std::make_unique<Impl>()) {}
VideoDecoder::~VideoDecoder() = default;
bool VideoDecoder::supported() {
    Runtime runtime;
    ComPtr<IMFTransform> decoder;
    return runtime.ok && SUCCEEDED(CoCreateInstance(CLSID_CMSH264DecoderMFT, nullptr,
                                  CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&decoder)));
}
void VideoDecoder::reset() {
    m_impl->transform.close();
    m_impl->dimensions = {};
}
Result<QVideoFrame> VideoDecoder::push(const QByteArray &bytes) {
    auto fail = [&] {
        reset();
        return Result<QVideoFrame>::fail(decoderFailure);
    };
    const auto info = inspectVideo(bytes);
    if (!info) return fail();
    if (info.value.idr && info.value.headers) {
        if (!m_impl->init(info.value.size)) return fail();
    } else if (!m_impl->transform.active) return fail();
    const auto input = filledSample(DWORD(bytes.size()), [&](BYTE *dst) {
        std::memcpy(dst, bytes.constData(), size_t(bytes.size()));
    });
    if (!input) return fail();
    input->SetSampleTime(m_impl->index++ * 10000000LL / 60);
    input->SetSampleDuration(10000000LL / 60);
    if (info.value.idr) input->SetUINT32(MFSampleExtension_CleanPoint, TRUE);
    if (m_impl->index == 1) input->SetUINT32(MFSampleExtension_Discontinuity, TRUE);
    if (FAILED(m_impl->transform.mft->ProcessInput(0, input.Get(), 0))) return fail();
    for (int i = 0; i < 3; ++i) {
        ComPtr<IMFSample> output;
        const HRESULT hr = m_impl->transform.read(output);
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) return {};
        if (hr == MF_E_TRANSFORM_STREAM_CHANGE && m_impl->outputType()) continue;
        if (FAILED(hr) || !output) return fail();
        auto frame = m_impl->yuv(output.Get());
        if (!frame.isValid()) return fail();
        return {std::move(frame), {}};
    }
    return fail();
}
} // namespace PaDesk::Screen
#endif
