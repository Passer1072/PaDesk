#pragma once
#include <QPainter>

namespace images {
// Generated pixels and closed-loop accounts only. Deliberately never invoke external viewers.
void run() {
    LocalCore core; core.start();
    Client sender(core.dir.path(),"sender",core.origin), receiver(core.dir.path(),"recipient",core.origin);
    pair(core, sender, receiver);
    const auto name = QStringLiteral("海边日落 · 周末出行计划与相册整理 01.png");
    const auto path = core.dir.filePath(name);
    QImage original(1440,900,QImage::Format_RGB32);
    {
        QPainter paint(&original);
        QLinearGradient sky(0,0,0,900);
        sky.setColorAt(0,QColor("#375392")); sky.setColorAt(.52,QColor("#f7ab8c"));
        sky.setColorAt(.6,QColor("#a36271")); sky.setColorAt(1,QColor("#243951"));
        paint.fillRect(original.rect(),sky);
        paint.setRenderHint(QPainter::Antialiasing);
        paint.setPen(Qt::NoPen);paint.setBrush(QColor("#fff2bc"));paint.drawEllipse(QPoint(720,450),125,125);
        paint.fillRect(0,516,1440,14,QColor("#505475"));
        for(int i=0;i<14;++i)
            paint.fillRect(654+(i%3)*7,542+13*i,144-i*7,5,QColor("#fdb58b"));
        paint.setBrush(QColor("#21344b"));
        paint.drawPolygon(QPolygon{{0,290},{540,595},{1100,900},{0,900}});
        paint.drawPolygon(QPolygon{{1440,444},{1060,610},{842,900},{1440,900}});
    }
    check(original.save(path),"synthetic image fixture");
    check(sender.drop({QUrl::fromLocalFile(path)}),"stage photo");
    sender.staged(1);
    check(receiver.desk.messages().isEmpty(),"thumbnail escaped unsent draft");
    sender.click("sendMessage");
    sender.staged(0);
    auto card=[&](Client &client){return row(client.desk.messages(),"fileName",name);};
    await([&]{return !card(receiver).isEmpty() && !card(sender).isEmpty();},"photo invitation",20000);
    const auto msg=card(receiver)["id"].toString(), tid=card(receiver)["transferId"].toString();
    const auto photo="photo_"+msg, mini="attachmentIcon_"+msg, title="attachmentTitle_"+msg;
    const auto accept=(receiver.desk.transferOffers() ? "accept_" : "download_")+msg;
    auto loaded=[](Client &client,const QString &name){
        auto *p=client.find(name);
        return p && p->property("loaded").toBool();
    };
    auto neverReceived=[&] {
        check(receiver.transfer(tid).isEmpty() && card(receiver)["localPath"].toString().isEmpty() &&
              !receiver.find("closeImagePreview"),"metadata, preview or menu accepted the photo");
    };
    auto large=[&](Client &client) {
        await([&]{return client.find("closeImagePreview") && client.find("previewPhoto") &&
                         client.find("previewZoomIn") && client.item("previewZoomIn")->isEnabled();},
              "verified photo viewer "+client.label);
        client.nextFrame("preview controls after decode");
        const auto data = client.item("previewPhoto")->property("source").toUrl().toString();
        check(data.startsWith("data:image/jpeg;base64,"),"viewer bypassed raster decoder");
        const auto result=QImage::fromData(QByteArray::fromBase64(data.mid(data.indexOf(',')+1).toLatin1()),"JPEG");
        check(result.size()==original.size(),"viewer enlarged thumbnail instead of verified original");
        const auto sun=result.pixelColor(result.width()/2,result.height()/2);
        check(sun.red()>225 && sun.green()>210 && sun.blue()>130,"unexpected photo pixels");
        client.fits("closeImagePreview"); client.fits("previewZoomIn");
        check(!client.find("quoteMessage"),"single click opened secondary menu");
    };
    auto close=[&](Client &c,bool escape=false){
        if (escape) c.esc(); else c.click("closeImagePreview");
        await([&]{return !c.find("closeImagePreview") && !c.find("previewPhoto");},"preview dismissal");
    };
    auto held=[&](Client &c,const QString &target){
        c.focus();
        const auto at=c.point(target);
        QTest::mousePress(c.w,Qt::LeftButton,Qt::NoModifier,at);
        QTest::qWait(qApp->styleHints()->mousePressAndHoldInterval()+160);
        QTest::mouseRelease(c.w,Qt::LeftButton,Qt::NoModifier,at);
        c.shot("photo-held-"+QString::number(c.desk.transfers().size()));
        await([&]{return c.find("quoteMessage");},"long press opens actions",1500);
        check(!c.find("closeImagePreview"),"held card opened the viewer as well");
        c.esc();
        await([&]{return !c.find("quoteMessage");},"close long-press menu");
    };
    await([&]{return receiver.find(accept) && loaded(receiver,photo) && loaded(sender,photo);},"encrypted inline thumbnail",18000);
    for(auto *c:{&sender,&receiver}) {
        const auto data=card(*c)["thumbnailUrl"].toString();
        check(data.startsWith("data:image/jpeg;base64,"),"thumbnail was not a sanitized data URL");
        const auto pixels=QImage::fromData(QByteArray::fromBase64(data.mid(data.indexOf(',')+1).toLatin1()),"JPEG");
        check(!pixels.isNull() && pixels.width()<=384 && pixels.height()<=384,"thumbnail oversized");
    }
    neverReceived();
    sender.click(photo);
    large(sender);
    sender.shot("photo-sender-original");
    close(sender,true);
    neverReceived();
    receiver.focus();
    receiver.nextFrame("photo context target");
    receiver.click(photo,Qt::RightButton);
    receiver.shot("photo-before-menu");
    await([&]{return receiver.find("quoteMessage");},"right click opens attachment menu",1500);
    neverReceived();
    receiver.esc();
    held(receiver,photo);
    neverReceived();
    for(auto s : {QSize(360,294),QSize(360,480),QSize(390,844),QSize(960,640)}){
        receiver.size(s.width(),s.height());
        const auto target=s.height()<425?mini:photo;
        await([&]{return loaded(receiver,target) && receiver.inView(target) && receiver.inView(accept);},
              "photo invitation geometry "+QString::number(s.height()),3200);
        QTest::qWait(160);
        receiver.fits(target);receiver.fits(title);receiver.fits(accept);
        receiver.shot(QString("photo-before-%1x%2").arg(s.width()).arg(s.height()));
        neverReceived();
    }
    receiver.click(photo);
    await([&]{return receiver.transfer(tid)["state"]=="saved" && !card(receiver)["localPath"].toString().isEmpty();},
           "one click accepts and saves image",32000);
    check(!receiver.find("quoteMessage") && !receiver.find("closeImagePreview") && !receiver.find(accept) &&
          receiver.desk.transfers().size()==1,"accept opened menu/preview or duplicated transfer");
    const auto local=card(receiver)["localPath"].toString();
    check(QDir::cleanPath(local).startsWith(core.dir.path()+"/recipient/") &&
          readFile(path)==readFile(local),"local image differed from source");
    await([&]{return loaded(receiver,photo);},"verified local thumbnail");
    held(receiver,photo);
    receiver.click(photo);
    large(receiver);
    for(auto s : {QSize(360,294),QSize(360,480),QSize(844,390),QSize(1280,720)}){
        receiver.size(s.width(),s.height());
        receiver.nextFrame("image relayout");
        receiver.fits("closeImagePreview");receiver.fits("previewZoomIn");
        receiver.fits("previewPhoto");
        receiver.shot(QString("photo-open-%1x%2").arg(s.width()).arg(s.height()));
        const auto initial=scene(receiver.item("previewPhoto")).width();
        receiver.click("previewZoomIn");
        check(scene(receiver.item("previewPhoto")).width()>initial*1.2,"zoom did not enlarge");
        receiver.fits("closeImagePreview");
        receiver.click("previewFit");
        check(qAbs(scene(receiver.item("previewPhoto")).width()-initial)<1,"fit did not restore");
    }
    close(receiver);
    receiver.click("locate_"+msg);
    large(receiver);
    receiver.wheel("previewViewport",1);
    check(scene(receiver.item("previewPhoto")).width()>scene(receiver.item("previewViewport")).width()*.90,
          "wheel zoom did not update the view");
    close(receiver,true);
    receiver.size(360,294);
    await([&]{return loaded(receiver,mini) && receiver.inView(mini);},"compact thumbnail");
    receiver.click(mini);
    large(receiver);
    close(receiver,true);
    // The receiving device owns the same drive. Remove just the encrypted
    // server object here, so this device must retain its own verification proof.
    await([&]{return sender.transfer(tid)["state"]=="hosted";},"photo archive was not committed",30000);
    receiver.size(960,640);
    drive::open(receiver);
    drive::hosted(receiver,1);
    receiver.click("driveRow_"+tid);
    receiver.click("deleteSelectedCloud");
    drive::preview(receiver,1,"photo-remove-cloud");
    drive::commit(receiver);
    await([&]{return receiver.transfer(tid)["state"]=="deleted" &&
                     receiver.desk.usedBytes()==receiver.desk.historyBytes();},"photo archive release");
    drive::close(receiver);
    check(readFile(local)==readFile(path),"cloud deletion touched local picture");
    receiver.click(photo);
    large(receiver);
    close(receiver);
    // Clear the in-memory thumbnail and log in again. A cached preview alone
    // must not make this test pass.
    receiver.signout();
    receiver.submit(core,"qaowner","Studio");
    await([&]{return card(receiver)["state"]=="deleted" && loaded(receiver,photo);},"local thumbnail after cloud deletion");
    check(card(receiver)["localPath"]==local && !receiver.find(accept) &&
          !card(receiver).contains("_localImageSha256"),"local copy metadata after cleanup");
    receiver.size(360,294);
    await([&]{return loaded(receiver,mini) && receiver.inView(mini);},"compact local-only thumbnail");
    receiver.shot("photo-local-only");
    receiver.click(mini);
    large(receiver);
    receiver.shot("photo-local-after-cleanup");
    close(receiver);
    // Keep the same path and file length but change its content. Preview must fail closed.
    auto tampered=readFile(local);tampered[tampered.size()/2]^=1;
    QFile changed(local);
    check(changed.open(QIODevice::WriteOnly|QIODevice::Truncate) && changed.write(tampered)==tampered.size(),
          "modify own isolated photo");
    changed.close();
    receiver.click(mini);
    await([&]{return receiver.find("previewStatus") && receiver.text("previewStatus").contains("校验失败");},
           "changed bytes rejected");
    receiver.nextFrame("image rejection");
    check(!receiver.find("previewPhoto") && !receiver.find("previewZoomIn"),"unverified original displayed");
    receiver.shot("photo-rejected");
    close(receiver);
    check(receiver.desk.transfers().size()==1,"inspection triggered a second transfer");
    qInfo()<<"photo: inline, single acceptance, local full view, hold, right click, close, cloud cleanup, relogin and tamper rejection";
}
} // namespace images
