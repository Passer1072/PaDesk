#include "desk.h"
#ifdef PADESK_HAS_RTC
#include "network/peerrelay.h"
#endif
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QMimeDatabase>
#include <QRandomGenerator>
#include <QStorageInfo>
#include <algorithm>

namespace PaDesk {
namespace {
QString displayTime(qint64 timestamp) {
    const auto point = QDateTime::fromSecsSinceEpoch(timestamp);
    return point.toString(point.date() == QDate::currentDate() ? "HH:mm" : "MM-dd HH:mm");
}
QString transferPath(const QString &id) { return "/transfers/" + id; }
bool runningState(const QString &state) { return state == "uploading" || state == "downloading"; }
bool complete(const QString &state) { return state == "hosted" || state == "saved" || state == "deleted" ||
    state == "delivered" || state == "declined" || state == "canceled"; }
bool videoSource(const Job &job) {
    static const QSet<QString> video{"mp4","mov","mkv","webm","avi","mpg","mpeg","m4v","m2v","ts","mts","m2ts",
        "h264","h265","hevc","av1","flv","f4v","vob","3gp","3g2","asf","wmv","rm","rmvb","mxf","ogv","divx","m3u8"};
    const QMimeDatabase db;
    auto isVideo = [&db](const QString &path) {
        return video.contains(QFileInfo(path).suffix().toLower()) ||
               db.mimeTypeForFile(path,QMimeDatabase::MatchExtension).name().startsWith("video/");
    };
    if (job.kind == "video" || isVideo(job.name)) return true;
    for (const auto &entry : job.manifest.entries)
        if (!entry.dir && isVideo(entry.path)) return true;
    return false;
}
} // namespace

QJsonObject Job::toJson() const {
    return {{"id", id}, {"messageId", message}, {"deviceId", peer}, {"direction", direction},
            {"state", state}, {"source", source}, {"destination", destination}, {"error", error},
            {"fileName", name}, {"localPath", localPath}, {"kind", kind}, {"size", size},
            {"done", done}, {"created", created}, {"committed", committed}, {"reserved", reserved}, {"drive", drive},
            {"sender", sender}, {"recipient", recipient}, {"offer",offer}, {"announced",announced},
            {"delivered",delivered}, {"receiptPending",receiptPending}};
}
Task Job::fromJson(const QJsonObject &v) {
    auto job = std::make_shared<Job>();
    job->id = v["id"].toString();
    job->message = v["messageId"].toString();
    job->peer = v["deviceId"].toString();
    job->direction = v["direction"].toString();
    job->state = v["state"].toString();
    job->source = v["source"].toString();
    job->destination = v["destination"].toString();
    job->error = v["error"].toString();
    job->name = v["fileName"].toString();
    job->localPath = v["localPath"].toString();
    job->kind = v["kind"].toString();
    job->size = v["size"].toInteger();
    job->done = v["done"].toInteger();
    job->created = v["created"].toInteger();
    job->committed = v["committed"].toBool();
    job->reserved = v["reserved"].toBool();
    job->drive = v["drive"].toBool();
    job->sender = v["sender"].toString();
    job->recipient = v["recipient"].toString();
    job->offer = !job->drive && v["offer"].toBool();
    job->announced = job->offer && v["announced"].toBool();
    job->delivered = job->offer && v["delivered"].toBool();
    job->receiptPending = job->offer && v["receiptPending"].toBool();
    if (!isId(job->id) || !isId(job->peer) || !isId(job->message) ||
        (job->direction != "upload" && job->direction != "download")) return {};
    return job;
}
QString Desk::cachePath(const QString &id) const {
    return QDir(m_profilePath).filePath("chunks/" + id);
}
bool Desk::jobAllowed(const Task &job) const {
    if (!job || !m_authenticated) return false;
    if (job->drive) return job->peer == m_deviceId && m_driveReady;
    return validPeer(job->peer) && (job->direction != "upload" || m_driveReady);
}
bool Desk::current(const Task &job, const Files::Stop &stop) const {
    return m_authenticated && stop && job && job->active && job->stop == stop && !stop->load() &&
        m_tasks.value(job->id) == job && jobAllowed(job);
}
void Desk::persist(const Task &job) {
    // The latest forty transfers are display history. An older pending
    // invitation must still be reachable after restart, independent of age.
    const bool index = job->offer && (!complete(job->state) || job->receiptPending);
    if ((index && !job->offerIndexed && !m_store.put("pending-offer",job->id,{{"id",job->id}},job->peer,job->created)) ||
        !m_store.put("task", job->id, job->toJson(), job->peer, job->created)) {
        if (job->stop) job->stop->store(true);
        job->state = "failed"; job->active = false; job->error = m_store.lastError();
        fail(job->error);
    } else if (index != job->offerIndexed) {
        if (!index) m_store.erase("pending-offer",job->id);
        job->offerIndexed = index;
    }
    if (!m_render.isActive()) m_render.start();
}
void Desk::restoreJobs() {
    auto rows = m_store.list("task",{},40);
    QSet<QString> included, indexed;
    for (const auto &v : std::as_const(rows)) included.insert(v["id"].toString());
    for (const auto &v : m_store.list("pending-offer",{},-1)) {
        const auto id = v["id"].toString();
        if (!isId(id)) continue;
        indexed.insert(id);
        if (!included.contains(id)) rows.append(m_store.get("task",id));
    }
    for (const auto &v : std::as_const(rows)) {
        const auto job = Job::fromJson(v);
        if (!job || m_tasks.contains(job->id)) continue;
        job->offerIndexed = indexed.contains(job->id);
        if (job->offer && job->parked() && job->direction == "upload") {
            // Re-read the encrypted snapshot and current consent, never a
            // cached authorization or the in-memory peer state.
            job->state = "uploading";
        } else if ((job->direction=="upload" && runningState(job->state)) ||
                   (job->offer && job->direction=="download" && (runningState(job->state) || job->parked()))) {
            job->state="paused";
            m_store.put("task",job->id,job->toJson(),job->peer,job->created);
        }
        m_tasks.insert(job->id, job);
        m_order.append(job->id);
    }
    renderTransfers(); renderMessages();
}
bool Desk::startUpload(const QString &peer, const QString &path, const QString &kind, bool standalone) {
    const auto reject = [this](const QString &reason) { fail(reason); return false; };
    if (!m_authenticated || (standalone ? peer != m_deviceId : !validPeer(peer)))
        return reject(QStringLiteral("请选择接收设备。"));
    if (!m_driveReady) return reject(m_driveStatus.isEmpty() ? QStringLiteral("云盘密钥同步中，请稍后再试。") : m_driveStatus);
    const QFileInfo source(path);
    if (!Files::safeSource(path)) return reject(QStringLiteral("无法读取该项目，链接及特殊文件不受支持。"));
    auto job = std::make_shared<Job>();
    job->id = newId(); job->message = standalone ? job->id : newId(); job->peer = peer; job->direction = "upload";
    job->drive = standalone; job->sender = m_deviceId; job->recipient = peer;
    job->offer = !standalone && m_transferOffers;
    job->state = "uploading"; job->source = source.absoluteFilePath(); job->name = source.fileName();
    job->kind = kind.isEmpty() ? Files::fileKind(path, source.isDir()) : kind;
    job->size = source.isFile() ? source.size() : 0;
    job->created = QDateTime::currentSecsSinceEpoch();
    QJsonObject card{{"id", job->message}, {"mine", true}, {"peer", peer}, {"type", job->kind},
        {"text", ""}, {"created", job->created}, {"time", displayTime(job->created)}, {"state", job->state},
        {"fileName", job->name}, {"size", job->size}, {"transferId", job->id}, {"localPath", ""},
        {"replyTo", ""}, {"replyText", ""}, {"read", false}, {"retracted", false}};
    if (!standalone && !saveMessage(card)) return reject(m_store.lastError());
    m_tasks.insert(job->id, job);
    m_order.prepend(job->id);
    persist(job);
    schedule();
    return job->state!="failed";
}
void Desk::download(const QString &messageId) {
    const auto card = m_store.get("message", messageId);
    const auto peer = card["peer"].toString(), id = card["transferId"].toString();
    if (!validPeer(peer) || !isId(id) || card["retracted"].toBool() || card["state"] == "deleted")
        return fail(QStringLiteral("此附件不可下载。"));
    const auto previous = m_tasks.value(id);
    if (previous && previous->message == messageId) {
        if (previous->active || previous->parked() || (previous->direction == "upload" && !complete(previous->state))) return;
        if (previous->direction == "download" && (previous->state == "paused" || previous->state == "failed"))
            return resumeTransfer(id);
        if (previous->state == "saved" && QFileInfo::exists(previous->localPath)) return revealFile(messageId);
    }
    const auto manifest = m_store.get("detail", messageId);
    if (manifest["id"] != id) return fail(QStringLiteral("加密附件清单缺失，请重新同步。"));
    auto job = std::make_shared<Job>();
    job->id = id; job->message = messageId; job->peer = peer;
    job->state = "downloading"; job->direction = "download"; job->kind = card["type"].toString();
    const bool mine = card["mine"].toBool();
    job->sender = card["sender"].toString(mine ? m_deviceId : peer);
    job->recipient = card["recipient"].toString(mine ? peer : m_deviceId);
    job->offer = m_transferOffers || card.contains("offerStage");
    job->announced = card.contains("offerStage");
    job->destination = m_downloadDir; job->name = card["fileName"].toString();
    job->size = card["size"].toInteger(); job->created = QDateTime::currentSecsSinceEpoch();
    m_tasks.insert(id, job); m_order.removeAll(id); m_order.prepend(id);
    persist(job); schedule();
}
void Desk::schedule() {
    if (!m_authenticated) return;
    int slotsLeft = 2;
    for (const auto &task : std::as_const(m_tasks)) if (task->active) --slotsLeft;
    for (auto i = m_order.crbegin(); i != m_order.crend() && slotsLeft > 0; ++i) {
        const auto task = m_tasks.value(*i);
        if (!task || task->active || task->waiting || !runningState(task->state) || !jobAllowed(task)) continue;
        --slotsLeft;
        startTask(task);
    }
}
void Desk::startTask(const Task &job) {
    job->smallFallback = false;
    job->active = true; job->error.clear(); job->next = 0;
    job->blocks = 0; job->deferredFailure.clear(); job->waiting = false;
    job->stop = std::make_shared<std::atomic_bool>(false);
    const auto stop = job->stop;
    if (!job->manifest.entries.isEmpty()) return routeTask(job);
    const bool upload = job->direction == "upload";
    const auto stored = upload ? m_store.get("snapshot", job->id) : m_store.get(job->drive ? "drive-detail" : "detail", job->message);
    worker([stored, upload, source = job->source, id = job->id, stop] {
        if (!stored.isEmpty()) return Files::parse(stored, upload);
        if (upload) return Files::scan(source, id, stop);
        return Result<Files::Manifest>::fail(QStringLiteral("未找到附件密钥。"));
    }, [this, job, stop, upload, fresh = stored.isEmpty()](Result<Files::Manifest> result) {
        if (!current(job, stop)) return;
        if (!result) return transferError(job, result.error);
        if (result.value.id != job->id || result.value.name != job->name ||
            (upload && result.value.chunkHashes.size() != result.value.count()))
            return transferError(job, QStringLiteral("附件快照与任务不匹配。"));
        job->manifest = std::move(result.value);
        job->size = job->manifest.size;
        if (upload && fresh) {
            if (!m_store.put("snapshot", job->id, job->manifest.toJson(true), job->peer))
                return transferError(job, m_store.lastError());
            if (!job->drive) {
                auto card = m_store.get("message", job->message);
                card["size"] = job->size;
                if (!saveMessage(card)) return transferError(job, m_store.lastError());
            }
        }
        persist(job);
        if (current(job, stop)) routeTask(job);
    });
}
void Desk::handshake(const Task &job) {
    const bool upload = job->direction == "upload";
    const auto stop = job->stop;
    auto receive = [this, job, stop, upload](Response response) {
        if (!current(job, stop)) return;
        if (!response.ok()) {
            if (upload && job->offer && response.status == 409 && !job->reserved &&
                response.json["error"].toString().contains("quota")) {
                job->canCloud=false; job->active=false; job->state="waiting";
                persist(job); schedule(); return;
            }
            quotaError(response); return transferError(job, response.error, response.retryable());
        }
        const auto info = response.json;
        const auto state = info["state"].toString();
        const auto card = upload || job->drive ? QJsonObject{} : m_store.get("message", job->message);
        const bool mine = upload || card["mine"].toBool();
        // A synced message retains the original transfer endpoints. A sibling
        // can use its own archive grant, never the original device's RTC vote.
        const auto from = job->drive ? job->sender : card["sender"].toString(mine ? m_deviceId : job->peer);
        const auto to = job->drive ? job->recipient : card["recipient"].toString(mine ? job->peer : m_deviceId);
        if (!upload && !job->drive && (card["transferId"] != job->id || card["peer"] != job->peer ||
            card["retracted"].toBool() || (mine ? to : from) != job->peer || !isId(from) || !isId(to)))
            return transferError(job, QStringLiteral("原消息与下载任务不匹配。"));
        if (info["id"] != job->id || info["size"].toInteger(-1) != job->size ||
            info["chunk_size"].toInteger() != Files::chunkSize || info["chunks"].toInt(-1) != job->manifest.count() ||
            info["from"] != from || info["to"] != to ||
            (job->offer && info["message_id"] != job->message) ||
            (state != "committed" && !(upload && state == "uploading")))
            return transferError(job, QStringLiteral("核心的文件记录与本机清单不一致，或文件已删除。"));
        job->received.clear(); job->done = 0; job->next = 0;
        job->committed = state == "committed";
        job->reserved = upload && !job->committed;
        if (upload) {
            if (job->committed) { job->done = job->size; return finishUpload(job); }
            for (const auto &v : info["received"].toArray()) {
                const auto index = v.toInt(-1);
                if (index < 0 || index >= job->manifest.count() || job->received.contains(index)) continue;
                job->received.insert(index);
                job->done += job->manifest.chunkBytes(index);
            }
            job->speedBase = job->done; job->watch.start();
            nextChunk(job);
        } else receiveBlocks(job);
    };
    if (upload)
        m_api.post("/transfers", {{"id", job->id}, {"to", job->peer}, {"size", job->size}}, std::move(receive));
    else
        m_api.get(transferPath(job->id), std::move(receive));
}
void Desk::receiveBlocks(const Task &job) {
    const auto stop = job->stop;
    const auto cache = cachePath(job->id);
    job->received.clear(); job->done = 0; job->next = 0;
    worker([manifest = job->manifest, cache, stop] { return Files::available(manifest, cache, stop); },
                [this, job, stop](Result<QList<int>> ready) {
                if (!current(job, stop)) return;
                if (!ready) return transferError(job, ready.error);
                for (int index : std::as_const(ready.value)) {
                    job->received.insert(index);
                    job->done += job->manifest.chunkBytes(index);
                }
                const QStorageInfo disk(m_profilePath);
                if (disk.isValid() && disk.bytesAvailable() >= 0 && disk.bytesAvailable() < job->size - job->done)
                    return transferError(job, QStringLiteral("本机加密缓存空间不足，清理后可以续传。"));
                job->speedBase = job->done; job->watch.start();
#ifdef PADESK_HAS_RTC
                if (!job->drive && (!job->offer || job->direct) &&
                    job->recipient == m_deviceId && job->received.size() < job->manifest.count())
                    m_relay->prepare(*job);
#endif
                nextChunk(job);
            });
}
void Desk::nextChunk(const Task &job) {
    if (!current(job, job->stop) || !job->deferredFailure.isEmpty()) return;
    // Two independent blocks overlap network I/O, encryption and disk. A
    // live remote session has priority over bulk traffic on shared uplinks.
    const int window = !job->direct && m_remote->state() == "idle" ? 2 : 1;
    if (job->blocks >= window) return;
    const auto stop = job->stop;
    while (job->received.contains(job->next)) ++job->next;
    const int index = job->next;
    const bool upload = job->direction == "upload";
    if (index >= job->manifest.count()) {
        if (job->blocks != 0) return;
        if (upload) {
            m_api.post(transferPath(job->id) + "/commit", {}, [this, job, stop](Response response) {
                if (!current(job, stop)) return;
                if (!response.ok()) return transferError(job, response.error, response.retryable());
                if (response.json["state"] != "committed" || response.json["id"] != job->id)
                    return transferError(job, QStringLiteral("尚未收到核心的完整托管确认。"));
                job->committed = true; job->reserved = false; persist(job); finishUpload(job);
            });
        } else finishDownload(job);
        return;
    }
    ++job->blocks;
    ++job->next;
    const QString chunkPath = transferPath(job->id) + "/chunks/" + QString::number(index);
    auto advance = [this, job, stop, index] {
        if (!current(job, stop)) return;
        --job->blocks;
        job->received.insert(index);
        job->done += job->manifest.chunkBytes(index);
        if (!job->deferredFailure.isEmpty()) {
            if (job->blocks == 0) transferError(job, job->deferredFailure, job->deferredRetry);
            return;
        }
        job->retries = 0;
        const qint64 elapsed = job->watch.elapsed();
        if (elapsed >= 250) {
            const auto rate = 1000.0 * double(job->done - job->speedBase) / double(elapsed);
            job->speed = job->speed == 0 ? rate : job->speed * 0.6 + rate * 0.4;
            job->speedBase = job->done;
            job->watch.restart();
        }
        // Authoritative progress is the server bitmap or locally authenticated chunk files.
        if ((index + 1) % 8 == 0 || job->done == job->size) persist(job);
        if (!m_render.isActive()) m_render.start();
        nextChunk(job);
    };
    if (upload) {
        worker([manifest = job->manifest, source = job->source, index, stop] {
            auto result = Files::readEncrypted(manifest, source, index, stop);
            const auto hash = result ? sha256(result.value).toHex() : QByteArray{};
            return std::make_pair(std::move(result), hash);
        }, [this, job, stop, advance, chunkPath, index](const auto &result) {
            if (!current(job, stop)) return;
            if (!result.first) return transferError(job, result.first.error);
            m_api.fetchChunk("PUT", chunkPath, result.first.value, result.second,
                [this, job, stop, advance, index, box=result.first.value, sha=result.second](Response response) {
                  archiveResult(job, stop, index, std::move(response), box, sha, [this, job, stop, advance](Response r) {
                    if (!current(job, stop)) return;
                    if (!r.ok()) { quotaError(r); return transferError(job, r.error, r.retryable() || (r.status == 409 && job->retries < 3 && !r.json["error"].toString().contains("quota"))); }
                    advance();
                  });
                });
        });
    } else {
        downloadChunk(job, stop, index, advance, false);
    }
    if (job->blocks > 0 && job->blocks < window && job->next < job->manifest.count())
        nextChunk(job);
}

void Desk::archiveResult(const Task &job, const Files::Stop &stop, int index, Response response,
                         const QByteArray &box, const QByteArray &sha, Api::Callback done) {
    if (!current(job,stop)) return;
    // Switch only on a transport outage, never a server refusal, invalid frame,
    // digest failure or an ambiguous PUT. The fallback has no offset/range API.
    if (!response.noRtcRoute || response.status != 0 || !m_smallFileEnabled || job->smallFallback ||
        index != 0 || job->size <= 0 || job->size > 2000000 || job->manifest.size != job->size ||
        job->manifest.id != job->id || job->manifest.count() != 1 || job->manifest.entries.isEmpty() ||
        (job->direction == "upload" ? box.size() != job->size + 40 || !job->reserved :
                                      !box.isEmpty() || !job->committed) || videoSource(*job))
        return done(std::move(response));
    job->smallFallback = true;
    renderTransfers();
    if (!current(job,stop)) return;
    m_api.fallbackFile(job->id,job->size,box,sha,std::move(done));
}

void Desk::downloadChunk(const Task &job, const Files::Stop &stop, int index,
                         std::function<void()> advance, bool archiveOnly) {
    if (!current(job, stop)) return;
    auto handle = [this, job, stop, advance, index](Response response, bool direct) {
        if (!current(job, stop)) return;
        if (!response.ok()) {
            if (direct && job->offer) {
                if (response.status == 0 && response.noRtcRoute) return directFailure(job);
                return transferError(job, response.error.isEmpty() ? QStringLiteral("直连授权或文件校验失败。") : response.error);
            }
            if (direct) return downloadChunk(job, stop, index, advance, true);
            return transferError(job, response.error, response.retryable());
        }
        worker([manifest = job->manifest, cache = cachePath(job->id), index,
                box = std::move(response.data), hash = response.sha] {
            return Files::saveChunk(manifest, cache, index, box, hash);
        }, [this, job, stop, advance, index, direct](const QString &error) {
            if (!current(job, stop)) return;
            if (!error.isEmpty()) {
#ifdef PADESK_HAS_RTC
                if (direct) m_relay->stopDownload(job->id);
#endif
                return transferError(job, error);
            }
            if (direct) job->directBytes += job->manifest.chunkBytes(index);
            advance();
        });
    };
#ifdef PADESK_HAS_RTC
    // Single-block attachments have no later block on which to switch routes.
    // Give a consented peer a short head start. Large files overlap startup
    // with archive I/O and keep the second route available for recovery.
    auto peer = [handle](Response r) { handle(std::move(r), true); };
    if (job->direct && m_relay->fetch(*job,index,peer,7000)) return;
    if (!job->offer && !archiveOnly && (job->done > 0 || job->manifest.count()==1) &&
        m_relay->fetch(*job,index,peer,job->manifest.count()==1 ? 700 : 0)) return;
#else
    Q_UNUSED(archiveOnly);
#endif
    if (job->direct) return directFailure(job);
    const auto path = transferPath(job->id) + "/chunks/" + QString::number(index);
    m_api.fetchChunk("GET", path, {}, {}, [=, this](Response response) {
        if (!current(job, stop)) return;
        auto archive = [this,job,stop,index,handle](Response r) {
            archiveResult(job,stop,index,std::move(r),{},{},[handle](Response answer) { handle(std::move(answer),false); });
        };
#ifdef PADESK_HAS_RTC
        if (!job->offer && !response.ok() && response.status != 401 && response.status != 403 && (response.noRtcRoute || response.retryable()) &&
            m_relay->fetch(*job,index,[handle,response,archive](Response direct) mutable {
                if (direct.ok()) handle(std::move(direct),true);
                else if (direct.noRtcRoute && direct.status==0) archive(std::move(response));
                else handle(std::move(direct),false);
            },4000)) return;
#endif
        archive(std::move(response));
    });
}
void Desk::finishUpload(const Task &job) {
    if (!current(job, job->stop) || !job->committed) return;
    publishDriveEntry(job);
}
void Desk::submitChatAttachment(const Task &job) {
#ifdef PADESK_HAS_RTC
    if (!job->offer) m_relay->remember(*job);
#endif
    const auto wire = m_store.get("outbox", job->message);
    if (!wire.isEmpty()) return submitMessage(job->message);
    const QJsonObject payload{{"v", 1}, {"id", job->message}, {"from", m_deviceId},
        {"to", job->peer}, {"kind", job->kind}, {"text", ""}, {"attachment", job->manifest.toJson()}};
    if (!enqueue(payload)) transferError(job, m_errorText);
}
void Desk::finishDownload(const Task &job) {
#ifdef PADESK_HAS_RTC
    m_relay->stopDownload(job->id);
#endif
    const auto stop = job->stop;
    const auto cache = cachePath(job->id);
    worker([manifest = job->manifest, cache, destination = job->destination, stop] {
        return Files::publish(manifest, cache, destination, stop);
    }, [this, job, cache, stop](Result<QString> result) {
        if (!current(job, stop)) return;
        if (!result) return transferError(job, result.error);
        job->state = "saved"; job->localPath = result.value; job->active = false; job->speed = 0;
        job->direct = false;
        job->receiptPending = job->offer && job->recipient == m_deviceId && !job->delivered;
        auto card = job->drive ? m_store.get("drive-card", job->id) : m_store.get("message", job->message);
        if (!card.isEmpty()) {
            card["localPath"] = result.value; card["state"] = "saved";
            if (job->drive) { saveDriveCard(card); renderLibrary(); m_store.erase("drive-detail", job->id); }
            else saveMessage(card);
        }
        persist(job);
        if (job->receiptPending) acknowledgeOffer(job);
        const int count = job->manifest.count();
        job->manifest = {};
        worker([cache, count] { Files::cleanCache(cache, count); return true; }, [](bool) {});
        schedule();
    });
}

void Desk::transferError(const Task &job, const QString &error, bool retry) {
    if (!job || m_tasks.value(job->id) != job || !job->active) return;
    // Drain other requests before re-reading the server bitmap. In
    // particular never race a retry against our own in-flight PUT.
    if (job->blocks > 1) {
        --job->blocks;
        job->deferredFailure = error.isEmpty() ? QStringLiteral("文件传输中断。") : error;
        job->deferredRetry = retry;
        return;
    }
    job->blocks = 0;
    if (!job->deferredFailure.isEmpty()) retry = retry && job->deferredRetry;
    job->error = error; job->speed = 0;
    const auto stop = job->stop;
    if (retry && jobAllowed(job)) {
        // On an ambiguous PUT result always re-read the server bitmap. Re-encrypting a
        // previously accepted chunk would create a fresh nonce and a conflicting hash.
        job->retries = qMin(7, job->retries + 1);
        const int seconds = qMin(60, 1 << (job->retries - 1));
        const int delay = seconds * 1000 + int(QRandomGenerator::global()->bounded(300u));
        job->error = QStringLiteral("等待网络，%1 秒后重试").arg(seconds);
        job->active = false;
        job->waiting = true;
        job->manifest = {};
        QTimer::singleShot(delay, this, [this, job, stop, epoch = m_epoch] {
            if (epoch != m_epoch || !stop || stop->load() || job->stop != stop ||
                m_tasks.value(job->id) != job || !job->waiting) return;
            job->waiting = false;
            schedule();
        });
        persist(job);
        QTimer::singleShot(0, this, &Desk::schedule);
        return;
    }
    if (stop) stop->store(true);
    job->state = "failed"; job->active = false; job->manifest = {};
    persist(job); fail(error);
    QTimer::singleShot(0, this, &Desk::schedule);
}
void Desk::pauseTransfer(const QString &id) {
    const auto job = m_tasks.value(id);
    if (!job || (!runningState(job->state) && !job->parked()) ||
        (!job->offer && m_sending.contains(job->message))) return;
    if (job->stop) job->stop->store(true);
#ifdef PADESK_HAS_RTC
    m_relay->withdrawn(job->message);
#endif
    job->checking = false; job->direct = false; job->immediate = false;
    job->waiting = false;
    job->active = false; job->state = "paused"; job->speed = 0;
    job->manifest = {};
    persist(job); schedule();
}
void Desk::resumeTransfer(const QString &id) {
    const auto job = m_tasks.value(id);
    if (!job || job->active || !jobAllowed(job) || (job->state != "failed" && job->state != "paused")) return;
    clearError();
    job->retries = 0;
    job->state = job->direction == "upload" ? "uploading" : "downloading";
    job->error.clear();
    persist(job); schedule();
}
void Desk::cancelTransfer(const QString &id) {
    const auto job = m_tasks.value(id);
    if (!job || !isId(id) || complete(job->state) || m_sending.contains(job->message)) return;
    if (job->stop) job->stop->store(true);
#ifdef PADESK_HAS_RTC
    m_relay->withdrawn(job->message);
#endif
    job->checking = false; job->direct = false;
    job->waiting = false;
    job->state = "canceled"; job->active = false; job->speed = 0; job->error.clear();
    m_store.erase("outbox", job->message);
    m_store.erase("snapshot", job->id);
    m_store.erase("pending-entry", job->id);
    m_store.erase("drive-detail", job->id);
    if (job->direction == "upload") {
        auto canceled = [this, job](Response r) {
            if (!r.ok() && r.status != 404) {
                job->error = QStringLiteral("本机任务已取消，核心占用需要重新清理。");
                persist(job);
                fail(job->error);
            }
            refreshLibrary();
        };
        if (job->offer && !job->reserved && !job->committed)
            m_api.post(transferPath(id)+"/offer/cancel", {}, std::move(canceled));
        else m_api.remove(transferPath(id), std::move(canceled));
    } else {
        if (job->offer && job->recipient == m_deviceId && !job->committed && !job->delivered)
            m_api.post(transferPath(id)+"/offer/decline", {}, [](Response){});
        const auto cache = cachePath(id);
        const auto count = static_cast<int>((job->size + Files::chunkSize - 1) / Files::chunkSize);
        worker([cache, count] { Files::cleanCache(cache, count); return true; }, [](bool) {});
        // Canceling a local download must not revoke the sender's hosted copy.
        m_tasks.remove(id); m_order.removeAll(id); m_store.erase("task", id);
        m_store.erase("pending-offer",id);
        renderTransfers(); renderMessages(); schedule();
        return;
    }
    job->manifest = {};
    persist(job); schedule();
}
void Desk::deleteHosted(const QString &id) {
    if (isId(id)) deleteHostedBatch({id});
}
void Desk::renderTransfers() {
    QVariantList rows;
    for (const auto &id : std::as_const(m_order)) {
        const auto job = m_tasks.value(id);
        if (!job) continue;
        QVariantMap row{{"id", id}, {"messageId", job->message}, {"deviceId", job->peer},
            {"deviceName", job->drive ? QStringLiteral("私人云盘") : m_peers.value(job->peer)["name"].toString()}, {"direction", job->direction},
            {"fileName", job->name}, {"size", job->size}, {"sizeText", Files::prettySize(job->size)},
            {"done", job->done}, {"doneText", Files::prettySize(job->done)}, {"state", job->state},
            {"directBytes", job->directBytes}, {"smallFallback",job->smallFallback},
            {"offer",job->offer}, {"offerKnown",job->offerKnown}, {"canCloud",job->canCloud}, {"peerOnline",job->peerOnline},
            {"delivered",job->delivered}, {"direct",job->direct},
            {"progress", job->size > 0 ? double(job->done) / double(job->size) : (complete(job->state) ? 1.0 : 0.0)},
            {"error", job->error}, {"time", displayTime(job->created)}, {"localPath", job->localPath},
            {"speedText", job->speed > 0 ? Files::prettySize(qint64(job->speed)) + "/s" : QString{}},
            {"type", job->kind}, {"thumbnailUrl", m_thumbnails.value(job->message)}};
        rows.append(row);
    }
    if (rows != m_transfers) { m_transfers = std::move(rows); emit transfersChanged(); }
}
} // namespace PaDesk
