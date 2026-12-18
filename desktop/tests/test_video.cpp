#include "video.h"
#include "video_readback.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QPainter>
#include <QDebug>
#include <QFile>
#include <QtEndian>
#include <algorithm>
#include <array>
#ifdef Q_OS_WIN
#include <windows.h>
#include <wrl/client.h>
#include <d3d11.h>
#endif

using namespace PaDesk::Screen;

namespace {
int roundTrip(QSize size, int count, bool hardware, bool gpu = false) {
#ifdef Q_OS_WIN
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    if (gpu) {
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
            nullptr, 0, D3D11_SDK_VERSION, device.GetAddressOf(), nullptr, context.GetAddressOf()))) return 77;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = UINT(size.width()); desc.Height = UINT(size.height());
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        desc.MiscFlags = D3D11_RESOURCE_MISC_GDI_COMPATIBLE;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, texture.GetAddressOf()))) return 77;
    }
#endif
    QFile sample("video-synthetic.pdav");
    if (gpu && QCoreApplication::arguments().contains("--write-synthetic") &&
        !sample.open(QIODevice::WriteOnly | QIODevice::Truncate)) return 9;
    VideoEncoder encoder(hardware);
    VideoDecoder decoder;
    QImage frame(size, QImage::Format_RGB32);
    frame.fill(QColor(31, 62, 112));
    {
        QPainter painter(&frame);
        painter.fillRect(8, 8, 96, 96, QColor(210, 50, 36));
        painter.fillRect(8, 108, 96, 96, QColor(31, 195, 72));
        for (int y = 220; y < size.height(); y += 31)
            for (int x = 0; x < size.width(); x += 65)
                painter.fillRect(x, y, 44, 17, QColor((x + y) & 255, (y + 70) & 255, x & 255));
    }
    VideoProfile profile{size.width(), 60, 70};
    QElapsedTimer timer;
    timer.start();
    int encoded = 0, decoded = 0, idr = 0;
    qint64 encodedBytes = 0;
    QList<qint64> enc, dec;
    for (int n = 0; n < count; ++n) {
        {
            QPainter painter(&frame);
            painter.fillRect((n * 37) % (size.width() - 96), 220, 96, 48,
                             QColor(n * 23 % 256, 135, (n + 57) % 256));
        }
        const bool key = n == 0 || n == count / 2;
#ifdef Q_OS_WIN
        if (gpu) context->UpdateSubresource(texture.Get(), 0, nullptr, frame.constBits(), UINT(frame.bytesPerLine()), 0);
        const auto a = timer.nsecsElapsed();
        const auto packet = gpu ? encoder.pushTexture(texture.Get(), profile, key) : encoder.push(frame, profile, key);
#else
        const auto a = timer.nsecsElapsed();
        const auto packet = encoder.push(frame, profile, key);
#endif
        const auto b = timer.nsecsElapsed();
        if (!packet) { qWarning() << "encode failed" << size << n << packet.error; return 2; }
        if (packet.value.bytes.isEmpty()) continue;
        ++encoded;
        if (sample.isOpen()) {
            const auto length = qToBigEndian(quint32(packet.value.bytes.size()));
            if (sample.write(reinterpret_cast<const char *>(&length), 4) != 4 ||
                sample.write(packet.value.bytes) != packet.value.bytes.size()) return 10;
        }
        idr += packet.value.idr;
        encodedBytes += packet.value.bytes.size();
        const auto result = decoder.push(packet.value.bytes);
        const auto c = timer.nsecsElapsed();
        if (!result) { qWarning() << "decode failed" << size << n << result.error; return 3; }
        if (!result.value.isValid()) continue;
        ++decoded;
        if (result.value.size() != size) return 4;
        if (decoded == 1) {
            const auto image = result.value.toImage();
            if (image.isNull() || image.pixelColor(48, 48).red() < 150 ||
                image.pixelColor(48, 148).green() < 140) return 5;
        }
        if (n >= 3) { enc.append(b - a); dec.append(c - b); }
    }
#ifdef Q_OS_WIN
    if (gpu) {
        // No more producer updates: JPEG fallback must recover the last texture
        // even without a new DXGI frame. Reusing the staging buffer must never
        // overwrite a snapshot already handed to the JPEG worker.
        FrameReadback reader;
        const auto last = reader.copy(device.Get(), context.Get(), texture.Get());
        if (last.isNull() || last != frame) return 11;
        QImage other = frame;
        other.fill(QColor(150, 30, 245));
        context->UpdateSubresource(texture.Get(), 0, nullptr, other.constBits(), UINT(other.bytesPerLine()), 0);
        const auto newer = reader.copy(device.Get(), context.Get(), texture.Get());
        if (newer != other || last != frame) return 12;
        qInfo() << "Stationary GPU frame readback and independent snapshots verified";
    }
#endif
    if (decoded < count - 4 || enc.isEmpty() || idr < 2) {
        qWarning() << "missing frames" << encoded << decoded << idr;
        return 6;
    }
    auto percentile = [](QList<qint64> values, int p) {
        std::sort(values.begin(), values.end());
        return values[(values.size() - 1) * p / 100] / 1000000.0;
    };
    qInfo().nospace() << size << " gpu=" << gpu << " direct=" << encoder.directTexture() << " hw=" << encoder.hardware() << " input=" << count << " encoded=" << encoded
        << " decoded=" << decoded << " idr=" << idr << " bytes=" << encodedBytes
        << " enc_p50_ms=" << percentile(enc, 50) << " enc_p95_ms=" << percentile(enc, 95)
        << " dec_p50_ms=" << percentile(dec, 50) << " dec_p95_ms=" << percentile(dec, 95)
        << " serial_fps=" << double(decoded) * 1000.0 / timer.elapsed();
    return 0;
}
}
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    if (!VideoEncoder::supported() || !VideoDecoder::supported()) return 77;
    if (inspectVideo("invalid") || inspectVideo(QByteArray(videoMaxBytes + 1, '\0'))) return 7;
    if (const auto code = roundTrip({640, 360}, 16, false)) return code;
    if (const auto code = roundTrip({1920, 1080}, 30, true)) return code;
    if (const auto code = roundTrip({2560, 1440}, 60, true)) return code;
    return roundTrip({2560, 1440}, 60, true, true);
}
