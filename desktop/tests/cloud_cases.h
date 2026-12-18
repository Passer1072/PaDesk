#pragma once
#include "desk.h"
#include <QSignalSpy>
#include <QSet>
#include <QtTest>

namespace PaDesk {
inline void cloudRoundTrip(Desk &sender, Desk &other, const QString &directory, const QString &chatId) {
    auto find = [](const QVariantList &rows, const QString &field, const QString &value) {
        for (const auto &item : rows) if (item.toMap()[field].toString() == value) return item.toMap();
        return QVariantMap{};
    };
    QTRY_VERIFY_WITH_TIMEOUT(sender.driveReady() && other.driveReady(), 12000);
    const QString first = directory + "/drive-only.txt";
    const QByteArray content = QByteArrayLiteral("same account private files");
    QFile file(first);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write(content), content.size());
    file.close();
    sender.uploadLibraryUrls({QUrl::fromLocalFile(first)});
    QTRY_COMPARE_WITH_TIMEOUT(find(sender.transfers(), "fileName", "drive-only.txt")["state"].toString(), QString("hosted"), 12000);
    const auto standalone = find(sender.transfers(), "fileName", "drive-only.txt")["id"].toString();
    QVERIFY(isId(standalone));
    QVERIFY(find(sender.messages(), "transferId", standalone).isEmpty());
    other.refreshDrive();
    QTRY_VERIFY_WITH_TIMEOUT(find(other.library(), "id", standalone)["canDownload"].toBool(), 12000);
    QCOMPARE(find(other.library(), "id", standalone)["scope"].toString(), QString("drive"));
    QCOMPARE(find(other.library(), "id", chatId)["scope"].toString(), QString("chat"));
    QVERIFY(find(other.messages(), "transferId", standalone).isEmpty());
    other.downloadLibrary(standalone);
    QTRY_COMPARE_WITH_TIMEOUT(find(other.transfers(), "id", standalone)["state"].toString(), QString("saved"), 12000);
    const auto local = find(other.transfers(), "id", standalone)["localPath"].toString();
    QFile saved(local);
    QVERIFY(saved.open(QIODevice::ReadOnly));
    QCOMPARE(saved.readAll(), content);
    saved.close();
    // Close and immediately reopen before the first response. Same scope,
    // different ids. Only the second preview may be shown or confirmed.
    sender.refreshDrive();
    QTRY_VERIFY_WITH_TIMEOUT(!sender.loadingLibrary(), 6000);
    QSignalSpy previews(&sender, &Desk::cleanupReady);
    sender.deleteHostedBatch({standalone, chatId});
    QVERIFY(sender.cleanupBusy());
    sender.closeDrive();
    QVERIFY(!sender.cleanupBusy());
    sender.refreshDrive();
    sender.deleteHostedBatch({standalone});
    QTRY_COMPARE_WITH_TIMEOUT(previews.size(), 1, 6000);
    QCOMPARE(previews.last().first().toInt(), 1);
    QTRY_VERIFY_WITH_TIMEOUT(!sender.loadingLibrary(), 6000);
    sender.closeDrive();
    QVERIFY(!sender.cleanupBusy());
    sender.confirmCleanup();
    QVERIFY(!sender.cleanupBusy());
    previews.clear();
    sender.deleteHostedBatch({standalone, chatId});
    QTRY_COMPARE_WITH_TIMEOUT(previews.size(), 1, 6000);
    QCOMPARE(previews.first().first().toInt(), 2);
    QVERIFY(sender.cleanupBusy());
    sender.cancelCleanup();
    QVERIFY(!sender.cleanupBusy());
    QCOMPARE(find(sender.transfers(), "id", standalone)["state"].toString(), QString("hosted"));
    sender.previewCleanup("drive");
    QTRY_COMPARE_WITH_TIMEOUT(previews.size(), 2, 6000);
    QCOMPARE(previews.last().first().toInt(), 1);
    const auto second = directory + "/standalone-new.txt";
    QVERIFY(QFile::copy(first, second));
    sender.uploadLibraryUrls({QUrl::fromLocalFile(second)});
    QTRY_COMPARE_WITH_TIMEOUT(find(sender.transfers(), "fileName", "standalone-new.txt")["state"].toString(), QString("hosted"), 12000);
    sender.confirmCleanup();
    QTRY_VERIFY_WITH_TIMEOUT(!sender.cleanupBusy(), 6000);
    QVERIFY(!sender.errorText().isEmpty()); // stale selection must never delete a new upload
    sender.clearError();
    sender.refreshDrive();
    QTRY_VERIFY_WITH_TIMEOUT(!sender.loadingLibrary(), 6000);
    sender.previewCleanup("drive");
    QTRY_COMPARE_WITH_TIMEOUT(previews.size(), 3, 6000);
    QCOMPARE(previews.last().first().toInt(), 2);
    sender.confirmCleanup();
    sender.closeDrive();
    QVERIFY(sender.cleanupBusy());
    QTRY_COMPARE_WITH_TIMEOUT(find(sender.transfers(), "id", standalone)["state"].toString(), QString("deleted"), 6000);
    QCOMPARE(find(sender.transfers(), "id", chatId)["state"].toString(), QString("hosted"));
    QVERIFY(QFileInfo::exists(first));
    QVERIFY(QFileInfo::exists(local));
    other.refreshDrive();
    QTRY_VERIFY_WITH_TIMEOUT(find(other.library(), "id", standalone).isEmpty(), 10000);
    other.closeDrive();
}
inline void historyWindow(Desk &sender, Desk &receiver, const QString &origin, const QString &password) {
    const auto receiverId = receiver.deviceId();
    receiver.logout();
    sender.selectDevice(receiverId);
    const QString seed = QStringLiteral("pagination-marker-");
    for (int index = 0; index < 46; ++index) {
        const auto body = seed + QString::number(index);
        QVERIFY(sender.sendText(body));
        auto sent = [&] {
            for (const auto &v : sender.messages()) {
                const auto row = v.toMap();
                if (row["text"] == body) return row["state"] == "sent";
            }
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(sent(), 5000);
    }
    receiver.login(origin, "owner_demo", password, "trusted-b");
    QTRY_VERIFY_WITH_TIMEOUT(receiver.authenticated(), 10000);
    QTRY_COMPARE_WITH_TIMEOUT(receiver.messages().size(), 40, 10000);
    QVERIFY(receiver.hasMoreMessages());
    const auto anchor = receiver.messages().first().toMap()["id"].toString();
    receiver.searchMessages(seed + "0");
    QVERIFY(receiver.messages().isEmpty());
    receiver.loadOlderMessages();
    QTRY_COMPARE_WITH_TIMEOUT(receiver.messages().size(), 1, 10000);
    QCOMPARE(receiver.messages().first().toMap()["text"].toString(), seed + "0");
    receiver.searchMessages("");
    QVERIFY(receiver.messages().size() >= 46 && receiver.messages().size() <= 80);
    QVERIFY(!receiver.hasMoreMessages());
    QSet<QString> unique;
    qint64 last = 0;
    for (const auto &v : receiver.messages()) {
        const auto row = v.toMap();
        const auto id = row["id"].toString();
        QVERIFY(!unique.contains(id));
        unique.insert(id);
        const auto seq = row["seq"].toLongLong();
        QVERIFY(seq > last);
        last = seq;
    }
    QVERIFY(unique.contains(anchor));
}
} // namespace PaDesk

