// 0.2.8. These run only inside the disposable offscreen process in ui.cpp.
namespace release {
void verifyStaging(Client &a, const QString &name, const QString &text) {
    const auto q=a.desk.attachmentDrafts();
    check(!q.empty() && !a.desk.stagingAttachments() && a.text("messageEditor")==text,"incomplete local draft");
    for (const auto *button : {"draftAttachments","sendMessage","messageHistory","deviceSwitcher","deviceDetails"})
        a.fits(button);
    check(a.item("sendMessage")->isEnabled(),"send unavailable with complete draft");
    const auto box=scene(a.item("draftAttachments"));
    const auto editor=visiblePart(a.item("messageEditor"));
    const auto history=scene(a.item("messageHistory"));
    if (!name.isEmpty()) a.shot(name);
    // The scene bounds of TextArea.flickable are the line itself, excluding
    // padding. Check the actual content height rather than a fixed hit area.
    const auto content=a.item("messageEditor")->property("contentHeight").toDouble();
    check(content>0 && editor.height()+1>=content && box.bottom()<=editor.top()+1 &&
          box.top()>=history.bottom()-1,QString("attachment tray y %1..%2, editor y %3..%4, history ends %5 at %6x%7")
          .arg(box.top()).arg(box.bottom()).arg(editor.top()).arg(editor.bottom()).arg(history.bottom())
          .arg(a.w->width()).arg(a.w->height()));
    int accessible=0;
    for (auto &v:q) {
        const auto m=v.toMap();
        const auto id=m["id"].toString(), card="draftAttachment_"+id, remove="removeAttachment_"+id;
        if (!a.inView(card)) continue;
        ++accessible;
        a.fits(remove);
        auto *it=a.item(card);
        auto *file=locate(it,m["fileName"].toString(),"text"), *size=locate(it,m["sizeText"].toString(),"text");
        check(file && size && !size->property("truncated").toBool() && scene(file).width()>=42 &&
              scene(file).right()<=scene(a.item(remove)).left()+1 &&
              scene(size).right()<=scene(a.item(remove)).left()+1,"staged file label, size or close button overlap");
        panels::fits(file,"attachment name");
        panels::fits(size,"attachment size");
    }
    if (!accessible) {
        auto *tray=a.item("draftAttachments");
        qInfo()<<"draft tray"<<name<<box<<"content width"<<tray->property("contentWidth")
               <<"origin X"<<tray->property("originX")<<"current X"<<tray->property("contentX");
        for (const auto &v:q) {
            auto *card=a.find("draftAttachment_"+v.toMap()["id"].toString());
            qInfo()<<"card"<<(card ? scene(card) : QRectF{});
        }
        check(false,"no fully accessible draft on "+name);
    }
    check(a.desk.transfers().empty() && !a.desk.reservedBytes() && a.desk.messages().empty(),
          "draft started a transfer or reserved quota before Send");
}
void physicalScreens() {
    LocalCore core; core.start();
    Client a(core.dir.path(),"owner",core.origin), b(core.dir.path(),"phone",core.origin);
    pair(core,a,b,QStringLiteral("家中工作站"));
    const auto draft=QStringLiteral("整理好了，稍后一起发给你。");
    a.edit("messageEditor",draft);
    const auto urls=drive::makeFiles(core,4,1);
    check(a.drop(urls),"single file draft");
    a.staged(1);
    await([&]{return !a.find("deskNotice");},"approval notice dismissed",4000);
    // Large displays use physical sizes. Qt rounds each logical dimension to
    // a whole DIP before applying fractional display scaling. Never resize a PNG.
    const auto dpr=a.w->devicePixelRatio();
    const auto scale=qEnvironmentVariable("QT_SCALE_FACTOR","1").toDouble();
    check(qAbs(dpr-scale)<0.001,"requested DPR did not reach the Qt window");
    for (const auto pixels : {QSize(1920,1080),QSize(2560,1440),QSize(3840,2160)}) {
        a.size(qRound(pixels.width()/dpr),qRound(pixels.height()/dpr));
        const auto name=QString("monitor-%1x%2").arg(pixels.width()).arg(pixels.height());
        a.nextFrame(name);
        verifyStaging(a,{},draft);
        for (auto action:{"openAccount","openDrive","transferCenter","searchMessages","conversationFiles"})
            a.fits(action);
        const auto frame=a.shot(name);
        check(qAbs(frame.width()-pixels.width())<=1 && qAbs(frame.height()-pixels.height())<=1,
               "wrong physical pixels for "+name);
        qInfo().nospace()<<"frame "<<name<<" DPR "<<dpr<<" logical "<<a.w->size()<<" captured "<<frame.size();
        a.click("searchMessages");
        a.fits("messageQuery");
        a.esc();
        check(a.item("messageEditor")->hasActiveFocus() && a.text("messageEditor")==draft,"search interrupted draft");
    }
    for (const auto s : {QSize(360,294),QSize(360,480),QSize(375,667),QSize(390,844),QSize(430,932),QSize(844,390)}) {
        a.size(s.width(),s.height());
        a.nextFrame("compact staging");
        verifyStaging(a,QString("draft-%1x%2").arg(s.width()).arg(s.height()),draft);
    }
    check(b.desk.messages().isEmpty() && b.desk.attachmentDrafts().isEmpty(),"unsubmitted draft left the device");
}
void attachmentQueue() {
    check(qApp->platformName()=="offscreen","clipboard simulations require Qt's isolated offscreen platform");
    LocalCore core; core.start();
    Client a(core.dir.path(),"owner",core.origin), b(core.dir.path(),"phone",core.origin);
    pair(core,a,b);
    const auto target=b.desk.deviceId();
    const auto files=drive::makeFiles(core,13,2);
    auto *clipboard=qApp->clipboard();
    check(clipboard,"offscreen clipboard unavailable");
    const auto restore=qScopeGuard([&]{clipboard->clear();});
    auto paste=[&] { a.click("messageEditor"); a.key(Qt::Key_V,Qt::ControlModifier); };
    const auto note=QStringLiteral("资料整理完了，麻烦核对一下。");
    clipboard->setText(note);
    paste();
    check(a.text("messageEditor")==note && a.desk.attachmentDrafts().empty(),"plain paste intercepted");
    QImage bitmap(96,64,QImage::Format_ARGB32);
    bitmap.fill(QColor("#3779D8"));
    clipboard->setImage(bitmap);
    paste();
    const auto image=a.staged(1).first().toMap();
    check(image["type"]=="image" && image["size"].toLongLong()>0 &&
          image["thumbnailUrl"].toString().startsWith("data:image/"),"pasted image preview missing");
    auto *mime=new QMimeData;
    mime->setUrls(files);
    mime->setImageData(bitmap);
    clipboard->setMimeData(mime);
    paste();
    const auto queue=a.staged(3);
    check(queue.first().toMap()==image && queue[1].toMap()["fileName"]==drive::fixtureName(13) &&
          queue[2].toMap()["fileName"]==drive::fixtureName(14),"mixed paste lost file order or chose rendered preview");
    check(a.drop(files),"duplicate file drop");
    check(a.staged(3)==queue,"same local file duplicated in tray");
    await([&]{return !a.find("deskNotice");},"approval notice dismissed",4000);
    verifyStaging(a,"draft-mixed",note);
    a.size(360,294);
    a.nextFrame("staging after resize");
    a.shot("draft-shrunk");
    a.wheel("draftAttachments",-6);
    verifyStaging(a,"draft-end",note);
    const auto last=queue.last().toMap()["id"].toString();
    a.removeStaged(last);
    check(a.desk.attachmentDrafts()==queue.mid(0,2) && a.text("messageEditor")==note,"individual removal changed other items");
    a.wheel("draftAttachments",6);
    a.fits("removeAttachment_"+image["id"].toString());
    verifyStaging(a,"draft-start",note);
    a.signout();
    check(a.desk.attachmentDrafts().empty() && !a.find("draftAttachments"),"signed out exposed attachment");
    a.submit(core,"qaowner","Master");
    await([&]{return a.desk.driveReady() && a.desk.selectedDeviceId()==target && a.find("messageEditor");},"restored account");
    check(a.staged(2)==queue.mid(0,2),"relogin changed encrypted local drafts");
    verifyStaging(a,"draft-restored",note);
    a.click("sendMessage");
    a.staged(0);
    await([&]{
        if (a.desk.transfers().size()!=2 || b.desk.messages().size()!=3 || a.desk.messages().size()!=3) return false;
        for (const auto &v:a.desk.transfers()) {
            const auto m=v.toMap();
            const auto state=a.desk.transferOffers() ? "waiting" : "hosted";
            if (m["state"]!=state || m["deviceId"]!=target) return false;
        }
        return !b.message(note).empty() && !row(b.desk.messages(),"type","image").empty() &&
               !row(b.desk.messages(),"fileName",drive::fixtureName(13)).empty();
    },"one explicit send delivers only remaining files and text",30000);
    check(a.text("messageEditor").isEmpty() && !a.item("sendMessage")->isEnabled() &&
          row(b.desk.messages(),"fileName",drive::fixtureName(14)).empty(),"removed file sent or composer not reset");
    if (a.desk.transferOffers()) {
        check(b.desk.transfers().isEmpty() && a.desk.reservedBytes()==0, "invitation downloaded without receiving");
        for (const auto &v:b.desk.messages()) {
            const auto item=v.toMap();
            if (!item["transferId"].toString().isEmpty())
                check(item["offerStage"]=="waiting" && item["localPath"].toString().isEmpty(),
                      "mixed paste sent bytes before consent");
        }
    }
    b.shot("draft-received");
    auto original=files.last().toLocalFile();
    check(a.drop({files.last()}),"stale local attachment stage");
    const auto stale=a.staged(1).first().toMap();
    QFile mutation(original);
    check(mutation.open(QIODevice::Append) && mutation.write("x",1)==1,"mutate synthetic draft source");
    mutation.close();
    a.edit("messageEditor","文件已经更新");
    a.click("sendMessage");
    check(a.staged(1).first().toMap()==stale && a.text("messageEditor")=="文件已经更新" &&
          a.desk.transfers().size()==2 && !a.desk.errorText().isEmpty(),"changed source sent silently or draft discarded");
    a.shot("draft-source-changed");
}
QString prompt(Client &a) {
    await([&]{return a.find("confirmAccept") && a.find("confirmCancel");},"confirmation");
    a.nextFrame("confirmation");
    a.fits("confirmAccept");
    a.fits("confirmCancel");
    for (auto *dialog:a.w->findChildren<QObject*>("confirmation"))
        if (dialog->property("visible").toBool()) return dialog->property("bodyText").toString();
    check(false,"no visible confirmation");
    return {};
}
void tabTo(Client &a,const QString &name,int steps=34) {
    a.focus();
    check(a.item(name)->isEnabled(),"cannot tab to disabled "+name);
    for (int i=0;i<steps && !a.item(name)->hasActiveFocus();++i) a.key(Qt::Key_Tab);
    check(a.item(name)->hasActiveFocus(),"keyboard could not reach "+name);
    a.nextFrame("tab to "+name);
    if (!a.inView(name)) {
        auto *it=a.item(name);
        qInfo()<<"tab viewport"<<name<<scene(it)<<"visible"<<visiblePart(it);
        if (name=="logoutDevice" || name=="removeDevice") a.shot("narrow-device-"+name);
    }
    a.fits(name);
}
void cloudAndLocal() {
    LocalCore core; core.start(12000000);
    Client a(core.dir.path(),"owner",core.origin), b(core.dir.path(),"phone",core.origin);
    pair(core,a,b,"随身设备");
    await([&]{return a.desk.driveReady() && b.desk.driveReady() && a.desk.historySync() && b.desk.historySync();},
          "both history identities unlocked");
    const auto words=QStringLiteral("北窗的照片已经发到相册了。");
    const auto draft=QStringLiteral("下次导出前再核对一遍。");
    a.send(words);
    await([&]{return a.message(words)["archived"].toBool() && !b.message(words).isEmpty() &&
                    a.desk.historyBytes()>0 && a.desk.usedBytes()==a.desk.historyBytes();},"saved chat and its usage");
    const auto id=a.message(words)["id"].toString();
    auto status=[&](const QString &value){
        auto *card=a.find("message_"+id);
        auto *label=locate(card,value,"text");
        return label && visiblePart(label).adjusted(-1,-1,1,1).contains(scene(label));
    };
    a.size(360,480);
    await([&]{return status("云端已同步") && status("已发送");},"separate sent and cloud indicators before peer reads");
    check(!a.message(words)["read"].toBool(),"background client sent a receipt");
    a.shot("status-sent");
    b.click("messageEditor");
    await([&]{return a.message(words)["read"].toBool() && status("已读") && status("云端已同步");},
          "read receipt for verified visible row");
    a.shot("status-read");
    a.size(1160,840);
    a.edit("messageEditor",draft);
    drive::open(a);
    const auto files=drive::makeFiles(core,67,1);
    drive::submit(a,files);
    drive::hosted(a,1);
    await([&]{return a.desk.usedBytes()==drive::sampleSize+a.desk.historyBytes() &&
                    a.desk.availableBytes()==8000000-drive::sampleSize;},"history plus standalone file accounting");
    const auto before=a.desk.historyBytes();
    a.size(360,294);
    drive::visibleRows(a,"mixed-360x294");
    a.tapToShow("openStorage","cloudStorage");
    check(a.item("cloudStorage")->property("selected").toBool() && a.desk.storage()["chat_quota_bytes"].toLongLong()==4000000,
          "default storage split");
    a.shot("narrow-storage-cloud");
    tabTo(a,"chatLimit");
    a.fits("applyChatLimit");
    a.fits("resetChatLimit");
    a.shot("narrow-storage-limit");
    a.edit("chatLimit","2.000001");
    a.click("applyChatLimit");
    check(prompt(a).contains("2,000,001 字节") && a.text("confirmAccept")=="确认调整","quota preview did not preserve each byte");
    a.shot("narrow-storage-limit-confirm");
    a.click("confirmCancel");
    check(a.desk.availableBytes()==8000000-drive::sampleSize,"cancel altered reservation");
    a.edit("chatLimit","2.000001");
    a.click("applyChatLimit");
    check(prompt(a).contains("2,000,001 字节"),"quota preview changed");
    a.click("confirmAccept");
    await([&]{return !a.desk.storageBusy() && a.desk.availableBytes()==9999999-drive::sampleSize &&
                    a.desk.storage()["chat_custom"].toBool();},"adjusted history capacity");
    a.click("resetChatLimit");
    check(prompt(a).contains("4,000,000 字节"),"default quota preview wrong");
    a.click("confirmAccept");
    await([&]{return !a.desk.storageBusy() && a.desk.availableBytes()==8000000-drive::sampleSize &&
                    !a.desk.storage()["chat_custom"].toBool();},"restore default");
    a.size(1160,840);
    a.click("manageHistory");
    await([&]{return a.inView("storedRow_"+id) && !a.desk.storageBusy();},"cloud index row");
    a.click("storedCurrent");
    await([&]{return a.inView("storedRow_"+id) && !a.desk.storageBusy();},"filter current conversation");
    a.edit("storedSearch","盆栽");
    await([&]{return a.item("storedRows")->property("count").toInt()==0;},"filter out unrelated history");
    a.edit("storedSearch","北窗");
    await([&]{return a.inView("storedRow_"+id);},"filter encrypted local summary");
    a.size(360,480);
    a.fits("storedSearch");
    a.fits("storedCurrent");
    a.fits("clearSelectedHistory");
    a.click("storedRow_"+id);
    check(a.item("clearSelectedHistory")->isEnabled(),"selection did not activate cleanup");
    a.shot("narrow-stored-cloud");
    a.click("clearSelectedHistory");
    check(prompt(a).contains("1 条") && a.text("confirmAccept")=="清理云端记录","cloud selection preview");
    a.click("confirmCancel");
    check(a.desk.historyBytes()==before && !a.message(words).empty(),"cancel removed local or cloud record");
    a.esc();
    a.size(360,294);
    tabTo(a,"clearCloudHistory");
    a.click("clearCloudHistory");
    const auto detail=prompt(a);
    check(detail.contains("1 条") && detail.contains("本地记录") && detail.contains(QString::number(before)),
          "cleanup preview omitted scope or exact byte count");
    a.shot("narrow-stored-cloud-confirm");
    a.click("confirmAccept");
    await([&]{return !a.desk.storageBusy() && a.desk.historyBytes()==0 &&
                    a.desk.usedBytes()==drive::sampleSize && a.desk.library().size()==1;},"only cloud messages removed");
    check(!a.message(words).empty() && !b.message(words).empty() && !a.item("clearCloudHistory")->isEnabled(),
          "clearing cloud also affected a device or offered redundant cleanup");
    a.size(1160,840);
    a.click("localStorage");
    check(!a.find("deskNotice"),"previous success notice obstructs local storage controls");
    check(a.desk.storage()["localChat"].toLongLong()>0 && !a.find("chatLimit") &&
          a.item("exportBackup")->isEnabled() && a.item("importBackup")->isEnabled(),"local inventory or backup controls");
    a.shot("storage-local");
    a.size(360,294);
    a.shot("narrow-storage-local");
    tabTo(a,"importBackup");
    a.fits("exportBackup");
    a.shot("narrow-storage-backup");
    tabTo(a,"manageHistory");
    a.click("manageHistory");
    await([&]{return a.inView("storedRow_"+id);},"local message survives cloud cleanup");
    a.click("storedRow_"+id);
    tabTo(a,"clearSelectedHistory");
    a.click("clearSelectedHistory");
    check(prompt(a).contains("仅删除本机") && a.text("confirmAccept")=="删除本机记录","local selection scope");
    a.shot("narrow-stored-local-confirm");
    a.click("confirmCancel");
    check(!a.message(words).empty(),"cancel removed local history");
    a.esc();
    a.esc();
    drive::close(a);
    check(a.text("messageEditor")==draft && !a.message(words).empty() && !b.message(words).empty(),
          "storage operations changed local draft or messages");
    a.size(360,480);
    await([&]{return status("仅本机");},"UI marked local-only after cloud cleanup");
    a.shot("status-local");
    a.signout();
    a.submit(core,"qaowner","Master");
    await([&]{return !a.message(words).empty() && a.text("messageEditor")==draft && a.desk.historyBytes()==0;},
          "local-only records or draft lost at login");
}
void deviceSafety() {
    LocalCore core; core.start();
    Client a(core.dir.path(),"owner",core.origin), b(core.dir.path(),"phone",core.origin);
    pair(core,a,b,"掌上设备");
    const auto id=b.desk.deviceId();
    const auto pin=b.desk.fingerprint();
    const auto note=QStringLiteral("设备重登后继续编辑这条草稿。");
    b.edit("messageEditor",note);
    a.click("openAccount");
    a.tapToShow("openLocalDevice","accountSecurity");
    check(!a.find("removeDevice") && !a.find("logoutDevice") && a.find(a.desk.fingerprint(),"text"),
          "local identity or unsafe self-management action");
    a.shot("device-local");
    a.tapToShow("accountSecurity","currentPassword");
    check(!a.item("changePassword")->isEnabled() && a.desk.canRecover(),"missing password safety guard");
    a.size(360,294);
    a.fits("currentPassword");
    a.shot("narrow-security");
    tabTo(a,"generateRecoveryCode");
    a.click("generateRecoveryCode");
    check(prompt(a).contains("仅显示一次") && a.text("confirmAccept")=="生成","emergency code warning");
    a.click("confirmCancel"); // The test must never generate, record or display a code.
    a.size(1160,840);
    a.esc(); a.esc();
    a.tapToShow("openAccountSecurity","newPassword");
    const auto changed=QString::fromLatin1(randomBytes(19).toHex());
    a.edit("currentPassword",core.secret);
    a.edit("newPassword",changed);
    a.edit("repeatPassword",changed+"x");
    check(!a.item("changePassword")->isEnabled() && a.find("两次输入的新密码不一致","text"),
          "password mismatch accepted");
    a.edit("repeatPassword",changed);
    a.click("changePassword");
    check(prompt(a).contains("其他设备将退出登录") && prompt(a).contains("原密码"),"change impact not stated");
    a.click("confirmCancel");
    a.esc();
    a.click("openAccountSecurity");
    for (const auto *name:{"currentPassword","newPassword","repeatPassword"})
        check(a.text(name).isEmpty() && a.item(name)->property("echoMode").toInt()==2,
              "credential retained or revealed on reopen");
    a.esc(); a.esc();
    check(b.desk.authenticated() && b.text("messageEditor")==note,"cancel changed peer session");
    auto details=[&]{
        a.size(1160,840);
        a.tapToShow("deviceDetails","logoutDevice");
        check(a.find(pin,"text") && a.text("logoutDevice")=="让设备下线" &&
              a.text("removeDevice")=="删除设备授权","missing distinction between logout and revoke");
        a.size(360,294);
        tabTo(a,"logoutDevice");
    };
    details();
    a.click("logoutDevice");
    check(prompt(a).contains("保留授权和聊天记录") && a.text("confirmAccept")=="下线","logout preview");
    a.shot("narrow-logout-device");
    a.click("confirmCancel");
    check(b.desk.authenticated() && a.desk.devices().size()==1,"cancelled logout changed session");
    a.click("logoutDevice");
    check(prompt(a).contains("保留授权"),"logout warning changed");
    a.click("confirmAccept");
    await([&]{return !b.desk.authenticated() && b.find("loginName") && !a.desk.busy();},"other device signed out",18000);
    check(!b.find("messageEditor") && b.desk.messages().empty() && b.desk.devices().empty() &&
          !b.desk.pendingApproval() && !b.desk.autoLogin() && !b.desk.hasSavedLogin(core.origin,"qaowner") &&
          row(a.desk.devices(),"id",id)["mine"].toBool(),"logout kept active access or lost approval");
    b.submit(core,"qaowner","掌上设备");
    await([&]{return b.desk.authenticated() && b.desk.driveReady() && b.find("messageEditor");},"relogin without approval");
    check(b.desk.deviceId()==id && b.desk.fingerprint()==pin && b.text("messageEditor")==note,
          "remote logout lost local draft or authorization");
    details();
    tabTo(a,"removeDevice");
    a.click("removeDevice");
    const auto impact=prompt(a);
    check(impact.contains("再次登录需要批准") && impact.contains("不会被远程删除"),"authorization deletion warning");
    a.shot("narrow-revoke-device");
    a.click("confirmAccept");
    await([&]{return !b.desk.authenticated() && b.find("loginName") && a.desk.devices().isEmpty();},
          "revoked device cannot keep using a session",18000);
    b.submit(core,"qaowner","掌上设备");
    await([&]{return b.desk.pendingApproval() && b.find("requestRecovery") && a.desk.pendingDevices().size()==1;},
          "revoked device must reapply",18000);
    check(!b.desk.authenticated() && !b.find("messageEditor") && b.desk.messages().empty() &&
          b.desk.fingerprint()==pin && a.desk.pendingDevices().first().toMap()["fingerprint"]==pin,
          "reapplication skipped approval or exposed history");
    b.size(360,480);
    tabTo(b,"requestRecovery");
    b.click("requestRecovery");
    check(prompt(b).contains("撤销其他设备的授权") && prompt(b).contains("10 分钟"),"recovery confirmation missing impact");
    b.shot("narrow-recovery-confirm");
    b.click("confirmCancel");
    check(a.desk.authenticated() && b.desk.pendingApproval(),"cancelled recovery affected an authenticated device");
}
} // namespace release
