#include "remoteprotocol.h"
#include <QBuffer>
#include <QImageReader>
#include <QRegularExpression>
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace PaDesk::Screen {
namespace {
bool validSize(QSize size) {
    return size.width() > 0 && size.height() > 0 && size.width() <= maxWidth && size.height() <= maxHeight;
}
bool validPoint(double x, double y) {
    return std::isfinite(x) && std::isfinite(y) && x >= 0 && y >= 0 && x <= 1 && y <= 1;
}
const auto badImage = QStringLiteral("画面数据无效，已丢弃。");
} // namespace

void Profile::clamp() {
    width = qBound(640, width, maxWidth);
    fps = qBound(3, fps, 24);
    quality = qBound(35, quality, 85);
}
QSize Profile::bounds() const { return {width, qMin(maxHeight, width * 9 / 16)}; }
Result<Encoded> encode(QImage image, Profile profile, quint32 number, quint32 stamp) {
    if (image.isNull() || !number || qint64(image.width()) * image.height() > 33554432)
        return Result<Encoded>::fail(badImage);
    profile.clamp();
    const auto limit = profile.bounds();
    if (image.width() > limit.width() || image.height() > limit.height())
        image = image.scaled(limit, Qt::KeepAspectRatio, Qt::FastTransformation);
    if (!validSize(image.size())) return Result<Encoded>::fail(badImage);
    for (int quality = profile.quality; quality >= 30; quality -= 15) {
        QByteArray jpeg;
        QBuffer buffer(&jpeg);
        if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "JPEG", quality))
            return Result<Encoded>::fail(QStringLiteral("系统缺少 JPEG 编码支持。"));
        if (!jpeg.isEmpty() && jpeg.size() <= maxFrameBytes)
            return {{std::move(jpeg), image.size(), number, stamp}, {}};
    }
    return Result<Encoded>::fail(QStringLiteral("单帧数据过大，请降低分辨率。"));
}
Result<QImage> decode(const Encoded &frame) {
    if (!validSize(frame.size) || frame.jpeg.size() > maxFrameBytes ||
        !frame.jpeg.startsWith(QByteArray::fromHex("ffd8ff"))) return Result<QImage>::fail(badImage);
    QBuffer buffer;
    buffer.setData(frame.jpeg);
    if (!buffer.open(QIODevice::ReadOnly)) return Result<QImage>::fail(badImage);
    QImageReader decoder(&buffer, "jpeg");
    decoder.setAutoDetectImageFormat(false);
    decoder.setAutoTransform(false);
    if (decoder.size() != frame.size) return Result<QImage>::fail(badImage);
    QImage image = decoder.read();
    if (image.isNull() || image.size() != frame.size) return Result<QImage>::fail(badImage);
    return {std::move(image), {}};
}
QList<QByteArray> fragmentFrame(const Encoded &frame) {
    QList<QByteArray> packets;
    if (!frame.number || !validSize(frame.size) || frame.jpeg.isEmpty() || frame.jpeg.size() > maxFrameBytes)
        return packets;
    const auto total = static_cast<int>(frame.jpeg.size());
    const int count = (total + fragment - 1) / fragment;
    packets.reserve(count);
    for (int index = 0; index < count; ++index) {
        const int bytes = qMin(fragment, total - index * fragment);
        QByteArray packet(header + bytes, Qt::Uninitialized);
        auto *out = packet.data();
        std::memcpy(out, "PDJ1", 4);
        qToBigEndian<quint32>(frame.number, out + 4);
        qToBigEndian<quint32>(frame.stamp, out + 8);
        qToBigEndian<quint16>(quint16(frame.size.width()), out + 12);
        qToBigEndian<quint16>(quint16(frame.size.height()), out + 14);
        qToBigEndian<quint16>(quint16(index), out + 16);
        qToBigEndian<quint16>(quint16(count), out + 18);
        qToBigEndian<quint32>(quint32(total), out + 20);
        std::memcpy(out + header, frame.jpeg.constData() + index * fragment, size_t(bytes));
        packets.append(std::move(packet));
    }
    return packets;
}
void Assembler::clear() { m_frames.clear(); m_latest = 0; }
std::optional<Encoded> Assembler::push(const QByteArray &packet, qint64 nowMs) {
    if (packet.size() <= header || packet.size() > header + fragment || !packet.startsWith("PDJ1")) return {};
    const auto *p = packet.constData();
    const auto number = qFromBigEndian<quint32>(p + 4);
    const auto stamp = qFromBigEndian<quint32>(p + 8);
    const QSize size(qFromBigEndian<quint16>(p + 12), qFromBigEndian<quint16>(p + 14));
    const int index = qFromBigEndian<quint16>(p + 16);
    const int count = qFromBigEndian<quint16>(p + 18);
    const auto total = qFromBigEndian<quint32>(p + 20);
    if (number <= m_latest || !validSize(size) || total == 0 || total > maxFrameBytes ||
        index >= count || count != (int(total) + fragment - 1) / fragment ||
        packet.size() != header + qMin(fragment, int(total) - index * fragment)) return {};
    for (auto it = m_frames.begin(); it != m_frames.end();) {
        if (nowMs - it->since > 800) it = m_frames.erase(it);
        else ++it;
    }
    if (!m_frames.contains(number)) {
        if (m_frames.size() >= 2) {
            if (number < m_frames.firstKey()) return {};
            m_frames.remove(m_frames.firstKey());
        }
        Pending item;
        item.since = nowMs;
        item.value = {QByteArray(total, Qt::Uninitialized), size, number, stamp};
        m_frames.insert(number, std::move(item));
    }
    auto &item = m_frames[number];
    if (item.value.size != size || item.value.stamp != stamp || item.value.jpeg.size() != total ||
        item.indexes.contains(index)) return {};
    std::memcpy(item.value.jpeg.data() + index * fragment, p + header, size_t(packet.size() - header));
    item.indexes.insert(index);
    if (item.indexes.size() != count) return {};
    Encoded complete = std::move(item.value);
    m_latest = number;
    while (!m_frames.isEmpty() && m_frames.firstKey() <= number) m_frames.erase(m_frames.begin());
    return complete;
}
QString domCode(int key) {
    if (key >= Qt::Key_A && key <= Qt::Key_Z) return "Key" + QString(QChar(key));
    if (key >= Qt::Key_0 && key <= Qt::Key_9) return "Digit" + QString(QChar(key));
    if (key >= Qt::Key_F1 && key <= Qt::Key_F12) return "F" + QString::number(key - Qt::Key_F1 + 1);
    static const QHash<int, QString> map{
        {Qt::Key_Space, "Space"}, {Qt::Key_Return, "Enter"}, {Qt::Key_Enter, "Enter"},
        {Qt::Key_Tab, "Tab"}, {Qt::Key_Backtab, "Tab"}, {Qt::Key_Backspace, "Backspace"},
        {Qt::Key_Escape, "Escape"}, {Qt::Key_Up, "ArrowUp"}, {Qt::Key_Down, "ArrowDown"},
        {Qt::Key_Left, "ArrowLeft"}, {Qt::Key_Right, "ArrowRight"}, {Qt::Key_Home, "Home"},
        {Qt::Key_End, "End"}, {Qt::Key_PageUp, "PageUp"}, {Qt::Key_PageDown, "PageDown"},
        {Qt::Key_Insert, "Insert"}, {Qt::Key_Delete, "Delete"}, {Qt::Key_Control, "ControlLeft"},
        {Qt::Key_Shift, "ShiftLeft"}, {Qt::Key_Alt, "AltLeft"}, {Qt::Key_Comma, "Comma"},
        {Qt::Key_Period, "Period"}, {Qt::Key_Minus, "Minus"}, {Qt::Key_Equal, "Equal"},
        {Qt::Key_BracketLeft, "BracketLeft"}, {Qt::Key_BracketRight, "BracketRight"},
        {Qt::Key_Slash, "Slash"}, {Qt::Key_Backslash, "Backslash"}, {Qt::Key_QuoteLeft, "Backquote"},
        {Qt::Key_Apostrophe, "Quote"}, {Qt::Key_Semicolon, "Semicolon"}};
    return map.value(key);
}
bool validCode(const QString &code) {
    static const QRegularExpression keys(QStringLiteral(
        R"(\A(?:Key[A-Z]|Digit[0-9]|F(?:[1-9]|1[0-2])|Space|Enter|Tab|Backspace|Escape|Arrow(?:Left|Right|Up|Down)|Home|End|Page(?:Up|Down)|Insert|Delete|(?:Control|Shift|Alt)(?:Left|Right)|Comma|Period|Minus|Equal|Bracket(?:Left|Right)|Slash|Backslash|Backquote|Quote|Semicolon)\z)"));
    return code.size() <= 16 && keys.match(code).hasMatch();
}
void InputGuard::begin(bool grant, Sink sink) {
    close();
    m_granted = grant;
    m_sink = std::move(sink);
}
void InputGuard::release() {
    m_focused = false;
    if (m_sink) {
        for (const auto &code : std::as_const(m_keys)) m_sink({Input::KeyUp, m_x, m_y, 0, 0, code});
        for (int button : std::as_const(m_buttons)) m_sink({Input::Up, m_x, m_y, button, 0, {}});
    }
    m_keys.clear(); m_buttons.clear();
}
void InputGuard::close() {
    release();
    m_sink = {};
    m_granted = false;
    m_movement = m_ordered = 0;
    m_x = m_y = 0;
}
bool InputGuard::submit(const Input &input) {
    if (enabled() && m_sink(input)) return true;
    release();
    return false;
}
bool InputGuard::consume(const QJsonObject &data, bool movement) {
    if (!m_granted || !m_sink) return false;
    const auto t = data["t"].toString();
    if (movement != (t == "move")) return false;
    if (t == "focus" && data["active"].isBool()) {
        if (data["active"].toBool()) m_focused = true;
        else release();
        return true;
    }
    if (!enabled()) return false;
    if (t == "key") {
        const auto code = data["code"].toString();
        if (!validCode(code) || !data["down"].isBool()) return false;
        const bool down = data["down"].toBool();
        if (!down && !m_keys.contains(code)) return false;
        if (down && m_keys.size() >= 16 && !m_keys.contains(code)) return false;
        const auto held = [this](const QString &name) {
            return m_keys.contains(name + "Left") || m_keys.contains(name + "Right");
        };
        if (down && ((code == "Delete" && held("Control") && held("Alt")) ||
                     (code == "F9" && held("Control") && held("Alt") && held("Shift"))))
            return false;
        if (!submit({down ? Input::KeyDown : Input::KeyUp, m_x, m_y, 0, 0, code})) return false;
        if (down) m_keys.insert(code); else m_keys.remove(code);
        return true;
    }
    if (t == "text") {
        const auto text = data["text"].toString();
        if (text.isEmpty() || text.size() > 8 || !text.isValidUtf16() || !m_keys.isEmpty()) return false;
        for (const auto ch : text) if (ch.unicode() < 32 || ch.unicode() == 127) return false;
        return submit({Input::Text, m_x, m_y, 0, 0, text});
    }
    const auto x = data["x"].toDouble(-1), y = data["y"].toDouble(-1);
    const auto seq = data["n"].toInteger(-1);
    if (!validPoint(x, y) || seq <= 0 || seq > 9007199254740991LL) return false;
    if (movement) {
        if (seq <= qMax(m_movement, m_ordered)) return false;
        m_movement = seq; m_x = x; m_y = y;
        return submit({Input::Move, x, y, 0, 0, {}});
    }
    if (seq <= m_ordered) return false;
    if (t == "wheel") {
        const auto steps = data["steps"].toInt();
        if (steps == 0 || steps < -12 || steps > 12) return false;
        m_ordered = seq; m_x = x; m_y = y;
        return submit({Input::Wheel, x, y, 0, steps, {}});
    }
    const auto button = data["button"].toInt();
    if ((t != "up" && t != "down") || (button != 1 && button != 2 && button != 4) ||
        (t == "up") != m_buttons.contains(button)) return false;
    m_ordered = seq; m_x = x; m_y = y;
    if (!submit({t == "down" ? Input::Down : Input::Up, x, y, button, 0, {}})) return false;
    if (t == "down") m_buttons.insert(button); else m_buttons.remove(button);
    return true;
}
} // namespace PaDesk::Screen
