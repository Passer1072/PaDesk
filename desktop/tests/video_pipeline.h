#pragma once
#include "scene_sink.h"
#include "remotetransport.h"
#include "video.h"
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QQmlEngine>
#include <QPainter>
#include <QTimer>
#include <QThread>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

// Pipelined synthetic measurement. Capture, decoding and presentation never share
// the same event queue. All textures, text and interaction are generated locally.
#include "video_source.h"
namespace Synthetic {
struct Received {
    QByteArray bytes;
    int index = -1;
    qint64 when = 0;
};
inline void profile(const char *label, QList<qint64> samples) {
    if (samples.isEmpty()) return;
    std::sort(samples.begin(), samples.end());
    const auto at = [&](int p) { return samples[(samples.size() - 1) * p / 100] / 1e6; };
    qInfo() << label << "p50/p95/p99 ms" << at(50) << at(95) << at(99);
}
} // namespace Synthetic

inline int runPipeline(QGuiApplication &app, int target) {
    using namespace Synthetic;
    if (!initCrypto() || !RemoteTransport::supportsVideo() ||
        !Screen::VideoEncoder::supported() || !Screen::VideoDecoder::supported()) return 77;
    QQmlEngine engine;
    SyntheticScene scene;
    if (!scene.initialize(engine, QSize(2560, 1440))) return 14;
    RemoteTransport viewer, host;
    QElapsedTimer clock;
    std::atomic_bool running{true}, request{true};
    std::atomic_int pending{0};
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<Received> queue;
    QList<qint64> encoding, decoding, drawing, delivery, complete, interval;
    QVector<qint64> capture(target), tx(target);
    int sent = 0, arrived = 0, decoded = 0, rendered = 0, checked = 0, invalid = 0;
    int ready = 0, keyframes = 0, plis = 0, maxDepth = 0, dropped = 0;
    quint32 base = 0;
    qint64 byteCount = 0, lastDraw = 0, firstDraw = 0, firstDelivery = 0;
    std::thread producer, consumer;
    auto report = [&] {
        qInfo() << "synthetic 2560x1440 target 60 fps, requested" << target << "sent" << sent
            << "received" << arrived << "decoded" << decoded << "offscreen renders" << rendered
            << "verified color stamps" << checked << "invalid" << invalid << "drops" << dropped
            << "queue high water" << maxDepth << "IDR" << keyframes << "PLI" << plis;
        qInfo() << "steady fps" << (rendered > 1 ? double(rendered - 1) * 1e9 / double(lastDraw - firstDraw) : 0.0)
            << "elapsed ms" << lastDraw / 1e6 << "first frame ms" << firstDelivery / 1e6
            << "payload Mbps" << 8000.0 * double(byteCount) / qMax<qint64>(lastDraw, 1);
        profile("encode", encoding); profile("network loopback", delivery);
        profile("decode", decoding); profile("Qt Quick D3D11 submission", drawing);
        profile("frame interval", interval); profile("generate-to-offscreen", complete);
        app.exit(sent == target && checked > 0 && invalid == 0 && rendered >= target * 95 / 100 &&
                         plis > 0 && keyframes >= 2 ? 0 : 20);
    };
    auto fail = [&](int code) { QMetaObject::invokeMethod(&app, [&, code] { app.exit(code); }, Qt::QueuedConnection); };
    auto consume = [&] {
        Screen::VideoDecoder decoder;
        // Baseline H.264 has no B frames. Media Foundation may buffer an
        // input, so compare each output with its oldest pending color stamp.
        std::deque<int> inputIndices;
        while (running) {
            Received received;
            {
                std::unique_lock guard(mutex);
                changed.wait(guard, [&] { return !running || !queue.empty(); });
                if (!running) return;
                received = std::move(queue.front()); queue.pop_front();
            }
            inputIndices.push_back(received.index);
            const auto begin = clock.nsecsElapsed();
            auto result = decoder.push(received.bytes);
            const auto duration = clock.nsecsElapsed() - begin;
            const auto index = inputIndices.front();
            if (!result) inputIndices.clear(); // Decoder reset on error.
            else if (result.value.isValid()) inputIndices.pop_front();
            QMetaObject::invokeMethod(&app, [&, frame = std::move(result), index, duration] {
                if (!running) return;
                if (!frame || !frame.value.isValid()) {
                    ++dropped;
                    if (!frame) viewer.requestKeyframe();
                    else qInfo() << "decoder buffered input at index" << index;
                    return;
                }
                ++decoded;
                decoding.append(duration);
                const auto t = clock.nsecsElapsed();
                scene.sink()->setVideoFrame(frame.value);
                const bool verify = index % 59 == 15;
                if (!scene.draw(verify ? index % 3 : -1)) ++invalid;
                if (verify) ++checked;
                const auto drawn = clock.nsecsElapsed();
                drawing.append(drawn - t);
                if (!rendered) firstDraw = drawn;
                else interval.append(drawn - lastDraw);
                lastDraw = drawn;
                complete.append(drawn - capture[index]);
                ++rendered;
                if (rendered == target) QTimer::singleShot(20, &app, report);
            }, Qt::QueuedConnection);
        }
    };
    auto produce = [&] {
        Source source;
        Screen::VideoEncoder encoder;
        if (!source.initialize()) return fail(77);
        const Screen::VideoProfile settings{2560, 60, 70};
        for (int i = 0; i < 4; ++i) {
            source.update(i, 0);
            auto test = encoder.pushTexture(source.texture.Get(), settings, true);
            if (!test || !encoder.directTexture()) return fail(77);
        }
        FrameClock pace;
        const auto start = std::chrono::steady_clock::now();
        for (int n = 0; n < target && running; ++n) {
            pace.wait(start + std::chrono::nanoseconds(n * 1000000000LL / 60));
            const auto stamp = clock.nsecsElapsed();
            source.update(n, stamp / 1000000);
            const auto begin = clock.nsecsElapsed();
            auto result = encoder.pushTexture(source.texture.Get(), settings, request.exchange(false));
            const auto duration = clock.nsecsElapsed() - begin;
            if (!result || result.value.bytes.isEmpty()) return fail(21);
            if (++pending > 8) return fail(22);
            QMetaObject::invokeMethod(&app, [&, packet = std::move(result.value), n, stamp, duration] {
                if (!running) return;
                --pending;
                capture[n] = stamp;
                tx[n] = clock.nsecsElapsed();
                if (!host.sendVideo(packet.bytes, quint32(n) * 1500, packet.idr)) return app.exit(23);
                encoding.append(duration);
                byteCount += packet.bytes.size(); ++sent; keyframes += packet.idr;
                if (sent == target) QTimer::singleShot(850, &app, report);
            }, Qt::QueuedConnection);
        }
    };
    QObject::connect(&host, &RemoteTransport::keyframeRequested, [&] { request = true; ++plis; });
    QObject::connect(&viewer, &RemoteTransport::videoFrame, [&](const QByteArray &packet, quint32 timestamp) {
        if (!arrived) { base = timestamp; firstDelivery = clock.nsecsElapsed(); }
        const auto n = int((timestamp - base) / 1500);
        if (n < 0 || n >= sent) { ++invalid; return; }
        const auto when = clock.nsecsElapsed();
        delivery.append(when - tx[n]);
        if (++arrived == 60) viewer.requestKeyframe();
        {
            std::unique_lock guard(mutex);
            if (queue.size() >= 3) { ++dropped; request = true; return; }
            queue.push_back({packet, n, when});
            maxDepth = qMax(maxDepth, int(queue.size()));
        }
        changed.notify_one();
    });
    auto open = [&] {
        if (++ready != 2) return;
        clock.start();
        consumer = std::thread(consume);
        producer = std::thread(produce);
    };
    QObject::connect(&host, &RemoteTransport::opened, open);
    QObject::connect(&viewer, &RemoteTransport::opened, open);
    QObject::connect(&viewer, &RemoteTransport::localDescription, [&](const QString &offer) {
        host.negotiate(false, offer, true, true);
    });
    QObject::connect(&host, &RemoteTransport::localDescription, [&](const QString &answer) { viewer.answer(answer); });
    QObject::connect(&host, &RemoteTransport::closed, [&] { app.exit(24); });
    QObject::connect(&viewer, &RemoteTransport::closed, [&] { app.exit(25); });
    QTimer::singleShot(0, &viewer, [&] { viewer.negotiate(true, {}, true, true); });
    QTimer::singleShot(target * 25 + 15000, &app, [&] { app.exit(26); });
    const int result = app.exec();
    { std::unique_lock guard(mutex); running = false; }
    changed.notify_all();
    if (producer.joinable()) producer.join();
    if (consumer.joinable()) consumer.join();
    viewer.close(); host.close();
    return result;
}
