#include "desk.h"
#ifdef PADESK_HAS_RTC
#include "network/peerrelay.h"
#endif
#include <QBuffer>
#include <QDateTime>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImageReader>
#include <QJsonArray>
#include <QPainter>

namespace PaDesk {
namespace {
QString localTime(qint64 when) {
    const auto point = QDateTime::fromSecsSinceEpoch(when);
    return point.toString(point.date() == QDate::currentDate() ? "HH:mm" : "MM-dd HH:mm");
}
qint64 ordering(const QJsonObject &message) {
    return message["created"].toInteger() * 1000000 + message["seq"].toInteger() % 1000000;
}

// Cloud cleanup erases the attachment key and manifest. Retain only the
// authenticated file digest alongside the local path inside the encrypted
// message row. Never derive trust from the file currently at that path.
constexpr auto imageProof = "_localImageSha256";
void retainImageProof(QJsonObject &card, const Files::Manifest &m) {
    if (card["state"] != "deleted" || card["retracted"].toBool() ||
        card["localPath"].toString().isEmpty() || card["transferId"] != m.id ||
        card["fileName"] != m.name || card["size"].toInteger(-1) != m.size ||
        m.entries.size() != 1 || m.entries.first().dir || m.entries.first().path != m.name ||
        Files::fileKind(m.name, false) != "image") return;
    card[imageProof] = QString::fromLatin1(m.entries.first().hash);
}

// For a local-only picture reconstruct just the fields needed for verification.
// This value has no encryption key and is never used to initiate a transfer.
Files::Manifest imageSource(const QJsonObject &card, const QJsonObject &detail) {
    const auto transfer = card["transferId"].toString();
    if (!isId(transfer) || card["retracted"].toBool()) return {};
    if (!detail.isEmpty()) {
        auto parsed = Files::parse(detail);
        if (parsed && parsed.value.id == transfer) return std::move(parsed.value);
        return {};
    }
    if (card["state"] != "deleted" || card["localPath"].toString().isEmpty()) return {};
    Files::Manifest local;
    local.id = transfer;
    local.name = card["fileName"].toString();
    local.size = card["size"].toInteger(-1);
    const auto hash = card[imageProof].toString().toLatin1();
    if (hash.size() != 64 || QByteArray::fromHex(hash).toHex() != hash ||
        !Files::safeRelativePath(local.name) || local.name.contains('/')) return {};
    local.entries.append(Files::Entry{local.name, {}, local.size, 0, hash, false});
    return local;
}

// Only rasterize a verified local file. QML receives new, bounded JPEG pixels,
// never an attachment's path, an SVG, or its caller-supplied media type.
Result<QString> localImage(const Files::Manifest &manifest, const QString &path, int edge) {
    auto bytes = Files::verifiedImage(path, manifest);
    if (!bytes) return Result<QString>::fail(bytes.error);
    const auto unreadable = Result<QString>::fail(QStringLiteral("此图片格式暂不支持预览。"));
    const auto head = bytes.value.left(12);
    const QByteArray format = head.startsWith(QByteArray::fromHex("89504e470d0a1a0a")) ? "png"
        : head.startsWith(QByteArray::fromHex("ffd8ff")) ? "jpeg"
        : head.startsWith("GIF87a") || head.startsWith("GIF89a") ? "gif"
        : head.startsWith("RIFF") && head.mid(8) == "WEBP" ? "webp"
        : head.startsWith("BM") ? "bmp" : "";
    if (format.isEmpty()) return unreadable;
    QBuffer source(&bytes.value);
    if (!source.open(QIODevice::ReadOnly)) return unreadable;
    QImageReader reader(&source, format);
    reader.setAutoDetectImageFormat(false);
    reader.setAutoTransform(true);
    const auto size = reader.size();
    if (size.isEmpty() || size.width() > 16384 || size.height() > 16384 ||
        qint64(size.width()) * size.height() > 64000000)
        return Result<QString>::fail(QStringLiteral("图片尺寸超出安全预览范围。"));
    if (size.width() > edge || size.height() > edge)
        reader.setScaledSize(size.scaled(edge, edge, Qt::KeepAspectRatio).expandedTo(QSize(1, 1)));
    const auto decoded = reader.read();
    if (decoded.isNull()) return unreadable;
    const auto target = qMax(decoded.width(), decoded.height()) > edge ?
        decoded.size().scaled(edge, edge, Qt::KeepAspectRatio).expandedTo(QSize(1, 1)) : decoded.size();
    QImage raster(target, QImage::Format_RGB32);
    if (raster.isNull()) return unreadable;
    raster.fill(Qt::white);
    {
        QPainter paint(&raster);
        paint.setRenderHint(QPainter::SmoothPixmapTransform);
        paint.drawImage(raster.rect(), decoded);
    }
    QByteArray jpeg;
    QBuffer encoded(&jpeg);
    if (!encoded.open(QIODevice::WriteOnly) || !raster.save(&encoded, "JPEG", edge <= 384 ? 77 : 92))
        return unreadable;
    return {"data:image/jpeg;base64," + QString::fromLatin1(jpeg.toBase64()), {}};
}
} // namespace

void Desk::poll() {
    if (!m_authenticated || m_eventPending || m_feedTimer.isActive() || !m_devicesReady) return;
    if (!m_historyStarted) return conversations();
    m_eventPending = true;
    m_api.get(m_feed.begin(m_cursor), [this](Response response) {
        m_eventPending = false;
        if (!response.ok() || !response.json["events"].isArray()) {
            if (m_authenticated && response.status != 401)
                m_feedTimer.start(m_feed.onError(response.status));
            return;
        }
        const auto events = response.json["events"].toArray();
        bool changed = false, newMessages = false, chats = false, quota = false;
        for (const auto &value : events) {
            const auto event = value.toObject();
            const auto kind = event["type"].toString(), id = event["id"].toString();
            const auto peer = event["peer"].toString();
            if (kind == "device") changed = true;
            else if (kind == "recovery" && m_owner) refreshRecovery();
            else if ((kind == "history" && isId(id)) ||
                     (kind == "history_clear" && id == m_accountId && peer == m_deviceId)) {
                if (!m_historyEvents.isActive()) m_historyEvents.start(180);
                if (kind == "history_clear") queueBackfill();
            }
            else if (kind == "quota" && id == m_deviceId && peer == m_deviceId) quota = true;
            else if (kind == "offer" && isId(id) && isId(peer)) offerEvent(id, peer);
            else if (kind == "signal" && isId(id)) emit signalReceived(event);
            else if (kind == "message") {
                queueBackfill();
                chats = true;
                if (peer == m_selectedDeviceId && !m_window.contains(id)) newMessages = true;
                if (!validPeer(peer)) changed = true;
            } else if ((kind == "read" || kind == "retract") && isId(id)) {
                chats = true;
#ifdef PADESK_HAS_RTC
                if (kind == "retract") m_relay->withdrawn(id);
#endif
                if (m_window.contains(id) || !m_store.get("message", id).isEmpty()) {
                    if (m_fetching.size() < 8) fetchMessage(id);
                    else newMessages = true;
                }
            }
        }
        const qint64 cursor = response.json["cursor"].toInteger();
        if (cursor > m_cursor) {
            m_cursor = cursor;
            if (!m_store.put("profile", "event_cursor", {{"cursor", cursor}})) return fail(m_store.lastError());
        }
        if (changed) fetchDevices();
        if (quota) { refreshLibrary(); queueBackfill(); }
        if (newMessages) sync();
        if (chats) conversations();
        // Return to Qt before re-arming, including when draining a backlog.
        const int delay = m_feed.onSuccess(int(events.size()));
        if (delay >= 0 && m_authenticated) m_feedTimer.start(delay);
    });
}
void Desk::fetchMessage(const QString &id) {
    if (!isId(id) || m_fetching.contains(id) || m_fetching.size() >= 8) return;
    m_fetching.insert(id);
    m_api.get("/messages/" + id + (m_historyReady ? "?history=1" : ""), [this, id](Response answer) {
        m_fetching.remove(id);
        if (answer.ok() && answer.json["id"] == id && ingest(answer.json))
            if (!m_render.isActive()) m_render.start();
    });
}
void Desk::cacheMessage(const QJsonObject &card) {
    if (!card.isEmpty() && card["peer"] == m_selectedDeviceId)
        m_window.insert(card["id"].toString(), card);
}
bool Desk::saveMessage(const QJsonObject &input) {
    auto card = input;
    const auto id = card["id"].toString(), peer = card["peer"].toString();
    if (card["state"] == "deleted" && !card.contains(imageProof) && !card["localPath"].toString().isEmpty() &&
        Files::fileKind(card["fileName"].toString(), card["type"] == "folder") == "image") {
        const auto parsed = Files::parse(m_store.get("detail", id));
        if (parsed) retainImageProof(card, parsed.value);
    }
    if (!isId(id) || !isId(peer) || !m_store.put("message", id, card, peer, ordering(card))) return false;
    cacheMessage(card);
    return true;
}
void Desk::resetHistory() {
    ++m_historyEpoch;
    ++m_imageRequest;
    m_window.clear(); m_visible.clear(); m_search.clear();
    m_thumbnails.clear();
    m_syncPending = m_syncAgain = m_loadingOlderMessages = m_hasMoreMessages = false;
    m_before = 0;
    m_cloudMore = m_localMore = false;
    m_firstIndex = true;
    m_localBefore = 0;
    m_syncLimit = 40;
    if (validPeer(m_selectedDeviceId)) {
        localHistory(false);
        m_hasMoreMessages = m_localMore;
    }
    renderMessages();
    emit paginationChanged();
    emit messagesChanged();
    if (m_historyStarted) sync();
}
bool Desk::localHistory(bool older) {
    const auto peer = m_selectedDeviceId;
    const auto page = older ? m_store.earlier(peer, m_localBefore) : m_store.list("message", peer, 41);
    m_localMore = page.size() > 40;
    for (qsizetype i = 0; i < page.size() && i < 40; ++i) {
        const auto &row = page.at(i);
        const auto id = row["id"].toString();
        m_localBefore = ordering(row);
        if (isId(id) && row["peer"] == peer && m_store.get("hidden", id).isEmpty()) cacheMessage(row);
    }
    return !page.isEmpty();
}
void Desk::syncIndex(bool older) {
    m_syncPending = true;
    m_loadingOlderMessages = older;
    emit paginationChanged();
    const auto peer = m_selectedDeviceId;
    const qint64 before = older ? m_before : 0;
    m_api.get("/history/index?peer=" + peer + "&before=" + QString::number(before) + "&limit=40",
              [this,peer,before,older,epoch=m_historyEpoch](Response r) {
        if (epoch != m_historyEpoch || peer != m_selectedDeviceId) return;
        if (!r.ok() || !m_historyReady) {
            if (older && m_localMore) localHistory(true);
            if (r.status > 0 && !r.ok()) fail(r.error);
            return finishIndex();
        }
        const auto page = r.json["messages"].toArray();
        qint64 last = 0;
        QJsonArray missing, gaps;
        QSet<QString> ids;
        if (!r.json["messages"].isArray() || !r.json["has_more"].isBool() || page.size() > 40) return finishIndex();
        for (const auto &value : page) {
            const auto row = value.toObject();
            const auto id = row["id"].toString();
            const auto seq = row["seq"].toInteger();
            const bool mine = row["from"] == m_deviceId;
            if (seq <= last || (before && seq >= before) || ids.contains(id) || !isId(id) ||
                (mine ? row["to"] != peer : (row["to"] != m_deviceId || row["from"] != peer))) {
                fail(QStringLiteral("聊天索引的设备或顺序校验失败。"));
                return finishIndex();
            }
            last = seq;
            ids.insert(id);
            if (!m_store.get("hidden", id).isEmpty()) continue;
            auto cached = m_store.get("message", id);
            if (row["retracted"].toBool()) {
                ingest(row);
                continue;
            }
            if (cached["retracted"].toBool()) { cacheMessage(cached); continue; }
            if (cached["seq"].toInteger() > 0) {
                if (cached["seq"] != row["seq"] || cached["peer"] != peer || cached["mine"].toBool() != mine ||
                    cached["transferId"].toString() != row["transfer_id"].toString() ||
                    (row.contains("original_from") && cached["sender"].isString() && row["original_from"] != cached["sender"]) ||
                    (row.contains("original_to") && cached["recipient"].isString() && row["original_to"] != cached["recipient"])) continue;
                auto next = cached;
                next.remove("unverified");
                next["archived"] = row["archived"].toBool();
                next["available"] = row["available"].toBool();
                const auto offer = row["offer"].toObject();
                if (offer["id"] == cached["transferId"] && offer["message_id"] == id &&
                    offer["from"] == cached["sender"] && offer["to"] == cached["recipient"])
                    next["offerStage"] = offer["stage"];
                if (row["read_at"].toInteger() > 0) {
                    next["read"] = true;
                    next["readAt"] = row["read_at"];
                }
                if (next != cached) saveMessage(next);
                else cacheMessage(cached);
            } else if (row["available"].toBool()) missing.append(row);
            else gaps.append(row);
        }
        if (older || !m_before || (!page.isEmpty() && page.first().toObject()["seq"].toInteger() < m_before)) {
            m_before = page.isEmpty() ? 0 : page.first().toObject()["seq"].toInteger();
            m_cloudMore = !page.isEmpty() && r.json["has_more"].toBool();
        }
        if (!gaps.isEmpty()) requestSibling(gaps);
        fetchMissing(missing, epoch);
    });
}
void Desk::fetchMissing(const QJsonArray &index, quint64 epoch) {
    if (epoch != m_historyEpoch) return;
    if (index.isEmpty() || !m_historyReady) return finishIndex();
    QJsonArray ids;
    QHash<QString,QJsonObject> expected;
    for (const auto &v : index) {
        const auto row = v.toObject();
        ids.append(row["id"]);
        expected.insert(row["id"].toString(), row);
    }
    m_api.post("/history/fetch", {{"ids", ids}}, [this,expected,epoch](Response r) mutable {
        if (epoch != m_historyEpoch) return;
        const auto page = r.json["messages"].toArray();
        const auto previous = expected.size();
        if (!r.ok() || page.isEmpty() || page.size() > expected.size()) return finishIndex();
        for (const auto &v : page) {
            const auto wire = v.toObject();
            const auto id = wire["id"].toString();
            const auto row = expected.take(id);
            if (row.isEmpty() || row["seq"] != wire["seq"] || row["from"] != wire["from"] ||
                row["to"] != wire["to"] || (!wire["retracted"].toBool() &&
                row["transfer_id"].toString() != wire["transfer_id"].toString())) continue;
            const auto history = wire["history"].toObject();
            if (!wire["retracted"].toBool() &&
                ((row.contains("original_from") && row["original_from"] != (history.isEmpty() ? wire["from"] : history["from"])) ||
                 (row.contains("original_to") && row["original_to"] != (history.isEmpty() ? wire["to"] : history["to"])))) continue;
            if (!ingest(wire)) fail(m_store.lastError());
        }
        QJsonArray rest;
        if (r.json["has_more"].toBool()) for (const auto &row : std::as_const(expected)) rest.append(row);
        if (rest.size() >= previous) return finishIndex();
        fetchMissing(rest, epoch);
    });
}
void Desk::finishIndex() {
    const bool initial = !m_loadingOlderMessages && m_firstIndex && m_before > 0;
    m_syncPending = m_loadingOlderMessages = false;
    if (initial) {
        m_firstIndex = false;
        m_window.clear();
        localHistory(false);
    } else if (!m_window.isEmpty()) {
        for (const auto &row : std::as_const(m_window)) {
            const auto at = ordering(row);
            if (!m_localBefore || at<m_localBefore) m_localBefore = at;
        }
        m_localMore = !m_store.earlier(m_selectedDeviceId,m_localBefore,1).isEmpty();
    }
    m_hasMoreMessages = m_localMore || m_cloudMore;
    renderMessages();
    renderTransfers();
    emit paginationChanged();
    if (m_syncAgain) { m_syncAgain = false; sync(); }
}
void Desk::sync(bool older) {
    if (!m_authenticated || !m_historyStarted || !validPeer(m_selectedDeviceId)) return;
    if (m_syncPending) { if (!older) m_syncAgain = true; return; }
    if (older && !m_hasMoreMessages) return;
    if (older && m_localMore && (!m_online || (m_historyReady && !m_cloudMore))) {
        localHistory(true);
        m_hasMoreMessages = m_localMore || m_cloudMore;
        renderMessages(); emit paginationChanged();
        return;
    }
    if (m_historyReady && m_driveReady) return syncIndex(older);
    if (m_historySync) return;
    if (older && m_before <= 0) return;
    m_syncPending = true;
    m_loadingOlderMessages = older;
    emit paginationChanged();
    const auto peer = m_selectedDeviceId;
    const qint64 before = older ? m_before : 0;
    const auto path = "/messages?peer=" + peer + "&before=" + QString::number(before) +
                      "&limit=" + QString::number(m_syncLimit);
    m_api.get(path, [this, peer, before, older, epoch = m_historyEpoch](Response answer) {
        if (epoch != m_historyEpoch || peer != m_selectedDeviceId) return;
        m_syncPending = m_loadingOlderMessages = false;
        emit paginationChanged();
        if (!answer.ok()) {
            if (answer.status == 413 && m_syncLimit > 1) {
                m_syncLimit = qMax(1, m_syncLimit / 2);
                return sync(older);
            }
            // A network interruption may use only the latest cached window, never a full scan.
            if (m_window.isEmpty() && !older) {
                for (const auto &card : m_store.list("message", peer, 40)) cacheMessage(card);
                renderMessages();
            }
            return fail(answer.error);
        }
        const auto batch = answer.json["messages"].toArray();
        if (batch.size() > m_syncLimit || !answer.json["has_more"].isBool())
            return fail(QStringLiteral("核心未提供有界的聊天分页。"));
        qint64 oldest = 0, last = 0;
        bool overlap = m_before == 0;
        for (const auto &value : batch) {
            const auto wire = value.toObject();
            const auto seq = wire["seq"].toInteger();
            const auto other = wire["from"] == m_deviceId ? wire["to"] : wire["from"];
            if (seq <= last || (before && seq >= before) || other != peer || !isId(wire["id"].toString()))
                return fail(QStringLiteral("核心聊天分页顺序或接收方不正确。"));
            if (!oldest) oldest = seq;
            last = seq;
            overlap |= m_window.contains(wire["id"].toString());
        }
        if (!older && (!overlap || m_firstIndex)) {
            m_firstIndex = false;
            m_window.removeIf([](auto it) { return it.value()["seq"].toInteger() > 0; });
            m_before = 0;
        }
        for (const auto &value : batch) {
            const auto wire = value.toObject();
            if (!ingest(wire)) return fail(m_store.lastError());
        }
        if (older || !m_before || (oldest && oldest < m_before)) {
            m_before = oldest;
            m_hasMoreMessages = oldest > 0 && answer.json["has_more"].toBool();
        }
        if (!batch.isEmpty() && m_peers.contains(peer)) {
            const auto &lastCard = m_window.value(batch.last().toObject()["id"].toString());
            auto &device = m_peers[peer];
            if (!lastCard.isEmpty() && last >= device["order"].toLongLong()) {
                device["lastMessage"] = (lastCard["fileName"].toString().isEmpty() ? lastCard["text"].toString()
                    : QStringLiteral("[附件] ") + lastCard["fileName"].toString()).left(120);
                device["lastTime"] = lastCard["time"].toString();
                device["order"] = last;
                renderDevices();
            }
        }
        renderMessages(); emit paginationChanged();
        if (m_syncAgain) { m_syncAgain = false; sync(); }
    });
}

// Message metadata stays small. Keys and potentially large manifests never cross the QML boundary.
bool Desk::ingest(const QJsonObject &wire, const QJsonObject &verified, bool restore) {
    const auto id = wire["id"].toString(), from = wire["from"].toString(), to = wire["to"].toString();
    const bool mine = from == m_deviceId;
    const auto peer = mine ? to : from;
    if (!isId(id) || (!mine && to != m_deviceId) || !validPeer(peer) ||
        !m_store.get("hidden", id).isEmpty()) return true;
    const auto previous = m_store.get("message", id);
    const bool retracted = wire["retracted"].toBool();
    if (previous["retracted"].toBool() && !retracted) return true;
    if (!previous.isEmpty() && (previous["peer"] != peer || previous["mine"].toBool() != mine)) return true;
    const auto created = wire["created_at"].toInteger();
    const auto transfer = wire["transfer_id"].toString();
    const auto history = wire["history"].toObject();
    const auto sender = history.isEmpty() ? from : history["from"].toString();
    const auto recipient = history.isEmpty() ? to : history["to"].toString();
    if ((!previous.isEmpty() && previous["seq"].toInteger() > 0 &&
         previous["seq"] != wire["seq"]) || wire["seq"].toInteger() < 1) return true;
    QJsonObject message{{"id", id}, {"mine", mine}, {"peer", peer}, {"seq", wire["seq"]},
        {"sender", sender}, {"recipient", recipient},
        {"archived", wire["archived"].toBool()}, {"readAt", wire["read_at"]},
        {"created", created}, {"time", localTime(created)}, {"type", "text"}, {"size", 0},
        {"read", previous["read"].toBool() || wire["read_at"].toInteger() > 0},
        {"retracted", retracted}, {"replyTo", ""}, {"replyText", ""}, {"fileName", ""},
        {"transferId", ""}, {"localPath", ""}, {"state", mine ? "sent" : "received"}};
    if (restore && !wire["indexed"].toBool()) {
        message["unverified"] = true;
        message["imported"] = true;
    }
    if (retracted) {
        message["state"] = "retracted";
        message["text"] = QStringLiteral("消息已撤回");
        const auto job = m_tasks.value(previous["transferId"].toString());
        if (!restore && job && (!mine || job->offer) && job->state != "saved" && job->state != "hosted") {
            if (job->stop) job->stop->store(true);
            job->active = false; job->waiting = false; job->direct = false; job->state = "canceled";
#ifdef PADESK_HAS_RTC
            m_relay->withdrawn(id);
#endif
            if (mine) m_store.erase("snapshot", job->id);
            persist(job); schedule();
        }
        m_store.erase("detail", id);
    } else {
        const auto decrypted = restore ? checkedMessage(verified, wire) :
            history.isEmpty() ? m_identity.open(wire, m_keys.value(peer)) : openHistory(wire);
        if (!decrypted) {
            fail(decrypted.error);
            return true; // Do not let a forged envelope block all subsequent mail.
        }
        const auto payload = decrypted.value;
        const auto kind = payload["kind"].toString();
        message["type"] = kind;
        message["text"] = payload["text"].toString();
        message["replyTo"] = payload["reply_to"].toString();
        message["replyText"] = payload["quote"].toString().left(256);
        if (kind != "text") {
            const auto detail = payload["attachment"].toObject();
            const auto manifest = Files::parse(detail);
            if (!manifest || manifest.value.folder() != (kind == "folder")) {
                fail(QStringLiteral("收到不安全或不完整的文件目录，已拒绝。"));
                return true;
            }
            if (!m_store.put("detail", id, detail, peer)) return false;
            const auto job = m_tasks.value(transfer);
            message["fileName"] = manifest.value.name;
            message["size"] = manifest.value.size;
            message["transferId"] = transfer;
            message["localPath"] = previous["localPath"].toString();
            message["state"] = mine ? "hosted" : "received";
            const auto offer = wire["offer"].toObject();
            if (offer["id"] == transfer && offer["message_id"] == id &&
                offer["from"] == sender && offer["to"] == recipient &&
                offer["size"].toInteger(-1) == manifest.value.size) {
                message["offerStage"] = offer["stage"];
                if (mine && offer["stage"] != "cloud") message["state"] = "waiting";
            } else if (previous.contains("offerStage")) message["offerStage"] = previous["offerStage"];
            if (job && job->message == id && !restore) {
                if (mine && job->offer && job->direction == "upload" && sender == m_deviceId &&
                    recipient == job->peer && !job->announced && job->size == manifest.value.size) {
                    job->announced = true;
                    if (job->state == "uploading" && !job->reserved && !job->committed) {
                        job->localPath = job->source;
                        job->waiting = false;
                        job->active = false;
                        job->state = "waiting";
                        QTimer::singleShot(0, this, [this, job] {
                            if (job->parked()) offerRequest(job);
                            schedule();
                        });
                    }
                    persist(job);
                } else if (!job->offer && mine && job->direction == "upload" && job->state != "deleted") {
                    job->state = "hosted"; job->committed = true; job->active = false;
                    job->done = job->size; job->error.clear(); job->speed = 0;
                    job->localPath = job->source; persist(job);
                    m_store.erase("snapshot", transfer);
                    m_store.erase("pending-entry", transfer);
                    job->manifest = {};
                    QTimer::singleShot(0, this, &Desk::schedule);
                }
                message["state"] = job->state;
                message["localPath"] = job->localPath;
            }
            if (previous["state"] == "deleted" || m_deleted.contains(transfer) || !m_store.get("purged", transfer).isEmpty()) {
                message["state"] = "deleted";
                retainImageProof(message, manifest.value);
                m_store.erase("detail", id);
            }
        }
    }
    if (restore && !wire["indexed"].toBool())
        return m_store.put("message",id,message,peer,ordering(message));
    if (!saveMessage(message)) return false;
    if (mine && history.isEmpty() && !restore) m_store.erase("outbox", id);
    return true;
}

void Desk::renderMessages() {
    QVariantList cards;
    if (validPeer(m_selectedDeviceId)) {
        auto rows = m_window.values();
        std::sort(rows.begin(), rows.end(), [](const QJsonObject &left, const QJsonObject &right) {
            const qint64 a = left["seq"].toInteger(), b = right["seq"].toInteger();
            if (a && b) return a < b;
            if (bool(a) != bool(b)) return a != 0;
            if (left["created"] != right["created"]) return ordering(left) < ordering(right);
            return left["id"].toString() < right["id"].toString();
        });
        const auto needle = m_search.trimmed();
        for (const auto &r : std::as_const(rows)) {
            if (!needle.isEmpty() && !r["text"].toString().contains(needle, Qt::CaseInsensitive) &&
                !r["fileName"].toString().contains(needle, Qt::CaseInsensitive)) continue;
            auto card = r.toVariantMap();
            card.remove(imageProof);
            card["canAccept"] = r["recipient"] == m_deviceId;
            card.remove("sender");
            card.remove("recipient");
            const auto id = r["id"].toString();
            const auto job = m_tasks.value(r["transferId"].toString());
            const auto size = r["size"].toInteger();
            card["sizeText"] = Files::prettySize(size);
            card["progress"] = 0.0;
            card["speedText"] = "";
            card["error"] = "";
            if (job && !job->drive && job->message == id && !r["retracted"].toBool()) {
                card["state"] = job->state;
                card["localPath"] = job->localPath;
                card["progress"] = size ? double(job->done) / double(size) : (job->committed ? 1.0 : 0.0);
                card["speedText"] = job->speed > 0 ? Files::prettySize(qint64(job->speed)) + "/s" : QString{};
                card["error"] = job->error;
            }
            const auto path = card["localPath"].toString();
            if (!path.isEmpty() && !QFileInfo::exists(path)) card["localPath"] = "";
            const bool image = !r["retracted"].toBool() && isId(r["transferId"].toString()) &&
                Files::fileKind(r["fileName"].toString(), r["type"] == "folder") == "image";
            card["thumbnailUrl"] = image ? m_thumbnails.value(id) : QString{};
            if (image) loadThumbnail(id, card["localPath"].toString());
            cards.append(card);
        }
    }
    if (cards != m_messages) { m_messages = std::move(cards); emit messagesChanged(); }
}
void Desk::markVisibleMessages(const QVariantList &ids) {
    m_visible.clear();
    for (const auto &v : ids) {
        const auto id = v.toString();
        if (m_visible.size() >= 40) break;
        if (m_window.contains(id)) m_visible.insert(id);
    }
    markRead();
}
void Desk::markRead() {
    if (!m_authenticated || QGuiApplication::applicationState() != Qt::ApplicationActive ||
        !validPeer(m_selectedDeviceId) || m_visible.isEmpty() || !m_readPending.isEmpty()) return;
    QJsonArray ids;
    for (const auto &id : std::as_const(m_visible)) {
        const auto row = m_window.value(id);
        if (!row.isEmpty() && !row["mine"].toBool() && !row["read"].toBool() && !row["unverified"].toBool() &&
            !row["retracted"].toBool() && row["seq"].toInteger() > 0 && row["peer"] == m_selectedDeviceId) {
            ids.append(id); m_readPending.insert(id);
        }
    }
    if (ids.isEmpty()) return;
    m_api.post("/messages/read", {{"ids", ids}}, [this, ids](Response r) {
        m_readPending.clear();
        if (!r.ok()) return;
        for (const auto &value : ids) {
            auto row = m_store.get("message", value.toString());
            if (row.isEmpty()) continue;
            row["read"] = true; saveMessage(row);
        }
        renderMessages(); conversations(); markRead();
    });
}
void Desk::searchMessages(const QString &needle) {
    m_search = needle; renderMessages();
}
void Desk::saveDraft(const QString &peer, const QString &text, const QString &reply) {
    if (!validPeer(peer) || !m_store.isOpen() || text.size()>1024*1024) return;
    m_drafts.insert(peer,{{"text",text},{"reply",isId(reply) ? reply : QString{}}});
    if (text.isEmpty() && reply.isEmpty()) flushDrafts();
    else m_draftTimer.start(350);
}
void Desk::flushDrafts() {
    m_draftTimer.stop();
    if (!m_store.isOpen()) return;
    const auto drafts=std::exchange(m_drafts,{});
    for (auto it=drafts.cbegin();it!=drafts.cend();++it) {
        const bool empty=it->value("text").toString().isEmpty() && it->value("reply").toString().isEmpty();
        if (!(empty ? m_store.erase("draft",it.key()) : m_store.put("draft",it.key(),it.value(),it.key())))
            fail(m_store.lastError());
    }
}
QVariantMap Desk::localDraft(const QString &peer) const {
    if (!validPeer(peer) || !m_store.isOpen()) return {};
    const auto local = m_drafts.contains(peer) ? m_drafts.value(peer) : m_store.get("draft",peer);
    QVariantMap result{{"text",local["text"].toString()}};
    const auto reply = local["reply"].toString();
    if (isId(reply)) {
        const auto row = m_store.get("message",reply);
        if (row["peer"]==peer && !row["retracted"].toBool())
            result["quoted"]=QVariantMap{{"id",reply},{"body",(row["type"]=="text" ? row["text"] : row["fileName"]).toString().left(256)}};
    }
    return result;
}
void Desk::loadOlderMessages() { sync(true); }

void Desk::loadThumbnail(const QString &id, const QString &path) {
    // A remote thumbnail is not a local copy. Once accepted, prefer the original
    // after checking the hash; the low-resolution hint may be old or absent.
    const auto localKey = "local:" + id;
    if ((m_thumbnails.contains(id) && (path.isEmpty() || m_thumbnails.contains(localKey))) ||
        m_thumbnailPending.contains(id) || m_thumbnailPending.size() >= 3) return;
    const auto card = m_window.value(id);
    const auto transfer = card["transferId"].toString();
    auto detail = m_store.get("detail", id);
    if (detail.isEmpty()) {
        const auto job = m_tasks.value(transfer);
        if (job && job->message == id && job->manifest.id == transfer) detail = job->manifest.toJson();
    }
    if (detail.isEmpty() && (path.isEmpty() || !card.contains(imageProof))) return;
    m_thumbnailPending.insert(id);
    worker([path, card, detail] {
        const auto source = imageSource(card, detail);
        if (source.id.isEmpty()) return QString{};
        if (!path.isEmpty()) {
            auto result = localImage(source, path, 384);
            if (result) return result.value;
        }
        return Files::inlineThumbnail(source);
    }, [this, id, localKey, transfer, path, epoch = m_historyEpoch](QString data) {
        m_thumbnailPending.remove(id);
        const auto row = m_window.value(id);
        if (epoch == m_historyEpoch && row["transferId"] == transfer && !row["retracted"].toBool()) {
            m_thumbnails.insert(id, data);
            if (!path.isEmpty()) m_thumbnails.insert(localKey, {});
        }
        if (!m_render.isActive()) m_render.start();
    });
}
void Desk::requestImagePreview(const QString &id, const QString &ticket) {
    const auto request = ++m_imageRequest;
    const auto card = m_window.value(id);
    const auto transfer = card["transferId"].toString();
    const auto peer = m_selectedDeviceId;
    const auto unavailable = QStringLiteral("图片不可用，请确认本机已保存原图。");
    if (!m_authenticated || !validPeer(peer) || !isId(id) || !isId(transfer) ||
        ticket.isEmpty() || ticket.size() > 96 || card["peer"] != peer || card["retracted"].toBool() ||
        Files::fileKind(card["fileName"].toString(), card["type"] == "folder") != "image")
        return emit imagePreviewReady(id, ticket, {}, unavailable);
    const auto job = m_tasks.value(transfer);
    const bool matching = job && !job->drive && job->message == id && job->peer == peer;
    const auto path = matching ? job->localPath : card["localPath"].toString();
    auto detail = m_store.get("detail", id);
    if (detail.isEmpty() && matching && job->manifest.id == transfer) detail = job->manifest.toJson();
    if (path.isEmpty() || (detail.isEmpty() && !card.contains(imageProof)))
        return emit imagePreviewReady(id, ticket, {}, unavailable);
    worker([card, detail, path, unavailable] {
        const auto source = imageSource(card, detail);
        if (source.id.isEmpty()) return Result<QString>::fail(unavailable);
        return localImage(source, path, 2560);
    }, [this, request, id, ticket, transfer, peer, unavailable](Result<QString> data) {
        if (request != m_imageRequest || m_selectedDeviceId != peer) return;
        const auto current = m_window.value(id);
        if (current["transferId"] != transfer || current["retracted"].toBool() || !validPeer(peer))
            return emit imagePreviewReady(id, ticket, {}, unavailable);
        emit imagePreviewReady(id, ticket, data.value, data.error);
    });
}
bool Desk::sendText(const QString &text) { return textTo(m_selectedDeviceId, text); }
bool Desk::reply(const QString &id, const QString &text) { return textTo(m_selectedDeviceId, text, id); }
bool Desk::textTo(const QString &peer, const QString &text, const QString &replyTo) {
    if (!validPeer(peer)) { fail(QStringLiteral("请选择已授权的接收设备。")); return false; }
    if (text.trimmed().isEmpty()) return false;
    if (text.toUtf8().size() > 1024 * 1024) { fail(QStringLiteral("文字过长，请作为文件发送。")); return false; }
    QJsonObject payload{{"v", 1}, {"id", newId()}, {"from", m_deviceId}, {"to", peer}, {"kind", "text"}, {"text", text}};
    if (!replyTo.isEmpty()) {
        const auto cited = m_store.get("message", replyTo);
        if (cited.isEmpty() || cited["peer"] != peer || cited["retracted"].toBool())
            { fail(QStringLiteral("无法引用该消息。")); return false; }
        payload["reply_to"] = replyTo;
        payload["quote"] = (cited["type"] == "text" ? cited["text"] : cited["fileName"]).toString().left(256);
    }
    if (!enqueue(payload)) return false;
    renderMessages();
    return true;
}
bool Desk::enqueue(const QJsonObject &payload) {
    const auto id = payload["id"].toString(), peer = payload["to"].toString();
    if (!isId(id) || !validPeer(peer)) { fail(QStringLiteral("接收设备已不可用。")); return false; }
    const auto sealed = m_identity.seal(payload, m_keys.value(peer));
    if (!sealed) { fail(sealed.error); return false; }
    QJsonObject wire{{"id", id}, {"to", peer}, {"body", QString::fromLatin1(sealed.value)}};
    const auto transfer = payload["attachment"].toObject()["id"].toString();
    if (!transfer.isEmpty()) wire["transfer_id"] = transfer;
    const auto task = m_tasks.value(transfer);
    if (task && task->offer && task->message == id && task->direction == "upload" && !task->drive) {
        wire["offer_size"] = task->size;
        wire["offer_direct"] = true;
    }
    const auto now = QDateTime::currentSecsSinceEpoch();
    if (!m_store.put("outbox", id, wire, peer, now)) { fail(m_store.lastError()); return false; }
    if (transfer.isEmpty()) {
        QJsonObject card{{"id", id}, {"mine", true}, {"peer", peer}, {"type", "text"},
            {"text", payload["text"]}, {"created", now}, {"time", localTime(now)}, {"state", "sending"},
            {"fileName", ""}, {"size", 0}, {"transferId", ""}, {"localPath", ""},
            {"replyTo", payload["reply_to"].toString()}, {"replyText", payload["quote"].toString()},
            {"read", false}, {"retracted", false}};
        if (!saveMessage(card)) { fail(m_store.lastError()); return false; }
    }
    submitMessage(id);
    return true;
}
void Desk::submitMessage(const QString &id) {
    if (m_sending.contains(id)) return;
    auto wire = m_store.get("outbox", id);
    const auto peer = wire["to"].toString(), transfer = wire["transfer_id"].toString();
    if (wire.isEmpty() || !validPeer(peer)) return;
    m_sending.insert(id);
    attachHistory(wire);
    m_api.post("/messages", wire, [this, id, peer, transfer](Response response) {
        m_sending.remove(id);
        const auto job = m_tasks.value(transfer);
        if (!response.ok() || response.json["id"] != id || response.json["to"] != peer ||
            response.json["from"] != m_deviceId || !ingest(response.json)) {
            const auto error = response.error.isEmpty() ? QStringLiteral("未能验证核心回执。") : response.error;
            if (job) transferError(job, error, response.retryable());
            else {
                auto card = m_store.get("message", id);
                if (!card.isEmpty() && card["seq"].toInteger() == 0) {
                    card["state"] = "failed";
                    saveMessage(card);
                }
                fail(error);
            }
        } else {
            queueBackfill();
            // The immutable delivery ACK intentionally has no account-specific
            // archive state. Fetch the small index once for a burst of sends.
            if (m_historyReady && !m_historyEvents.isActive()) m_historyEvents.start(180);
            conversations();
            if (job) refreshLibrary();
        }
        renderMessages(); renderTransfers();
    });
}
void Desk::restoreOutbox() {
    for (const auto &wire : m_store.list("outbox", {}, 12)) {
        const auto id = wire["id"].toString();
        auto row=m_store.get("message",id);
        if (wire["transfer_id"].toString().isEmpty() && row["state"]=="sending") {
            row["state"]="failed";
            saveMessage(row);
        }
    }
}
void Desk::retryMessage(const QString &id) {
    const auto card = m_store.get("message", id);
    if (card["state"] == "failed" && card["type"] == "text" && card["mine"].toBool()) submitMessage(id);
}
void Desk::forward(const QString &id, const QString &peer) {
    if (!validPeer(peer)) return fail(QStringLiteral("请先选择转发目标。"));
    const auto card = m_store.get("message", id);
    if (card.isEmpty() || card["retracted"].toBool()) return fail(QStringLiteral("该消息已不可转发。"));
    if (card["type"] == "text") { textTo(peer, card["text"].toString()); return; }
    const auto path = card["localPath"].toString();
    if (!Files::safeSource(path)) return fail(QStringLiteral("请先将文件下载到本机。"));
    startUpload(peer, path, card["type"].toString());
}
void Desk::deleteLocal(const QString &id) {
    const auto card = m_store.get("message", id);
    if (card.isEmpty()) return;
    const auto task = m_tasks.value(card["transferId"].toString());
    if (m_sending.contains(id) || (task && (task->active || task->parked()))) return fail(QStringLiteral("传输进行中，请先取消任务。"));
    if (!m_store.put("hidden", id, {{"at", QDateTime::currentSecsSinceEpoch()}})) return fail(m_store.lastError());
    for (const auto *kind : {"outbox", "detail", "message"}) m_store.erase(kind, id);
    m_thumbnails.remove(id); m_thumbnails.remove("local:" + id); m_window.remove(id);
    renderMessages(); conversations();
}
void Desk::retract(const QString &id) {
    if (!isId(id) || !m_store.get("message", id)["mine"].toBool()) return;
    m_api.post("/messages/" + id + "/retract", {}, [this, id](Response r) {
        if (!r.ok()) return fail(r.error);
        fetchMessage(id); conversations();
    });
}
} // namespace PaDesk

