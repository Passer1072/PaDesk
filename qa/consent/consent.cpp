// Tests the approval dialog with a synthetic, in-memory bridge. No backend is linked.
#include <QDir>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

static QString output;
static QRectF box(QQuickItem *p) { return p->mapRectToScene(QRectF(0,0,p->width(),p->height())); }
class DialogTest final : public QObject {
    Q_OBJECT
private slots:
    void liveZoomAndDeny() {
        QStringList warnings;
        QQmlApplicationEngine qml;
        connect(&qml,&QQmlEngine::warnings,this,[&](const QList<QQmlError> &items){
            for (const auto &e : items) warnings << e.toString();
        });
        qml.load(QUrl("qrc:/qml/ConsentHarness.qml"));
        QVERIFY2(qml.rootObjects().size()==1,qPrintable(warnings.join('\n')));
        auto *w = qobject_cast<QQuickWindow*>(qml.rootObjects().first());
        QVERIFY(w);
        w->requestActivate();
        QTRY_VERIFY(w->isActive());
        auto *request = w->findChild<QObject*>("remoteConsent");
        QVERIFY(request);
        auto *content = request->property("contentItem").value<QQuickItem*>();
        auto *reject = request->findChild<QQuickItem*>("remoteReject");
        auto *view = request->findChild<QQuickItem*>("remoteAllowView");
        auto *control = request->findChild<QQuickItem*>("remoteAllowControl");
        QVERIFY(content && reject && view && control);
        QVERIFY(QMetaObject::invokeMethod(w,"showRequest"));
        QTRY_VERIFY(reject->hasActiveFocus());
        struct Frame { int width, height; qreal zoom; };
        const Frame frames[] = {{540,441,1},{540,441,1.5},{360,294,1},{360,294,.9},{540,441,1.5}};
        int n=0;
        for (const auto &f : frames) {
            w->resize(f.width,f.height);
            QVERIFY(w->setProperty("zoomFactor",f.zoom));
            QTest::qWait(55);
            const auto image=w->grabWindow();
            QVERIFY(image.save(output + "/request-" + QString::number(n++) + ".png"));
            const auto sheet=box(content);
            const QPointF target(f.width/2.,f.height/2.);
            QVERIFY(qAbs(sheet.center().x()-target.x())<=1 && qAbs(sheet.center().y()-target.y())<=1);
            QVERIFY(QRectF(0,0,f.width,f.height).contains(sheet));
            for (auto *button : {reject,view,control}) {
                QVERIFY(button->isVisible() && button->isEnabled());
                QVERIFY(sheet.contains(box(button)));
            }
            QVERIFY(box(reject).right() < box(view).left() && box(view).right() < box(control).left());
        }
        // Any change in identity invalidates the pending request.
        QVERIFY(w->setProperty("keyId","QA-key-changed"));
        QTRY_VERIFY(!view->isEnabled() && !control->isEnabled());
        QTest::keyClick(w,Qt::Key_Escape);
        QTRY_COMPARE(w->property("denials").toInt(),1);
        QVERIFY(w->setProperty("asksControl",false));
        QVERIFY(QMetaObject::invokeMethod(w,"showRequest"));
        QTRY_VERIFY(reject->hasActiveFocus());
        QTest::qWait(45);
        QVERIFY(!control->isVisible() && view->isEnabled());
        QVERIFY(qAbs(box(content).center().x()-w->width()*.5)<1.);
        QTest::mouseClick(w,Qt::LeftButton,Qt::NoModifier,box(reject).center().toPoint());
        QTRY_COMPARE(w->property("denials").toInt(),2);
        QCOMPARE(w->property("grants").toInt(),0);
        QVERIFY2(warnings.empty(),qPrintable(warnings.join('\n')));
    }
};
int main(int argc,char **argv) {
    qputenv("QT_QPA_PLATFORM","offscreen");
    qputenv("QSG_RENDER_LOOP","basic");
    qputenv("QT_QUICK_BACKEND","software");
    qputenv("QML_DISABLE_DISK_CACHE","1");
    qputenv("QT_QUICK_CONTROLS_STYLE","Basic");
#ifdef Q_OS_WIN
    qputenv("QT_QPA_FONTDIR",".");
#endif
    QGuiApplication app(argc,argv);
    app.setOrganizationName("PaDeskTests");
    app.setApplicationName("ConsentDialogOnly");
    app.setQuitOnLastWindowClosed(false);
#ifdef Q_OS_WIN
    const auto fonts=qEnvironmentVariable("WINDIR") + "/Fonts/";
    for (const auto *name : {"msyh.ttc","msyhbd.ttc","consola.ttf"})
        QFontDatabase::addApplicationFont(fonts + name);
    app.setFont(QFont("Microsoft YaHei UI"));
#endif
    output=QCoreApplication::applicationDirPath() + "/evidence-" +
           QString::number(qApp->primaryScreen()->devicePixelRatio(),'f',2);
    if (!QDir().mkpath(output)) return 2;
    QTemporaryDir state(output + "/profile-XXXXXX");
    if (!state.isValid()) return 3;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,state.path());
    DialogTest test;
    return QTest::qExec(&test,argc,argv);
}
#include "consent.moc"
