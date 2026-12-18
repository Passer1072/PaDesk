// End-to-end clicks on the actual invitation cards. The sibling is fully
// approved and may read chat history. It must not consent for the original.
namespace offers {
// Wait for message history anchoring, then check the rendered card rather
// than just its model row (which can be alive in the ListView cache).
void evidence(Client &client,const QString &filename,const QString &status,const QString &name) {
    auto *history=client.item("messageHistory");
    auto visible=[&] {
        auto *file=locate(history,filename,"text");
        if (!file || !visiblePart(file).adjusted(-1,-1,1,1).contains(scene(file))) return false;
        auto *card=file;
        while (card && !card->property("offerText").isValid()) card=card->parentItem();
        auto *label=locate(card,status,"text");
        return label && visiblePart(label).adjusted(-1,-1,1,1).contains(scene(label));
    };
    QElapsedTimer elapsed;
    elapsed.start();
    int stable=0;
    while (elapsed.elapsed()<1100 && stable<16) {
        QTest::qWait(25);
        stable=visible() ? stable+1 : 0;
    }
    client.nextFrame(name);
    client.shot(name);
    if (stable<16 || !visible()) {
        auto *chat=history;
        while (chat && !chat->property("followTail").isValid()) chat=chat->parentItem();
        qWarning()<<"card missing after layout"<<name<<"elapsed ms"<<elapsed.elapsed()<<"stable frames"<<stable
                  <<history->property("atYEnd")<<history->property("moving")
                  <<"y/height"<<history->property("contentY")<<history->property("contentHeight")
                  <<"followTail"<<(chat?chat->property("followTail"):QVariant())
                  <<"pending"<<(chat?chat->property("pagePending"):QVariant())
                  <<"anchor"<<(chat?chat->property("anchorId"):QVariant());
        check(false,"off-screen offer text or filename "+name);
    }
    qInfo()<<"verified visible"<<name<<"after ms"<<elapsed.elapsed()<<"atYEnd"<<history->property("atYEnd");
}
void fit(Client &client,const QString &action) {
    auto *button=client.item(action);
    check(client.inView(action) && button->isEnabled() &&
          scene(button).width()>=30 && scene(button).height()>=28,
          QStringLiteral("clipped or disabled ")+action+" @"+QString::number(client.w->width())+"x"+
          QString::number(client.w->height()));
    if (auto text=button->property("text").toString(); !text.isEmpty()) {
        if (auto *ink=locate(button,text,"text"); ink && ink!=button) {
            check(!ink->property("truncated").toBool(),"invitation text truncated "+action);
            panels::fits(ink,action+" label");
        }
    }
}
void settle(Client &client,const QString &action) {
    await([&]{return client.find(action);},"card action "+action);
    client.nextFrame(action);
    // History repositions at a frame boundary after its delegates change height.
    QTest::qWait(140);
    if (!client.inView(action)) {
        client.shot("offer-clipped-"+client.label);
        const auto *p=client.find(action);
        if (p) qInfo()<<"card button"<<action<<scene(client.item(action))<<visiblePart(client.item(action));
    }
    fit(client,action);
}

void run() {
    LocalCore core;
    // The member has 2 MB for files after the default chat reservation.
    core.start(100000000,3000000,110000000);
    Client sink(core.dir.path(),"home",core.origin), sibling(core.dir.path(),"sibling",core.origin);
    pair(core,sink,sibling,QStringLiteral("书房电脑"));
    Client source(core.dir.path(),"friend",core.origin);
    source.submit(core,"qa_friend","随身设备",sink.invite(true));
    check(source.desk.transferOffers() && sink.desk.transferOffers(),"missing PaCore transfer_offers capability");
    const auto invitation=sink.invite(false), target=sink.desk.deviceId(), from=source.desk.deviceId();
    source.click("addFriend");
    source.edit("friendCode",invitation);
    source.click("acceptInvite");
    source.click("confirmAccept");
    await([&]{
        return sink.desk.devices().size()==2 && source.desk.devices().size()==2 &&
            sibling.desk.devices().size()==2 && source.desk.driveReady();
    },"friend account including approved secondary",24000);
    source.choose(target);
    sink.choose(from);
    sibling.choose(from);
    await([&]{
        return source.desk.selectedDevice()["online"].toBool() && sink.desk.selectedDevice()["online"].toBool()
              && !source.find("deskNotice") && !sink.find("deskNotice");
    },"both online with no notification over the card");
    auto privateByDefault=[&] {
        for (auto *client : {&source,&sink,&sibling}) {
            auto device=client->desk.selectedDevice();
            check(!device["mine"].toBool() && !device["directAllowed"].toBool() &&
                  !device["directRequested"].toBool(),"one-file action granted permanent privilege");
        }
    };
    privateByDefault();
    // Keep going after a geometric defect so one run can identify every
    // affected breakpoint. Any defect still fails this test before it exits.
    QStringList clipped;
    auto geometry=[&](QQuickItem *item,const QString &name) {
        check(item,"missing "+name);
        const auto box=scene(item), visible=visiblePart(item);
        if (!visible.adjusted(-1,-1,1,1).contains(box)) {
            clipped<<name;
            qWarning()<<"unexpected clipped control"<<name<<box<<"visible"<<visible;
        }
    };
    const QList<QSize> chatSizes{{360,294},{375,294},{390,294},{414,310},{426,360},{480,320},
                                  {639,360},{641,360},{900,294},{360,480},{390,844}};
    int count=0;
    for (const auto route : {QStringLiteral("direct"),QStringLiteral("immediate"),QStringLiteral("refused"),
                             QStringLiteral("cancelled"),QStringLiteral("quota")}) {
        const bool quota=route=="quota", immediate=route=="immediate";
        source.size(1120,830);
        sink.size(1120,830);
        const auto bytes=randomBytes(quota ? 2500001 : 48017);
        // This fixture consists exclusively of random bytes and is never executed.
        const auto filename=QStringList{"会议纪要与批注 · 第二版.txt","工作台-开发测试-安装包.exe",
                                        "出行清单.xlsx","读书笔记.pdf","原始照片与视频素材.zip"}.at(count++);
        const auto path=core.dir.filePath(filename);
        writeFile(path,bytes);
        const auto reserved=source.desk.reservedBytes();
        check(source.drop({QUrl::fromLocalFile(path)}),"drop synthetic offer");
        source.staged(1);
        check(row(source.desk.transfers(),"fileName",filename).isEmpty() &&
              row(sink.desk.messages(),"fileName",filename).isEmpty(),"file left draft before Send");
        source.click("sendMessage");
        source.staged(0);
        auto sending=[&] {return row(source.desk.transfers(),"fileName",filename);};
        await([&] {
            const auto job=sending();
            return job["state"]=="waiting" && job["peerOnline"].toBool() &&
                   job["canCloud"].toBool()==!quota;
        },"online invitation should wait "+route,18000);
        const auto job=sending();
        const auto tid=job["id"].toString(), mid=job["messageId"].toString();
        const auto accept="accept_"+mid, decline="decline_"+mid;
        const auto now="sendNow_"+tid, cancel="cancelTransfer_"+tid;
        auto incoming=[&] {return row(sink.desk.messages(),"id",mid);};
        auto other=[&] {return row(sibling.desk.messages(),"id",mid);};
        check(!mid.isEmpty() && !tid.isEmpty() && job["deviceId"]==target && job["offer"].toBool(),
              "online offer missing its original recipient binding");
        await([&]{ return incoming()["offerStage"]=="waiting" && sink.find(accept) && sink.find(decline); },
              "no receive controls "+route,18000);
        const auto seq=incoming()["seq"].toLongLong();
        check(seq>0 && incoming()["fileName"]==filename && incoming()["canAccept"].toBool(),"recipient metadata");
        check(source.desk.reservedBytes()==reserved && sink.transfer(tid).isEmpty() &&
              incoming()["localPath"].toString().isEmpty(),"invitation auto-downloaded or reserved bytes");
        if (route=="direct") {
            await([&]{return other()["offerStage"]=="waiting";},"secondary sees waiting card",20000);
            check(!other()["canAccept"].toBool() && !sibling.find(accept) && !sibling.find(decline)
                  && sibling.transfer(tid).isEmpty(),"secondary device could consent for primary");
            sibling.shot("offer-projected-waiting");
            for (const auto s:chatSizes) {
                const auto suffix=QString::number(s.width())+"x"+QString::number(s.height());
                source.size(s.width(),s.height());
                sink.size(s.width(),s.height());
                settle(source,now);
                settle(sink,accept);
                fit(sink,decline);
                check(scene(sink.item(decline)).right()<=scene(sink.item(accept)).left(),"invitation controls overlap");
                source.shot("offer-sending-"+suffix);
                sink.shot("offer-receiving-"+suffix);
                for (auto *client:{&source,&sink}) {
                    auto *title=locate(client->item("messageHistory"),filename,"text");
                    geometry(title,client->label+" filename "+suffix);
                    geometry(client->find("attachmentTitle_"+mid),client->label+" menu target "+suffix);
                }
                geometry(source.find("toggleTransfer_"+tid),"pause "+suffix);
                geometry(source.find(cancel),"cancel "+suffix);
            }
            sink.size(360,294);
            settle(sink,accept);
        }
        if (route=="refused") {
            sink.size(360,480);
            settle(sink,decline);
            sink.click(decline);
            await([&]{return sending()["state"]=="declined" && incoming()["offerStage"]=="declined" &&
                             !sink.find(accept) && !sink.find(decline);},"decline updated both endpoints",18000);
            check(sink.transfer(tid).isEmpty() && source.desk.reservedBytes()==reserved && !source.find(now),
                  "refusal transferred file bytes");
            evidence(sink,filename,"已拒绝","offer-refused");
            continue;
        }
        if (route=="cancelled") {
            source.click("transferCenter");
            settle(source,cancel);
            source.click(cancel);
            source.click("confirmCancel");
            check(sending()["state"]=="waiting" && sink.find(accept),"cancel dialog changed transfer");
            source.click(cancel);
            source.click("confirmAccept");
            await([&]{return sending()["state"]=="canceled" && incoming()["offerStage"]=="cancelled" &&
                             !sink.find(accept);},"sender cancelled invitation",18000);
            source.esc();
            check(sink.transfer(tid).isEmpty() && source.desk.reservedBytes()==reserved,"cancel started download");
            continue;
        }
        if (immediate) {
            source.size(360,294);
            source.click("transferCenter");
            await([&]{return source.find("transferList");},"invitation transfer sheet");
            auto *list=source.item("transferList");
            for (const auto s:chatSizes) {
                source.size(s.width(),s.height());
                const auto suffix=QString::number(s.width())+"x"+QString::number(s.height());
                source.nextFrame("transfer card invitation");
                auto *sendNow=locate(list,now);
                source.shot("offer-transfer-"+suffix);
                geometry(sendNow,"transfer immediate "+suffix);
                geometry(locate(list,filename,"text"),"transfer filename "+suffix);
                geometry(locate(list,cancel),"transfer cancellation "+suffix);
                geometry(locate(list,"toggleTransfer_"+tid),"transfer pause "+suffix);
            }
            source.size(360,294);
            source.nextFrame("back to minimum invitation");
            auto *button=locate(list,now);
            check(button && button==source.find(now),"immediate send button missing from transfer sheet");
            geometry(button,"immediate after resize");
            check(visiblePart(button).contains(scene(button).center()),"transfer action cannot be clicked");
            source.click(now);
            await([&]{return sending()["state"]=="hosted" && incoming()["offerStage"]=="cloud";},
                  "immediate archived transfer",22000);
            source.esc();
            check(!sending()["delivered"].toBool() && sink.transfer(tid).isEmpty() &&
                  !sink.find(decline) && sink.find(accept) && incoming()["localPath"].toString().isEmpty(),
                  "cloud delivery must still require a click");
            sink.size(360,480);
            settle(sink,accept);
            sink.shot("offer-cloud-unopened");
        }
        if (quota) {
            source.size(360,480);
            source.nextFrame("P2P only");
            check(!source.find(now) && source.find("等待接收方同意 · 仅直连","text"),
                  "insufficient quota offered immediate archival");
            evidence(source,filename,"等待接收方同意 · 仅直连","offer-quota-waiting");
        }
        privateByDefault();
        check(sink.transfer(tid).isEmpty() && sibling.transfer(tid).isEmpty(),"unexpected download before user tap");
        settle(sink,accept);
        if (immediate) {
            // Inert bytes with an .exe suffix must never be automatically launched.
            sink.click("attachmentTitle_"+mid,Qt::RightButton);
            await([&]{return sink.find("quoteMessage");},"file context menu");
            check(sink.transfer(tid).isEmpty(),"right click consented to a download");
            sink.esc();
            sink.click("attachmentTitle_"+mid);
            check(!sink.find("quoteMessage") && !sink.find("closeImagePreview"),"file tap opened actions or viewer");
        } else sink.click(accept);
        await([&]{
            const auto task=sending(), received=sink.transfer(tid);
            if (received["state"]=="failed" || task["state"]=="failed")
                check(false,route+" failed: "+received["error"].toString()+" "+task["error"].toString());
            return received["state"]=="saved" && task["state"]==(quota?"delivered":"hosted") &&
                   task["delivered"].toBool();
        },"verified bytes, receipt and archive "+route,36000);
        const auto received=sink.transfer(tid);
        const auto dest=received["localPath"].toString();
        check(QDir::cleanPath(dest).startsWith(core.dir.path()+"/home/") &&
              sha256(readFile(dest))==sha256(bytes),"recipient snapshot not byte-exact");
        check(received["directBytes"].toLongLong()==(immediate?0:bytes.size()),
              "unexpected direct file byte count "+route);
        check(incoming()["seq"].toLongLong()==seq && sink.desk.messages().size()==count &&
              source.desk.messages().size()==count && !sink.find(accept) && !sink.find(decline),
              "duplicate or stale controls after delivery");
        check(sibling.transfer(tid).isEmpty(),"second device automatically received attachment");
        if (route=="direct") {
            await([&]{return other()["offerStage"]=="cloud" && sibling.find(accept);},
                  "secondary device updated from waiting to archived",19000);
            check(!other()["canAccept"].toBool() && other()["localPath"].toString().isEmpty(),
                  "secondary gained original-device approval");
            source.shot("offer-received-hosted");
            sibling.shot("offer-projected-cloud");
        }
        if (quota) {
            check(source.desk.reservedBytes()==reserved && !source.find(now) && !source.desk.quotaExceeded(),
                  "direct-only invitation reserved storage or blocked the rest of the drive");
            evidence(source,filename,"已送达 · 未归档","offer-quota-delivered");
        }
        privateByDefault();
        qInfo()<<"offer"<<route<<"payload"<<bytes.size()<<"verified direct"<<received["directBytes"].toLongLong();
    }
    check(clipped.isEmpty(),"invitation layout failures: "+clipped.join(", "));
}
} // namespace offers
