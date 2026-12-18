#pragma once
#include <QElapsedTimer>
#include <QRandomGenerator>
#include <QString>

namespace PaDesk::Network {

// One outstanding long poll per foreground session. The original short timer
// stays available for pending-device checks and old servers.
class Feed {
public:
    QString begin(qint64 after) {
        clock.start();
        return "/events?after=" + QString::number(after) + "&limit=50" +
            (legacy ? QString{} : QStringLiteral("&wait_ms=15000&inline=1"));
    }
    int onError(int status) {
        if (!legacy && status == 400) {
            legacy = true;
            return 0; // probe a v1 server once, then use its original interval
        }
        const int ms = qMin(15000, 1000 << failures);
        failures = qMin(4, failures + 1);
        return ms + int(QRandomGenerator::global()->bounded(250u));
    }
    int onSuccess(int count) {
        failures = 0;
        if (legacy) return count == 50 ? 0 : -1;
        // A proxy or old implementation may ignore unknown wait parameters.
        // Never spin on an immediate empty response.
        if (count == 0 && clock.isValid() && clock.elapsed() < 300) {
            if (++early >= 2) {
                legacy = true;
                return -1;
            }
            return 500;
        }
        early = 0;
        return 0;
    }
private:
    QElapsedTimer clock;
    int early = 0;
    int failures = 0;
    bool legacy = false;
};

} // namespace PaDesk::Network
