#pragma once
#include "crypto.h"
#include <QImage>
#include <QMap>
#include <QSet>
#include <QSize>
#include <functional>
#include <optional>

namespace PaDesk::Screen {
constexpr int maxFrameBytes = 1024 * 1024;
constexpr int header = 24;
constexpr int fragment = 16384 - header;
constexpr int maxWidth = 1920;
constexpr int maxHeight = 1080;
struct Profile {
    int width = 1280;
    int fps = 12;
    int quality = 62;
    void clamp();
    QSize bounds() const;
};
struct Encoded {
    QByteArray jpeg;
    QSize size;
    quint32 number = 0, stamp = 0;
};
Result<Encoded> encode(QImage image, Profile profile, quint32 number, quint32 stamp);
QList<QByteArray> fragmentFrame(const Encoded &frame);
Result<QImage> decode(const Encoded &frame);

class Assembler {
public:
    std::optional<Encoded> push(const QByteArray &packet, qint64 nowMs);
    void clear();
    qsizetype pending() const { return m_frames.size(); }
private:
    struct Pending {
        Encoded value;
        QSet<int> indexes;
        qint64 since = 0;
    };
    QMap<quint32, Pending> m_frames;
    quint32 m_latest = 0;
};

struct Input {
    enum Type { Move, Down, Up, Wheel, KeyDown, KeyUp, Text } type = Move;
    double x = 0, y = 0;
    int button = 0, steps = 0;
    QString code;
};

QString domCode(int qtKey);
bool validCode(const QString &code);

class InputGuard {
public:
    using Sink = std::function<bool(const Input &)>;
    void begin(bool grant, Sink sink);
    void close();
    void release();
    bool consume(const QJsonObject &message, bool movementChannel);
    bool enabled() const { return m_granted && m_focused && bool(m_sink); }
private:
    bool submit(const Input &input);
    bool m_granted = false, m_focused = false;
    qint64 m_movement = 0, m_ordered = 0;
    QSet<QString> m_keys;
    QSet<int> m_buttons;
    double m_x = 0, m_y = 0;
    Sink m_sink;
};
} // namespace PaDesk::Screen
