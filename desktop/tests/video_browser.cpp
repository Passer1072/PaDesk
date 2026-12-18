#include "remoteprotocol.h"
#include "remotetransport.h"
#include "video.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QPainter>
#include <QTimer>

// Isolated interoperability adapter. One local offer on stdin, no network
// signaling service, screen source, OS input sink or authentication secrets.
using namespace PaDesk;
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QFile input, output;
    if (!initCrypto() || !input.open(stdin, QIODevice::ReadOnly) || !output.open(stdout, QIODevice::WriteOnly))
        return 2;
    const auto write = [&](const QJsonObject &item) {
        output.write(QJsonDocument(item).toJson(QJsonDocument::Compact));
        output.write("\n");
        output.flush();
    };
    const auto line = input.readLine(100000);
    const auto offer = QJsonDocument::fromJson(line).object()["sdp"].toString();
    if (line.size() >= 99999 || offer.isEmpty() || offer.size() > 65536) return 3;
    bool video = !app.arguments().contains("--jpeg");
    if (video && (!RemoteTransport::supportsVideo() || !Screen::VideoEncoder::supported())) return 77;
    const bool forceFallback = app.arguments().contains("--fallback");
    RemoteTransport transport;
    QElapsedTimer clock;
    QTimer frames, pulse;
    frames.setTimerType(Qt::PreciseTimer);
    pulse.setInterval(2000);
    Screen::VideoEncoder codec;
    Screen::VideoProfile profile{1280, 30, 68};
    QImage scene(1280, 720, QImage::Format_RGB32);
    scene.fill(QColor(19, 35, 64));
    {
        QPainter painter(&scene);
        for (int row = 20; row < 720; row += 34)
            for (int col = 0; col < 1280; col += 75)
                painter.fillRect(col + 2, row, 53, 18, QColor((row + col) % 256, 154, (col + 32) % 256));
    }
    bool idr = true;
    int sent = 0, h264 = 0, jpeg = 0, pongs = 0;
    auto finish = [&] { app.exit(sent > 0 ? 0 : 4); };
    auto switchFormat = [&] {
        if (!video) return;
        video = false;
        transport.sendControl({{"t", "fallback"}, {"format", "jpeg-v1"}});
        frames.setInterval(83);
        write({{"format", "jpeg-v1"}});
    };
    QObject::connect(&transport, &RemoteTransport::localDescription, [&](const QString &sdp) {
        write({{"sdp", sdp}});
    });
    QObject::connect(&transport, &RemoteTransport::opened, [&] {
        clock.start();
        write({{"ready", true}, {"format", video ? "h264-rtp-v1" : "jpeg-v1"}});
        frames.start(video ? 33 : 83);
        pulse.start();
        QTimer::singleShot(18000, &app, finish);
        if (forceFallback) QTimer::singleShot(6500, &app, switchFormat);
    });
    QObject::connect(&transport, &RemoteTransport::closed, [&] { app.exit(sent > 0 ? 0 : 5); });
    QObject::connect(&transport, &RemoteTransport::keyframeRequested, [&] { idr = true; });
    QObject::connect(&transport, &RemoteTransport::input, [&](const QJsonObject &msg, bool movement) {
        if (movement) return;
        const auto type = msg["t"].toString();
        if (type == "ping") transport.sendControl({{"t", "pong"}, {"n", msg["n"]}});
        if (type == "pong") ++pongs;
        if (type == "end") finish();
        if (type == "idr") idr = true;
        if (type == "fallback" && msg["format"] == "jpeg-v1") switchFormat();
        if (type == "quality" && video) {
            profile.width = qBound(640, msg["width"].toInt(1280), 1280);
            profile.fps = qBound(5, msg["fps"].toInt(30), 30);
            profile.quality = qBound(35, msg["quality"].toInt(68), 85);
            frames.setInterval(1000 / profile.fps);
        }
    });
    QObject::connect(&pulse, &QTimer::timeout, [&] {
        transport.sendControl({{"t", "ping"}, {"n", clock.elapsed()}});
        write({{"sent", sent}, {"h264", h264}, {"jpeg", jpeg}, {"pongs", pongs}});
    });
    QObject::connect(&frames, &QTimer::timeout, [&] {
        const auto time = quint32(clock.elapsed());
        {
            QPainter painter(&scene);
            painter.fillRect(0, 270, 1280, 180, QColor(18, 50, 84));
            painter.fillRect(int(time / 6) % 1170, 300, 110, 120, QColor(47, 202, 151));
        }
        if (video) {
            const auto packet = codec.push(scene, profile, std::exchange(idr, false));
            if (!packet) return switchFormat();
            if (packet.value.bytes.isEmpty()) return;
            if (!transport.sendVideo(packet.value.bytes, time * 90, packet.value.idr)) return switchFormat();
            ++h264;
        } else {
            if (!transport.writable()) return;
            const auto image = Screen::encode(scene, {}, sent + 1, time);
            if (!image || !transport.sendFrame(Screen::fragmentFrame(image.value))) return;
            ++jpeg;
        }
        ++sent;
    });
    QTimer::singleShot(0, &transport, [&] { transport.negotiate(false, offer, true, video); });
    QTimer::singleShot(36000, &app, [&] { app.exit(6); });
    const int code = app.exec();
    transport.close();
    write({{"sent", sent}, {"h264", h264}, {"jpeg", jpeg}, {"pongs", pongs}, {"exit", code}});
    return code;
}
