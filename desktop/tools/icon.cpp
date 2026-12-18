// Build-time conversion of the project's scalable logo to a multi-size shell icon.
#include <QBuffer>
#include <QCoreApplication>
#include <QDataStream>
#include <QImage>
#include <QPainter>
#include <QSaveFile>
#include <QSvgRenderer>
#include <array>

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const auto args = app.arguments();
    if (args.size() != 3) return 1;
    QSvgRenderer logo(args[1]);
    if (!logo.isValid()) return 2;
    constexpr std::array sizes{16, 24, 32, 48, 64, 128, 256};
    std::array<QByteArray, sizes.size()> png;
    QSaveFile dest(args[2]);
    if (!dest.open(QIODevice::WriteOnly)) return 3;
    QDataStream out(&dest);
    out.setByteOrder(QDataStream::LittleEndian);
    out << quint16(0) << quint16(1) << quint16(sizes.size());
    quint32 offset = quint32(6 + 16 * sizes.size());
    for (size_t i = 0; i < sizes.size(); ++i) {
        QImage image(sizes[i], sizes[i], QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        logo.render(&painter);
        painter.end();
        QBuffer buffer(&png[i]);
        if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG")) return 4;
        const auto span = quint8(sizes[i] & 255);
        out << span << span << quint8(0) << quint8(0) << quint16(1) << quint16(32)
            << quint32(png[i].size()) << offset;
        offset += quint32(png[i].size());
    }
    for (const auto &bytes : png)
        if (dest.write(bytes) != bytes.size()) return 5;
    return out.status() == QDataStream::Ok && dest.commit() ? 0 : 6;
}
