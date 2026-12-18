#include "remotetransport.h"
#include "video.h"
#include "route.h"
#include "synthetic_loss.h"
#include "keyframebudget.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QTimer>
#include <atomic>
#include <thread>
#include <algorithm>
#include <cstdio>
#ifdef Q_OS_WIN
#include <QGuiApplication>
#include "../video_source.h"
#else
#include <unistd.h>
#include <fcntl.h>
#include <cerrno>
#endif

namespace {
using namespace PaDesk;
void emitLine(const QJsonObject &message) {
    const auto line = QJsonDocument(message).toJson(QJsonDocument::Compact) + "\n";
    std::fwrite(line.constData(), 1, size_t(line.size()), stdout);
    std::fflush(stdout);
}
// Read exactly one bounded line from a pipe. Never wait on interactive input.
struct OfferPipe {
    QByteArray bytes;
    bool init() {
#ifdef Q_OS_WIN
        return GetFileType(GetStdHandle(STD_INPUT_HANDLE)) == FILE_TYPE_PIPE;
#else
        const int current = fcntl(STDIN_FILENO, F_GETFL);
        return !isatty(STDIN_FILENO) && current >= 0 && fcntl(STDIN_FILENO, F_SETFL, current | O_NONBLOCK) == 0;
#endif
    }
    int poll() {
        char buffer[8192];
#ifdef Q_OS_WIN
        const auto handle = GetStdHandle(STD_INPUT_HANDLE);
        DWORD count = 0, available = 0;
        if (!PeekNamedPipe(handle, nullptr, 0, nullptr, &available, nullptr)) return -1;
        if (!available) return 0;
        if (!ReadFile(handle, buffer, qMin(available, DWORD(sizeof(buffer))), &count, nullptr)) return -1;
#else
        const auto count = ::read(STDIN_FILENO, buffer, sizeof(buffer));
        if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return 0;
        if (count < 0) return -1;
#endif
        if (!count) return -1;
        bytes.append(buffer, int(count));
        if (bytes.size() > 100000) return -1;
        const auto end = bytes.indexOf('\n');
        if (end < 0) return 0;
        return bytes.mid(end + 1).trimmed().isEmpty() ? 1 : -1;
    }
};
QJsonObject metrics(QList<qint64> values) {
    if (values.isEmpty()) return {};
    std::sort(values.begin(), values.end());
    auto pct = [&](int p) { return double(values.at((values.size() - 1) * p / 100)) / 1e6; };
    return {{"p50", pct(50)}, {"p95", pct(95)}, {"p99", pct(99)}};
}
bool colorStamp(QVideoFrame frame, int n) {
    const auto format = frame.pixelFormat();
    if (format != QVideoFrameFormat::Format_NV12 && format != QVideoFrameFormat::Format_YUV420P) return false;
    if (!frame.map(QVideoFrame::ReadOnly)) return false;
    const bool planar = format == QVideoFrameFormat::Format_YUV420P;
    const auto *uv = frame.bits(1) + 4 * frame.bytesPerLine(1) + (planar ? 4 : 8);
    const int u = uv[0], v = planar ? frame.bits(2)[4 * frame.bytesPerLine(2) + 4] : uv[1];
    frame.unmap();
    return n % 3 == 0 ? u > 155 && v < 160 : n % 3 == 1 ? u < 115 && v < 110 : v > 160 && u < 150;
}
} // namespace

