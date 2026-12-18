#include "desk.h"
#include <QApplication>
#include <QDir>
#include <QIcon>
#include <QImageReader>
#include <QMediaFormat>
#include <QVideoFrame>
#include <QVideoSink>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QSettings>
#include <QSslSocket>
#include <QTemporaryDir>
#include <QThreadPool>
#include <cstring>

#ifndef PADESK_VERSION
#define PADESK_VERSION "0.2.9"
#endif

int main(int argc, char **argv) {
    const bool check = argc == 2 && std::strcmp(argv[1], "--self-check") == 0;
    if (check) {
        qputenv("QT_QPA_PLATFORM", "offscreen");
        qputenv("QT_QUICK_BACKEND", "software");
    }
    QApplication app(argc, argv);
    QApplication::setOrganizationName("PaDesk");
    QApplication::setApplicationName(check ? "PaDeskSelfCheck" : "PaDesk");
    QApplication::setApplicationVersion(PADESK_VERSION);
    QApplication::setWindowIcon(QIcon(":/assets/padesk.svg"));
    QQuickStyle::setStyle("Basic");
    if (!PaDesk::initCrypto()) return 2;
    QThreadPool::globalInstance()->setMaxThreadCount(qBound(2, QThread::idealThreadCount(), 6));
    std::unique_ptr<QTemporaryDir> temporary;
    if (check) {
        temporary = std::make_unique<QTemporaryDir>(QDir::current().filePath("verify-XXXXXX"));
        if (!temporary->isValid()) return 4;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temporary->path());
        if (!QSslSocket::supportsSsl()) return 5;
        if (!QSqlDatabase::isDriverAvailable("QSQLITE")) return 6;
        const auto formats = QImageReader::supportedImageFormats();
        if (!formats.contains("svg") || !formats.contains("jpeg") ||
            QApplication::windowIcon().pixmap(32, 32).isNull()) return 7;
        if (QMediaFormat().supportedAudioCodecs(QMediaFormat::Decode).isEmpty()) return 8;
        QVideoFrame sample(QVideoFrameFormat(QSize(64, 36), QVideoFrameFormat::Format_NV12));
        if (!sample.isValid() || !sample.map(QVideoFrame::WriteOnly)) return 9;
        for (int plane = 0; plane < sample.planeCount(); ++plane)
            std::memset(sample.bits(plane), plane ? 128 : 16, size_t(sample.mappedBytes(plane)));
        sample.unmap();
        QVideoSink sink;
        sink.setVideoFrame(sample);
        if (sink.videoFrame().size() != QSize(64, 36)) return 9;
    }
    PaDesk::Desk desk(check ? temporary->path() : QString{});
    bool qmlError = false;
    QQmlApplicationEngine engine;
    if (check) QObject::connect(&engine, &QQmlEngine::warnings, &engine, [&](const QList<QQmlError> &errors) {
        if (!errors.isEmpty()) qmlError = true;
    });
    engine.addImageProvider("padesk-remote", desk.remote()->createProvider());
    engine.rootContext()->setContextProperty("desk", &desk);
    engine.load(QUrl("qrc:/qml/Main.qml"));
    if (engine.rootObjects().isEmpty()) return 3;
    if (check) QTimer::singleShot(250, &app, &QCoreApplication::quit);
    const auto result = app.exec();
    return check && qmlError ? 10 : result;
}



