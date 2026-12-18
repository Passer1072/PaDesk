#pragma once

// Only called from a newly registered synthetic account on the test's private
// PaCore. No production route switches or injected authentication are needed.
namespace PaDesk {
class TransferHarness {
public:
    static void fallback(Desk &desk, const QTemporaryDir &dir) {
        if (!desk.m_smallFileEnabled) QSKIP("PaCore has no small-file endpoint");
        QVERIFY(QHostAddress(QUrl(desk.serverUrl()).host()).isLoopback());
        const auto source=dir.filePath("fixture.bin");
        const auto bytes=randomBytes(2000000);
        QVERIFY(writeBytes(source,bytes));
        auto job=std::make_shared<Job>();
        job->id=newId(); job->message=job->id; job->peer=desk.deviceId();
        job->drive=true; job->state="uploading"; job->direction="upload"; job->active=true;
        job->size=bytes.size(); job->name="fixture.bin"; job->kind="file";
        job->stop=std::make_shared<std::atomic_bool>(false);
        const auto snapshot=Files::scan(source,job->id);
        QVERIFY(snapshot);
        job->manifest=snapshot.value;
        const auto encrypted=Files::readEncrypted(job->manifest,source,0);
        QVERIFY(encrypted);
        const auto box=encrypted.value, digest=sha256(box).toHex();
        QCOMPARE(box.size(),2000040);
        desk.m_tasks.insert(job->id,job);
        QList<Response> replies;
        auto done=[&replies](Response r){ replies.append(std::move(r)); };
        desk.m_api.post("/transfers",{{"id",job->id},{"size",job->size},{"to",job->peer}},done);
        QTRY_COMPARE_WITH_TIMEOUT(replies.size(),1,8000);
        QVERIFY2(replies.takeFirst().ok(),"transfer start failed");
        job->reserved=true;
        Response failed; failed.error="simulated ICE timeout"; failed.noRtcRoute=true;
        auto blocked=[&](int index) {
            desk.archiveResult(job,job->stop,index,failed,box,digest,done);
            QVERIFY(!job->smallFallback);
            QCOMPARE(replies.size(),1);
            QCOMPARE(replies.takeFirst().error,failed.error);
        };
        blocked(1);
        failed.noRtcRoute=false; blocked(0);
        failed.noRtcRoute=true;
        for (const int status : {400,401,403,409,413,422,429,500}) { failed.status=status; blocked(0); }
        failed.status=0;
        desk.m_smallFileEnabled=false; blocked(0);
        desk.m_smallFileEnabled=true;
        ++job->size; ++job->manifest.size; blocked(0);
        --job->size; --job->manifest.size;
        job->kind="video"; blocked(0);
        job->kind="file"; job->manifest.entries[0].path="clip.MP4"; blocked(0);
        job->manifest.entries[0].path=job->name;
        job->active=false;
        desk.archiveResult(job,job->stop,0,failed,box,digest,done);
        job->active=true;
        job->stop->store(true);
        desk.archiveResult(job,job->stop,0,failed,box,digest,done);
        QVERIFY(replies.isEmpty() && !job->smallFallback);
        job->stop=std::make_shared<std::atomic_bool>(false);
        desk.archiveResult(job,job->stop,0,failed,box,digest,done);
        QVERIFY(job->smallFallback);
        QTRY_COMPARE_WITH_TIMEOUT(replies.size(),1,10000);
        QVERIFY2(replies.first().ok(),qPrintable(replies.first().error));
        replies.clear();
        desk.m_api.post("/transfers/"+job->id+"/commit",{},done);
        QTRY_COMPARE_WITH_TIMEOUT(replies.size(),1,8000);
        QCOMPARE(replies.takeFirst().json["state"].toString(),QString("committed"));
        job->direction="download"; job->state="downloading"; job->smallFallback=false;
        job->committed=true; job->reserved=false;
        desk.archiveResult(job,job->stop,0,failed,{},{},done);
        QVERIFY(job->smallFallback);
        QTRY_COMPARE_WITH_TIMEOUT(replies.size(),1,10000);
        const auto download=replies.takeFirst();
        QVERIFY2(download.ok(),qPrintable(download.error));
        QCOMPARE(download.sha,digest);
        QCOMPARE(download.data,box);
        const auto cache=dir.filePath("verified-cache");
        QVERIFY(Files::saveChunk(job->manifest,cache,0,download.data,download.sha).isEmpty());
        const auto result=Files::publish(job->manifest,cache,dir.filePath("verified"));
        QVERIFY2(result,qPrintable(result.error));
        QCOMPARE(sha256(readBytes(result.value)),sha256(bytes));
        desk.m_tasks.remove(job->id);
    }