int main(int argc, char **argv) {
#ifdef Q_OS_WIN
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
#else
    QCoreApplication app(argc, argv);
#endif
    const auto args = app.arguments();
    auto value = [&](const QString &name) {
        const auto pos = args.indexOf(name);
        return pos >= 1 && pos + 1 < args.size() ? args[pos + 1] : QString{};
    };
    const bool sender = args.contains("--send");
    const auto local = value("--bind"), peer = value("--peer");
    const int seconds = value("--seconds").toInt();
    const int target = seconds * (seconds >= 2 && seconds <= 90 ? 60 : 0);
    const bool loopback = local == "127.0.0.1";
    RemoteTransport transport;
    int lostUnits = 0;
    OfferPipe offer;
    const auto loss = value("--sample-loss");
    const bool fixed = args.contains("--fixed-refresh");
    if (fixed && (!loopback || peer != local)) return 2;
    if (!loss.isEmpty()) {
        if (!sender || !loopback || peer != local) return 2;
        if (loss == "fragment") Measurement::plan = Measurement::SampleLoss::Fragment;
        else if (loss == "marker") Measurement::plan = Measurement::SampleLoss::Marker;
        else return 2;
    }
    if (args.size() != (loss.isEmpty() ? 8 : 10) + int(fixed) || sender == args.contains("--receive") || !target ||
        !transport.bindMeasurement(local, peer) || !offer.init()) return 2;
#ifndef Q_OS_WIN
    if (sender) return 3; // The Linux utility only consumes generated media.
#endif
    if (!RemoteTransport::supportsVideo() || (sender ? !Screen::VideoEncoder::supported() :
                                                    !Screen::VideoDecoder::supported())) return 77;
    QElapsedTimer wall, elapsed;
    wall.start();
    QTimer input, pulse;
    input.setInterval(12); pulse.setInterval(250);
    int sent = 0, received = 0, decoded = 0, failed = 0, checks = 0, invalid = 0, lastIndex = -1, maxQueued = 0;
    int idr = 0, pli = 0;
    qint64 first = 0, last = 0, started = 0, bits = 0, lastProbe = -1, lastPli = -1000;
    quint32 base = 0;
    bool isOpen = false, startedSending = false, agreed = false, stopping = false, done = false;
    bool waitingIdr = true, direct = false;
    QList<qint64> encodeTimes, decodeTimes, frameIntervals, rtts;
    KeyframeBudget recovery;
    auto grantRefresh = [&] {
        const auto now = wall.elapsed();
        if (fixed) return now - lastPli >= 400;
        const auto rtt = rtts.isEmpty() ? 0 : int(rtts.last() / 1000000);
        return sender ? recovery.accept(now) : recovery.request(now, rtt);
    };
    std::atomic_bool keep{true}, needKey{true};
    std::atomic_int queued{0};
    std::thread producer;
    Screen::VideoDecoder decoder;
    const auto role = sender ? "sender" : "receiver";
    auto finish = [&](int status) {
        if (done) return;
        done = true; keep = false;
        const auto frames = sender ? sent : decoded;
        const auto span = qMax<qint64>(1, last - first);
        emitLine({{"type", "result"}, {"role", role}, {"exit", status}, {"size", "2560x1440"},
                  {"transport_fault", status ? transport.measurementFailure() : 0}, {"closed_after_stop", stopping && transport.measurementFailure() != 0},
                  {"lost_units", lostUnits}, {"nack_requests", int(transport.measurementNacks())},
                  {"completed_after_nack", int(transport.measurementCompleted())},
                  {"sample_dropped", int(Measurement::discarded.load())},
                  {"fixed_refresh", fixed},
                  {"max_interval_ms", frameIntervals.isEmpty() ? 0.0 : double(*std::max_element(frameIntervals.cbegin(), frameIntervals.cend())) / 1e6},
                  {"seconds", seconds}, {"target", target}, {"sent", sent}, {"received", received},
                  {"decoded", decoded}, {"missing", sender ? target - sent : target - received},
                  {"decode_failures", failed}, {"color_checks", checks}, {"color_mismatches", invalid},
                  {"idrs", idr}, {"pli", pli}, {"max_queue", maxQueued}, {"direct_texture", direct},
                  {"route", isOpen ? "private-udp-host" : "unverified"},
                  {"ready_ms", started}, {"first_frame_ms", first / 1e6},
                  {"fps", frames > 1 ? double(frames - 1) * 1e9 / double(span) : 0.0},
                  {"wire_payload_mbps", double(bits) * 1000.0 / double(span)},
                  {"encode_ms", metrics(encodeTimes)}, {"decode_ms", metrics(decodeTimes)},
                  {"interval_ms", metrics(frameIntervals)}, {"rtt_ms", metrics(rtts)}});
        app.exit(status);
    };
    auto stamp = [&] {
        const auto now = elapsed.nsecsElapsed();
        if (last) frameIntervals.append(now - last);
        else first = now;
        last = now;
    };
    auto transmit = [&](const QJsonObject &body) {
        if (!done && (!transport.routeVerified() || !transport.sendControl(body))) finish(8);
    };
    auto start = [&] {
        if (!sender || startedSending || !agreed || !isOpen) return;
        startedSending = true;
        elapsed.start();
#ifdef Q_OS_WIN
        producer = std::thread([&] {
            auto stop = [&](int code) { QMetaObject::invokeMethod(&app, [&, code] { finish(code); }); };
            Synthetic::Source source;
            if (!source.initialize()) return stop(10);
            Screen::VideoEncoder encoder;
            const Screen::VideoProfile profile{2560, 60, 70};
            for (int i = 0; i < 3; ++i) {
                source.update(i, 0);
                const auto warm = encoder.pushTexture(source.texture.Get(), profile, true);
                if (!warm || !encoder.directTexture()) return stop(11);
            }
            Synthetic::FrameClock pacing;
            const auto anchor = std::chrono::steady_clock::now();
            for (int n = 0; n < target && keep; ++n) {
                pacing.wait(anchor + std::chrono::nanoseconds(n * 1000000000LL / 60));
                source.update(n, elapsed.elapsed());
                const auto before = elapsed.nsecsElapsed();
                const auto packet = encoder.pushTexture(source.texture.Get(), profile, needKey.exchange(false));
                const auto cost = elapsed.nsecsElapsed() - before;
                if (!packet) return stop(12);
                if (packet.value.bytes.isEmpty()) { needKey = true; continue; }
                const int waiting = ++queued;
                if (waiting > 8) return stop(13);
                QMetaObject::invokeMethod(&app, [&, n, waiting, cost, unit = packet.value] {
                    --queued;
                    if (done || !isOpen) return;
                    if (!transport.routeVerified() || !transport.sendVideo(unit.bytes, quint32(n) * 1500, unit.idr))
                        return finish(14);
                    maxQueued = qMax(maxQueued, waiting);
                    direct = true; ++sent; idr += unit.idr;
                    bits += unit.bytes.size() * 8;
                    encodeTimes.append(cost); stamp();
                });
            }
            QMetaObject::invokeMethod(&app, [&] {
                if (done || !isOpen) return;
                stopping = true;
                transmit({{"t", "done"}, {"frames", target}, {"sent", sent}});
                QTimer::singleShot(4500, &app, [&] { if (!done) finish(15); });
            });
        });
#endif
    };
    QObject::connect(&transport, &RemoteTransport::localDescription, [&](const QString &sdp) {
        emitLine({{"type", sender ? "answer" : "offer"}, {"sdp", sdp}});
    });
    QObject::connect(&transport, &RemoteTransport::opened, [&] {
        if (!transport.routeVerified()) return finish(16);
        isOpen = true; started = wall.elapsed();
        if (sender) base = transport.measurementBase();
        else transmit({{"t", "ready"}});
        pulse.start();
    });
    QObject::connect(&transport, &RemoteTransport::closed, [&] {
        if (!done) finish(!sender && stopping && decoded && checks && !invalid ? 0 : 17);
    });
    QObject::connect(&transport, &RemoteTransport::keyframeRequested, [&] {
        if (sender && grantRefresh()) { ++pli; needKey = true; lastPli = wall.elapsed(); }
    });
    QObject::connect(&transport, &RemoteTransport::input, [&](const QJsonObject &data, bool movement) {
        if (!isOpen || done || movement) return;
        const auto t = data["t"].toString();
        if (t == "ready" && sender && !startedSending) {
            agreed = true;
            transmit({{"t", "start"}, {"base", qint64(base)}, {"frames", target}});
        } else if (t == "start" && !sender && !agreed && data["frames"].toInt() == target) {
            const auto zero = data["base"].toInteger(-1);
            if (zero < 0 || zero > 0xffffffffLL) return finish(18);
            base = quint32(zero); agreed = true; elapsed.start();
            transmit({{"t", "go"}});
        } else if (t == "go" && sender) start();
        else if (t == "probe") transmit({{"t", "echo"}, {"n", data["n"]}});
        else if (t == "echo" && data["n"].toInteger(-2) == lastProbe && lastProbe >= 0)
            rtts.append(wall.nsecsElapsed() - lastProbe);
        else if (t == "done" && !sender && agreed && !stopping && data["frames"].toInt() == target) {
            stopping = true;
            QTimer::singleShot(1100, &app, [&] {
                if (done) return;
                transmit({{"t", "ack"}});
                QTimer::singleShot(300, &app, [&] { finish(decoded && checks && !invalid ? 0 : 19); });
            });
        } else if (t == "ack" && sender && stopping) finish(0);
    });
    QObject::connect(&transport, &RemoteTransport::videoLoss, [&] {
        if (!agreed || !isOpen || done || sender) return;
        ++lostUnits;
        waitingIdr = true;
        if (grantRefresh()) {
            ++pli; transport.requestKeyframe(); lastPli = wall.elapsed();
        }
    });
    QObject::connect(&transport, &RemoteTransport::videoFrame, [&](const QByteArray &bytes, quint32 timestamp) {
        if (!agreed || !isOpen || done || sender) return;
        const auto delta = timestamp - base;
        const int n = int(delta / 1500);
        if (delta % 1500 || n < 0 || n >= target || n <= lastIndex) return;
        if (lastIndex >= 0 && n != lastIndex + 1) waitingIdr = true;
        ++received; bits += bytes.size() * 8; lastIndex = n;
        const auto meta = Screen::inspectVideo(bytes);
        if (meta && meta.value.idr) ++idr;
        if (waitingIdr) {
            if (!meta || !meta.value.idr || !meta.value.headers) {
                if (grantRefresh()) {
                    ++pli; transport.requestKeyframe(); lastPli = wall.elapsed();
                }
                return;
            }
            waitingIdr = false;
        }
        const auto before = elapsed.nsecsElapsed();
        const auto frame = decoder.push(bytes);
        decodeTimes.append(elapsed.nsecsElapsed() - before);
        if (!frame || !frame.value.isValid() || frame.value.size() != QSize(2560, 1440)) {
            ++failed; waitingIdr = true;
            return;
        }
        if (n % 59 == 15) { ++checks; if (!colorStamp(frame.value, n)) ++invalid; }
        ++decoded;
        stamp();
        if (decoded == 60 && grantRefresh()) { ++pli; transport.requestKeyframe(); lastPli = wall.elapsed(); }
    });
    QObject::connect(&pulse, &QTimer::timeout, [&] {
        if (done || !isOpen) return;
        if (!transport.routeVerified()) return finish(16);
        if (!agreed && !sender) transmit({{"t", "ready"}});
        if (!stopping && wall.nsecsElapsed() - lastProbe > 1000000000LL) {
            lastProbe = wall.nsecsElapsed(); transmit({{"t", "probe"}, {"n", lastProbe}});
        }
    });
    QObject::connect(&input, &QTimer::timeout, [&] {
        const auto result = offer.poll();
        if (!result) return;
        input.stop();
        if (result < 0) return finish(20);
        const auto signal = QJsonDocument::fromJson(offer.bytes).object();
        const auto sdp = signal["sdp"].toString();
        if (signal["type"] != (sender ? "offer" : "answer") ||
            !Measurement::exactDescription(sdp, peer)) return finish(21);
        offer.bytes.clear();
        if (sender) transport.negotiate(false, sdp, loopback, true);
        else transport.answer(sdp);
    });
    QTimer::singleShot(0, &app, [&] {
        input.start();
        if (!sender) transport.negotiate(true, {}, loopback, true);
    });
    QTimer::singleShot(30000, &app, [&] { if (!agreed) finish(22); });
    QTimer::singleShot(seconds * 1000 + 40000, &app, [&] { if (!done) finish(23); });
    const int code = app.exec();
    keep = false;
    if (producer.joinable()) producer.join();
    transport.close();
    return code;
}


