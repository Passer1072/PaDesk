#include "startup.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

class StartupTests : public QObject {
    Q_OBJECT
private slots:
    void signInShortcut() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString sandbox = root.filePath(QStringLiteral("测试 用户"));
        const auto path = QDir(sandbox).filePath("startup/PaDesk.lnk");
        QString error;
        QVERIFY(!PaDesk::Startup::enabled(sandbox));
        QVERIFY(!QFile::exists(path));
        QVERIFY2(PaDesk::Startup::setEnabled(true, sandbox, &error), qPrintable(error));
        QVERIFY(error.isEmpty());
        QVERIFY(PaDesk::Startup::enabled(sandbox));
        QVERIFY(QFile::exists(path));
        QCOMPARE(QDir::cleanPath(QFileInfo(path).symLinkTarget()),
                 QDir::cleanPath(QCoreApplication::applicationFilePath()));
        QVERIFY(PaDesk::Startup::setEnabled(true, sandbox, &error));
        QVERIFY(PaDesk::Startup::setEnabled(false, sandbox, &error));
        QVERIFY(!PaDesk::Startup::enabled(sandbox));
        QVERIFY(!QFile::exists(path));
        QVERIFY(PaDesk::Startup::setEnabled(false, sandbox, &error));
        QVERIFY(QFile::exists(QCoreApplication::applicationFilePath()));
    }
    void unrelatedShortcutIsPreserved() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        QVERIFY(QDir(root.path()).mkdir("startup"));
        QFile file(root.filePath("startup/PaDesk.lnk"));
        QVERIFY(file.open(QIODevice::NewOnly | QIODevice::WriteOnly));
        QCOMPARE(file.write("existing"), 8);
        file.close();
        QString error;
        QVERIFY(!PaDesk::Startup::setEnabled(true, root.path(), &error));
        QVERIFY(!error.isEmpty());
        QVERIFY(!PaDesk::Startup::setEnabled(false, root.path(), &error));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("existing"));
    }
};

QTEST_GUILESS_MAIN(StartupTests)
#include "test_startup.moc"
