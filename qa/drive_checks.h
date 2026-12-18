// This module uses the same Qt window and loopback service as the chat tests.
namespace drive {
constexpr qint64 sampleSize = 8192;
QString fixtureName(int n) {
    return QStringLiteral("资料-%1-项目图片与计划-").arg(n, 3, 10, QChar('0')) +
           QString(22, QChar(0x56fe)) + QStringLiteral("-保留原件+%1.txt").arg(n);
}
QList<QUrl> makeFiles(LocalCore &core, int first, int count, int bytes = sampleSize) {
    QList<QUrl> urls;
    for (int i = first; i < first + count; ++i) {
        const auto file = core.dir.filePath(fixtureName(i));
        writeFile(file, QByteArray(bytes, char('A' + i % 26)));
        urls << QUrl::fromLocalFile(file);
    }
    return urls;
}
void open(Client &a) {
    a.click("openDrive");
    await([&]{ return a.find("driveList") && a.desk.driveReady() && !a.desk.loadingLibrary(); }, "drive open");
    QTest::qWait(70);
}
void close(Client &a) {
    a.esc();
    await([&]{ return !a.find("driveList") && a.desk.library().empty(); }, "drive released");
}
// The 0.2.8 cloud reserves part of every account for encrypted messages.
// Exercise the real controls before the historical exact-file-cap tests.
void allSpaceForFiles(Client &a) {
    check(a.desk.historySync() && a.desk.usedBytes()==0 && a.desk.reservedBytes()==0,
          "expected empty history-enabled drive");
    const auto cap=qMin<qint64>(a.desk.quotaBytes()/3,500000000);
    check(a.desk.storage().value("chat_quota_bytes").toLongLong()==cap &&
          a.desk.availableBytes()==a.desk.quotaBytes()-cap,"initial account reservation");
    a.tapToShow("openStorage","chatLimit");
    a.edit("chatLimit","0");
    a.tapToShow("applyChatLimit","confirmAccept");
    check(a.text("confirmAccept")=="确认调整","unexpected history adjustment prompt");
    a.click("confirmAccept");
    await([&]{return a.desk.storage().value("chat_custom").toBool() &&
                     a.desk.storage().value("chat_quota_bytes").toLongLong()==0 &&
                     a.desk.availableBytes()==a.desk.quotaBytes() && !a.desk.storageBusy();},"reserve released for files");
    a.esc();
    await([&]{return !a.find("chatLimit") && a.inView("driveList") && !a.desk.loadingLibrary();},"back to drive");
}
void submit(Client &a, const QList<QUrl> &items) {
    check(a.drop(items, "driveDropArea"), "file drop on drive");
    check(a.text("confirmAccept") == "上传", "drive upload confirmation");
    a.click("confirmAccept");
}
void hosted(Client &a, int count) {
    await([&]{
        const auto rows = a.desk.library();
        check(a.desk.errorText().isEmpty(), "upload rejected: " + a.desk.errorText());
        return !a.desk.loadingLibrary() && rows.size() == count &&
               std::all_of(rows.begin(), rows.end(), [](const QVariant &v){
                   auto m = v.toMap();
                   return m["state"] == "committed" && !m["fileName"].toString().isEmpty();
               });
    }, "drive data and names available", 45000);
    QTest::qWait(100);
}
void decimalBalance(Client &a, const QString &used, const QString &available) {
    check(a.desk.quotaBytes()==65536 && a.desk.quotaText()=="65.5 KB" &&
          a.desk.usedText()==used && a.desk.availableText()==available,
          "exact drive bytes must use decimal display units");
    for (const auto &label : {QString("已用 ")+used+" / 65.5 KB",QString("可用 ")+available}) {
        const auto item=a.find(label,"text");
        check(item && !item->property("truncated").toBool() &&
              visiblePart(item).adjusted(-1,-1,1,1).contains(scene(item)),
              "missing or clipped decimal drive label: "+label);
    }
}
void selectionGuard(Client &a, int count) {
    const auto selected = QString("已选 %1 项").arg(count);
    const auto bytes = a.desk.usedBytes();
    check(!a.desk.cleanupBusy() && !a.find("launchSsh") && a.find(selected,"text"),
          "selection guard requires an isolated active drive selection");
    // Check both the enabled state and actual coordinate hit-testing. A spy on
    // libraryChanged sees a request even if an empty preview is auto-dismissed.
    bool requested = false;
    QObject watch;
    QObject::connect(&a.desk,&Desk::libraryChanged,&watch,[&]{
        if (a.desk.cleanupBusy()) requested=true;
    });
    QSignalSpy previews(&a.desk,&Desk::cleanupReady);
    for (const auto *name : {"quickCleanup","cleanupOptions"}) {
        a.focus();
        a.fits(name);
        auto *item = a.item(name);
        check(!item->isEnabled(),QString("scope action enabled while selecting: ")+name);
        operations << a.label+"/disabled-tap/"+name;
        QTest::mouseClick(a.w, Qt::LeftButton, Qt::NoModifier, scene(item).center().toPoint());
        QTest::qWait(32);
        check(!requested && previews.isEmpty() && !a.desk.cleanupBusy() && !a.find("cleanupDrive") &&
              !a.find("confirmAccept") && a.find(selected,"text") && a.item("deleteSelectedCloud")->isEnabled() &&
              a.desk.usedBytes()==bytes,QString("disabled scope action affected a selection: ")+name);
    }
}
void scopeRestored(Client &a) {
    check(!a.find("deleteSelectedCloud") && a.item("quickCleanup")->isEnabled() &&
          a.item("cleanupOptions")->isEnabled(),"scope actions unavailable after clearing a selection");
    a.click("cleanupOptions");
    await([&]{return a.inView("cleanupDrive");},"range menu after clearing selection");
    a.esc();
    check(!a.find("cleanupDrive") && a.inView("quickCleanup") && !a.desk.cleanupBusy(),
          "menu cancel should return to the drive");
}
QStringList visibleRows(Client &a, const QString &test, bool marking = false) {
    // Let ListView finish laying out reused delegates. Check the exact frame
    // stored as evidence, never a second grab during a subsequent update.
    a.nextFrame("drive-" + test);
    const auto img = a.shot("drive-" + test);
    const auto list = a.item("driveList");
    const auto box = scene(list);
    a.fits("driveList");
    if (a.desk.historySync()) {
        for (auto name : {"historyUsage","historyUsageHelp","openStorage"}) a.fits(name);
        check(a.text("historyUsage")=="聊天记录 "+a.desk.historyText() &&
              !a.item("historyUsage")->property("truncated").toBool(), "missing chat usage or truncated label");
    }
    for (auto name : {"quickCleanup", "quickCleanupHelp", "cleanupOptions", "driveFilter_0",
                      "driveFilter_1", "driveFilter_2", "driveFilter_3", "selectLoaded"}) a.fits(name);
    if (!marking || a.find("findLibraryFile")) {
        for (auto name : {"findLibraryFile", "uploadDrive", "uploadDriveFolder", "refreshDrive"}) a.fits(name);
        if (a.item("uploadDrive")->isEnabled()) {
            a.checkIcon("uploadDrive", img);
            a.checkIcon("uploadDriveFolder", img);
        }
        a.checkIcon("refreshDrive", img);
    }
    if (marking) {
        a.fits("deleteSelectedCloud");
        a.checkIcon("deleteSelectedCloud", img);
        if (a.find("sendSelectedCloud")) a.fits("sendSelectedCloud");
    }
    QList<QPair<qreal, QString>> rows;
    for (auto &entry : a.desk.library()) {
        auto id = entry.toMap().value("id").toString();
        auto card = a.find("driveRow_" + id);
        if (!card || visiblePart(card).height() <= 0.5) continue;
        const auto rowRect = scene(card);
        check(box.adjusted(-.5,-.5,.5,.5).contains(rowRect),
            QString("%1 clipped row y=%2 h=%3, viewport y=%4 h=%5, scroll=%6").arg(test).arg(rowRect.y())
                .arg(rowRect.height()).arg(box.y()).arg(box.height()).arg(list->property("contentY").toDouble()));
        for (const auto &button : {"driveDownload_" + id, "driveDelete_" + id}) {
            if (!a.find(button) && button.startsWith("driveDownload_")) continue;
            a.fits(button);
            check(rowRect.adjusted(-.5,-.5,.5,.5).contains(scene(a.item(button))), test + " button beyond row");
            a.checkIcon(button, img);
        }
        rows.append({rowRect.y(), id});
    }
    std::sort(rows.begin(), rows.end());
    QStringList ids;
    for (const auto &row : rows) ids << row.second;
    check(!ids.empty(), test + " no complete visible row");
    return ids;
}
void preview(Client &a, int count, const QString &shot = {}) {
    // The server response is asynchronous. A Popup can be visible a frame
    // before the RowLayout has positioned the actionable controls.
    await([&]{ return a.desk.cleanupBusy() && a.inView("confirmAccept") && a.inView("confirmCancel"); },
          "server-side cleanup preview and visible actions");
    auto *sheet = a.w->findChild<QObject *>("cleanupConfirmation");
    check(sheet && sheet->property("bodyText").toString().contains("\n" + QString::number(count) + " 项 · "),
          "cleanup preview item count");
    if (a.find("driveList")) {
        for (auto *name : {"driveFilter_0","driveFilter_1","driveFilter_2","driveFilter_3",
                           "quickCleanup","cleanupOptions","selectLoaded"})
            check(!a.item(name)->isEnabled(),QString("drive control still active during preview: ")+name);
    }
    if (!shot.isEmpty()) a.shot(shot);
    a.fits("confirmCancel");
    a.fits("confirmAccept");
}
void cancel(Client &a) {
    a.click("confirmCancel");
    await([&]{ return !a.find("confirmAccept") && !a.desk.cleanupBusy(); }, "cleanup cancellation");
}
void commit(Client &a) {
    a.click("confirmAccept");
    await([&]{ return !a.desk.cleanupBusy() && !a.desk.loadingLibrary(); }, "cleanup completion");
}
} // namespace drive
