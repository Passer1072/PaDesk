#include "video.h"
#include <QCoreApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <QFile>
#include <QtEndian>
#include <algorithm>

using namespace PaDesk::Screen;
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    if (!VideoDecoder::supported()) return 77;
    QFile input;
    if (!input.open(stdin, QIODevice::ReadOnly)) return 1;
    VideoDecoder decoder;
    QElapsedTimer clock;
    QList<qint64> times;
    int count = 0;
    while (count < 60) {
        const auto length = input.read(4);
        if (length.size() != 4) break;
        const auto size = qFromBigEndian<quint32>(length.constData());
        if (!size || size > videoMaxBytes) return 2;
        const auto bytes = input.read(size);
        if (bytes.size() != size) return 3;
        clock.restart();
        const auto decoded = decoder.push(bytes);
        times.append(clock.nsecsElapsed());
        if (!decoded || !decoded.value.isValid() || decoded.value.size() != QSize(2560, 1440)) {
            qWarning() << "invalid decoded frame" << count << decoded.error;
            return 4;
        }
        if (count == 0) {
            const auto image = decoded.value.toImage();
            if (image.isNull() || image.pixelColor(48, 48).red() < 150 ||
                image.pixelColor(48, 148).green() < 140) return 5;
        }
        ++count;
    }
    if (count != 60) return 6;
    std::sort(times.begin(), times.end());
    qInfo() << "2K interop frames" << count << "p50/p95 decode ms" << times[29] / 1e6 << times[56] / 1e6;
    return 0;
}