    static void drafts(Desk &sender, Desk &receiver, Desk &other, const QTemporaryDir &dir) {
        const auto peer=receiver.deviceId();
        sender.selectDevice(peer);
        receiver.selectDevice(sender.deviceId());
        QVERIFY(!sender.selectedDevice()["directAllowed"].toBool());
        const auto src=dir.filePath("late-consent.exe");
        const auto payload=randomBytes(219000);
        QVERIFY(writeBytes(src,payload));
        const auto folder=dir.filePath("batch");
        QVERIFY(QDir().mkpath(folder));
        QVERIFY(writeBytes(folder+"/nested.bin","test"));
        const auto picture=dir.filePath("local.png");
        QImage image(48,32,QImage::Format_RGB32); image.fill(Qt::blue);
        QVERIFY(image.save(picture));
        const auto before=sender.transfers().size();
        const auto reserved=sender.reservedBytes();
        QVERIFY(sender.stageFilesTo({QUrl::fromLocalFile(src),QUrl::fromLocalFile(folder),
                                     QUrl::fromLocalFile(picture),QUrl::fromLocalFile(src)},peer));
        sender.stageImage(image,peer); // never access the user's clipboard
        QTRY_VERIFY_WITH_TIMEOUT(!sender.stagingAttachments(),8000);
        QCOMPARE(sender.attachmentDrafts().size(),4);
        QCOMPARE(findRow(sender.attachmentDrafts(),"fileName","batch")["size"].toLongLong(),4);
        const auto keep=findRow(sender.attachmentDrafts(),"fileName","late-consent.exe")["id"].toString();
        QVERIFY(isId(keep));
        sender.saveDraft(peer,"only on this PC",{});
        sender.selectDevice(other.deviceId());
        QVERIFY(sender.attachmentDrafts().isEmpty());
        QVERIFY(sender.localDraft(other.deviceId())["text"].toString().isEmpty());
        sender.removeAttachment(keep);
        sender.selectDevice(peer);
        QCOMPARE(sender.localDraft(peer)["text"].toString(),QString("only on this PC"));
        QCOMPARE(sender.attachmentDrafts().size(),4);
        int pictures=0;
        const auto rows=sender.attachmentDrafts();
        for (const auto &v : rows) {
            const auto row=v.toMap();
            QVERIFY(!row.contains("path"));
            if (row["type"]=="image") {
                ++pictures;
                QVERIFY(row["thumbnailUrl"].toString().startsWith("data:image/"));
            }
            if (row["id"]!=keep) sender.removeAttachment(row["id"].toString());
        }
        QCOMPARE(pictures,2);
        QCOMPARE(sender.attachmentDrafts().size(),1);
        QCOMPARE(sender.transfers().size(),before);
        QCOMPARE(sender.reservedBytes(),reserved);
        QVERIFY(findRow(sender.messages(),"fileName","late-consent.exe").isEmpty());
        QVERIFY(findRow(receiver.messages(),"fileName","late-consent.exe").isEmpty());
        QVERIFY(sender.submitDraft(peer,"draft delivered",{}));
        sender.saveDraft(peer,{},{});
        QVERIFY(sender.attachmentDrafts().isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(!findRow(receiver.messages(),"text","draft delivered").isEmpty(),12000);
        QTRY_VERIFY_WITH_TIMEOUT(!findRow(receiver.messages(),"fileName","late-consent.exe").isEmpty(),12000);
        const auto card=findRow(receiver.messages(),"fileName","late-consent.exe");
        const auto tid=card["transferId"].toString();
        QVERIFY(isId(tid));
        if (sender.transferOffers()) {
            QTRY_COMPARE_WITH_TIMEOUT(findRow(sender.transfers(),"id",tid)["state"].toString(),QString("waiting"),5000);
            QTRY_VERIFY_WITH_TIMEOUT(findRow(sender.transfers(),"id",tid)["canCloud"].toBool(),5000);
            QCOMPARE(sender.reservedBytes(),reserved);
            QVERIFY(findRow(receiver.transfers(),"id",tid).isEmpty());
            QCOMPARE(card["offerStage"].toString(),QString("waiting"));
            sender.pauseTransfer(tid);
            sender.sendImmediately(tid);
            sender.pollOffers();
            QTest::qWait(250);
            QCOMPARE(findRow(sender.transfers(),"id",tid)["state"].toString(),QString("paused"));
            sender.resumeTransfer(tid);
            QTRY_COMPARE_WITH_TIMEOUT(findRow(sender.transfers(),"id",tid)["state"].toString(),QString("waiting"),5000);
        }
#ifdef PADESK_HAS_RTC
        QVERIFY(!receiver.selectedDevice()["directAllowed"].toBool());
        if (!sender.transferOffers()) {
        sender.setDirectAllowed(peer,true);
        QTRY_VERIFY_WITH_TIMEOUT(sender.selectedDevice()["directRequested"].toBool(),10000);
        receiver.setDirectAllowed(sender.deviceId(),true);
        QTRY_VERIFY_WITH_TIMEOUT(sender.selectedDevice()["directAllowed"].toBool() &&
                                 receiver.selectedDevice()["directAllowed"].toBool(),10000);
        }
#endif
        receiver.download(card["id"].toString());
        QTRY_COMPARE_WITH_TIMEOUT(findRow(receiver.transfers(),"id",tid)["state"].toString(),QString("saved"),15000);
        const auto row=findRow(receiver.transfers(),"id",tid);
        QCOMPARE(sha256(readBytes(row["localPath"].toString())),sha256(payload));
#ifdef PADESK_HAS_RTC
        QCOMPARE(row["directBytes"].toLongLong(),payload.size());
#endif
        if (sender.transferOffers()) {
            QTRY_COMPARE_WITH_TIMEOUT(findRow(sender.transfers(),"id",tid)["state"].toString(),QString("hosted"),15000);
            QVERIFY(!receiver.selectedDevice()["directAllowed"].toBool());
            QVERIFY(!sender.selectedDevice()["directAllowed"].toBool());
            QVERIFY(findRow(sender.transfers(),"id",tid)["delivered"].toBool());
        }
    }
};
}
