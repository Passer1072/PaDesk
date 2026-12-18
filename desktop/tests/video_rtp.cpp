#include "remotetransport.h"
#include "video.h"
#include "video_pipeline.h"
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QMutex>
#include <QMutexLocker>
#include <atomic>
#include <array>
#include <QElapsedTimer>
#include <QImage>
#include <QPainter>
#include <QRegularExpression>
#include <QTimer>
#include <QVideoSink>
#include <QDebug>
#include <windows.h>
#include <wrl/client.h>
#include <d3d11.h>

using namespace PaDesk;
using Microsoft::WRL::ComPtr;

int main(int argc, char **argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    bool gpuRender = false;
    for (int i = 1; i < argc; ++i)
        if (QByteArray(argv[i]) == "--gpu-render" || QByteArray(argv[i]) == "--stress") gpuRender = true;
    if (gpuRender) {
        qputenv("QT_QUICK_BACKEND", "rhi");
        qputenv("QSG_RHI_BACKEND", "d3d11");
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
    }
    QGuiApplication app(argc, argv);
    const bool stress = app.arguments().contains("--stress");
    const bool render = app.arguments().contains("--render");
    const bool hd = app.arguments().contains("--1080p");
    const bool mixed = app.arguments().contains("--mixed-profiles");
    const bool trickle = app.arguments().contains("--trickle");
    if (gpuRender) return runPipeline(app, stress ? 3600 : 180);
    if (!initCrypto() || !RemoteTransport::supportsVideo() ||
        !Screen::VideoEncoder::supported() || !Screen::VideoDecoder::supported()) return 77;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> texture;
    const QSize size = hd ? QSize(1920, 1080) : QSize(2560, 1440);
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT, nullptr, 0,
        D3D11_SDK_VERSION, &device, nullptr, &context))) return 77;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = UINT(size.width()); desc.Height = UINT(size.height());
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &texture))) return 77;
    QImage frame(size, QImage::Format_RGB32);
    frame.fill(QColor(29, 42, 73));
    {
        QPainter paint(&frame);
        for (int y = 50; y < size.height(); y += 25)
            for (int x = 0; x < size.width(); x += 66)
                paint.fillRect(x, y, 45, 16, QColor((x + y) & 255, (y + 70) & 255, x & 255));
    }
    context->UpdateSubresource(texture.Get(), 0, nullptr, frame.constBits(), UINT(frame.bytesPerLine()), 0);
    Screen::VideoProfile profile{size.width(), 60, 70};
    QQmlApplicationEngine engine;
    QVideoSink local;
    QVideoSink *sink = &local;
    QQuickWindow *window = nullptr;
    if (render) {
        engine.loadData(R"qml(import QtQuick
import QtMultimedia
Window {
    width: 2560
    height: 1440
    visible: true
    VideoOutput { objectName: "target"; anchors.fill: parent }
}
)qml");
        if (engine.rootObjects().isEmpty()) return 13;
        window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        if (!window) return 13;
        auto *target = window->findChild<QObject *>("target");
        if (!target) return 13;
        sink = qvariant_cast<QVideoSink *>(target->property("videoSink"));
        if (!sink) return 13;
    }
    Screen::VideoEncoder encoder;
    Screen::VideoDecoder decoder;
    // The texture contains generated rectangles. No display or physical input is opened.
    const auto warm = encoder.pushTexture(texture.Get(), profile, true);
    if (!warm || !encoder.hardware()) return 77;
    const auto &headers = warm.value.bytes;
    for (qsizetype i = 0; (i = headers.indexOf(QByteArrayView("\0\0\1", 3), i)) >= 0; i += 3) {
        if (i + 6 >= headers.size() || (headers.at(i + 3) & 31) != 7) continue;
        qInfo() << "hardware SPS profile-level-id" << headers.mid(i + 4, 3).toHex();
        break;
    }
    if (!warm.value.bytes.isEmpty() && !decoder.push(warm.value.bytes)) return 4;
    RemoteTransport viewer, host;
    QElapsedTimer timer;
    QTimer pacing;
    Screen::VideoPacer pacer;
    pacing.setTimerType(Qt::PreciseTimer);
    pacing.setSingleShot(true);
    const int target = stress ? 3600 : 180;
    int ready = 0, sent = 0, displayed = 0, requests = 0, failures = 0, idr = 0;
    bool key = true;
    qint64 bytes = 0, last = 0;
    QList<qint64> tx, latencies, frameIntervals, displayedIntervals, encoderTimes, decoderTimes;
    qint64 lastSwap = 0, firstSwap = 0;
    int swapped = 0, swappedIndex = -1;
    std::atomic_int submitted{-1};
    QMutex lock;
    QMetaObject::Connection onSwap;
    if (window) {
        onSwap = QObject::connect(window, &QQuickWindow::frameSwapped, &app, [&] {
            const int latest = submitted.load();
            QMutexLocker guard(&lock);
            if (latest < 0 || latest == swappedIndex) return;
            const auto now = timer.nsecsElapsed();
            if (swapped) displayedIntervals.append(now - lastSwap);
            else firstSwap = now;
            lastSwap = now;
            ++swapped;
            swappedIndex = latest;
        }, Qt::DirectConnection);
    }
    quint32 base = 0;
    auto done = [&] {
        if (displayed == 0) { qWarning() << "no rendered frames" << sent << failures; app.exit(5); return; }
        std::sort(latencies.begin(), latencies.end());
        QMutexLocker guard(&lock);
        auto distribution = [](const char *label, const QList<qint64> &series) {
            if (series.isEmpty()) return;
            auto values = series;
            std::sort(values.begin(), values.end());
            auto at = [&](int p) { return values[(values.size() - 1) * p / 100] / 1e6; };
            qInfo() << label << "p50/p95/p99 ms" << at(50) << at(95) << at(99);
        };
        distribution("encode", encoderTimes); distribution("decode", decoderTimes);
        distribution("receive interval", frameIntervals); distribution("scene interval", displayedIntervals);
        if (window) qInfo() << "offscreen unique frame swaps" << swapped << "fps"
            << (swapped > 1 ? double(swapped - 1) * 1e9 / double(lastSwap - firstSwap) : 0.0);
        auto pct = [&](int p) { return latencies.isEmpty() ? -1.0 : latencies[(latencies.size() - 1) * p / 100] / 1e6; };
        qInfo() << (hd ? "1080p" : "2K") << "RTP loopback: sent" << sent << "decoded" << displayed
            << "level" << host.videoLevel() << "mixed" << mixed << "trickle" << trickle
            << "IDR" << idr << "PLI" << requests << "bad" << failures << "bytes" << bytes
            << "directTexture" << encoder.directTexture() << "fps" << double(displayed) * 1e9 / double(last)
            << "p50 ms" << pct(50) << "p95 ms" << pct(95) << "p99 ms" << pct(99);
        app.exit(displayed >= target * 95 / 100 && requests && idr >= 2 && failures == 0 ? 0 : 6);
    };
    QObject::connect(&host, &RemoteTransport::keyframeRequested, [&] { ++requests; key = true; });
    QObject::connect(&viewer, &RemoteTransport::videoFrame, [&](const QByteArray &packet, quint32 timestamp) {
        const auto queued = timer.nsecsElapsed();
        const auto opened = decoder.push(packet);
        decoderTimes.append(timer.nsecsElapsed() - queued);
        if (!opened) { ++failures; viewer.requestKeyframe(); return; }
        if (!opened.value.isValid()) return;
        if (opened.value.size() != size) { app.exit(7); return; }
        sink->setVideoFrame(opened.value);
        submitted.store(displayed);

        if (!displayed) base = timestamp;
        const auto index = int((timestamp - base) / 1500);
        if (last) frameIntervals.append(timer.nsecsElapsed() - last);
        last = timer.nsecsElapsed();
        if (index >= 0 && index < tx.size()) latencies.append(last - tx[index]);
        if (++displayed == 60) viewer.requestKeyframe();
        if (displayed == target) QTimer::singleShot(render ? 80 : 0, &app, done);
    });
    QObject::connect(&pacing, &QTimer::timeout, [&] {
        const int n = sent;
        tx.append(timer.nsecsElapsed());
        pacer.begin(tx.last(), profile.fps);
        std::array<QRgb, 96*48> patch{};
        patch.fill(qRgb((n * 15) & 255, 166, (n * 19) & 255));
        const auto left = UINT((n * 23) % (size.width() - 96));
        D3D11_BOX box{left, 120, 0, left + 96, 168, 1};
        context->UpdateSubresource(texture.Get(), 0, &box, patch.data(), 96 * 4, 0);
        if (render) {
            // Independent generated geometry, frame number and monotonic timestamp.
            // Update only a tile to model a scrolling desktop and an animated pane.
            QImage tile(864, 288, QImage::Format_RGB32);
            tile.fill(QColor(18, 35, 57));
            QPainter painter(&tile);
            QFont font; font.setPixelSize(26); painter.setFont(font); painter.setPen(Qt::white);
            painter.drawText(18, 36, QString("Frame %1    %2 ms").arg(n).arg(timer.elapsed()));
            for (int row = -1; row < 9; ++row) {
                const int y = 75 + row * 32 - (n * 2 % 32);
                if (y > 50) painter.drawText(16, y, QString("PaDesk   %1 x %2    line %3")
                    .arg(size.width()).arg(size.height()).arg(row + n / 16));
            }
            painter.fillRect(500 + (n * 7) % 260, 46, 92, 222, QColor(n % 255, 137, 207));
            painter.end();
            D3D11_BOX area{80, 320, 0, 944, 608, 1};
            context->UpdateSubresource(texture.Get(), 0, &area, tile.constBits(), UINT(tile.bytesPerLine()), 0);
        }
        const auto started = timer.nsecsElapsed();
        const auto packet = encoder.pushTexture(texture.Get(), profile, key);
        encoderTimes.append(timer.nsecsElapsed() - started);
        key = false;
        if (!packet || packet.value.bytes.isEmpty()) { qWarning() << "encode" << sent; app.exit(8); return; }
        if (!host.sendVideo(packet.value.bytes, quint32(sent) * 1500, packet.value.idr)) {
            qWarning() << "send" << sent; app.exit(9); return;
        }
        bytes += packet.value.bytes.size();
        idr += packet.value.idr;
        if (++sent < target) pacing.start(pacer.delayMs(timer.nsecsElapsed()));
        else QTimer::singleShot(800, &app, done);
    });
    auto opened = [&] {
        if (++ready != 2) return;
        if (host.videoLevel() != (hd ? 42 : 51) || viewer.videoLevel() != host.videoLevel()) return app.exit(14);
        timer.start();
        pacing.start(0);
    };
    QObject::connect(&host, &RemoteTransport::opened, opened);
    QObject::connect(&viewer, &RemoteTransport::opened, opened);
    QObject::connect(&viewer, &RemoteTransport::localCandidates, &host, &RemoteTransport::addCandidates);
    QObject::connect(&host, &RemoteTransport::localCandidates, &viewer, &RemoteTransport::addCandidates);
    QObject::connect(&viewer, &RemoteTransport::localDescription, [&](QString offer) {
        if (hd) offer.replace("42e033", "42e02a", Qt::CaseInsensitive);
        if (mixed) {
            // Model an iOS offer with a lower level first, an incompatible
            // packetization mode and a reserved level ID.
            const QRegularExpression videoLine(QStringLiteral(R"((m=video [^\r\n]+) 102\r\n)"));
            if (!videoLine.match(offer).hasMatch()) return app.exit(15);
            offer.replace(videoLine, "\\1 96 97 98 102\r\n");
            offer.replace("a=rtpmap:102 ",
                          "a=rtpmap:96 H264/90000\r\na=fmtp:96 packetization-mode=1;profile-level-id=42e01f\r\n"
                          "a=rtpmap:97 H264/90000\r\na=fmtp:97 packetization-mode=0;profile-level-id=42e034\r\n"
                          "a=rtpmap:98 H264/90000\r\na=fmtp:98 packetization-mode=1;profile-level-id=42e031\r\n"
                          "a=rtpmap:102 ");
        }
        host.negotiate(false, offer, true, true, trickle);
    });
    QObject::connect(&host, &RemoteTransport::localDescription, [&](const QString &answer) {
        viewer.answer(answer);
    });
    QObject::connect(&host, &RemoteTransport::closed, [&] { qWarning() << "host closed"; app.exit(10); });
    QObject::connect(&viewer, &RemoteTransport::closed, [&] { qWarning() << "viewer closed"; app.exit(11); });
    QTimer::singleShot(0, &viewer, [&] { viewer.negotiate(true, {}, true, true, trickle); });
    QTimer::singleShot(stress ? 120000 : 20000, &app, [&] { qWarning() << "timeout" << ready << sent << displayed; app.exit(12); });
    const auto code = app.exec();
    QObject::disconnect(onSwap);
    viewer.close(); host.close();
    return code;
}
