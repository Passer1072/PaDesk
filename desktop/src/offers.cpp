#include "desk.h"
#ifdef PADESK_HAS_RTC
#include "network/peerrelay.h"
#endif

namespace PaDesk {
namespace {
QString offerPath(const QString &id) { return "/transfers/" + id + "/offer"; }
const auto invalid = QStringLiteral("文件邀请与原始消息不匹配。");
const auto onlyDirect = QStringLiteral("直连未建立，云盘空间不足。请在双方在线时重试。");

bool matches(const QJsonObject &o, const Job &j) {
    const auto stage = o["stage"].toString();
    static const QSet<QString> stages{"waiting","accepted","cloud_requested","uploading","cloud",
                                      "received","declined","cancelled","deleted"};
    return stages.contains(stage) && o["id"] == j.id && o["message_id"] == j.message &&
        o["from"] == j.sender && o["to"] == j.recipient && o["size"].toInteger(-1) == j.size &&
        o["accepted"].isBool() && o["delivered"].isBool() && o["direct"].isBool() &&
        o["can_cloud"].isBool() && o["peer_online"].isBool() &&
        (!o["direct"].toBool() || (stage == "accepted" && !o["delivered"].toBool() && o["accepted"].toBool()));
}
} // namespace

// The encrypted outbox is the only place from which a new card is sent.
// Existing offers (including lost responses) are queried before any retry.
void Desk::routeTask(const Task &job) {
    if (!job->offer || job->drive) return handshake(job);
    if (job->direction == "upload" && !job->announced && m_store.get("outbox",job->message).isEmpty())
        return submitChatAttachment(job);
    offerRequest(job);
}

void Desk::offerRequest(const Task &job, const QString &action) {
    if (!job || !job->offer || job->drive || job->checking || (!job->active && !job->parked()) ||
        !jobAllowed(job) || m_tasks.value(job->id) != job || !job->stop || job->stop->load()) return;
    const auto stop = job->stop;
    job->checking = true;
    auto done = [this,job,stop,action](Response r) {
        if (m_tasks.value(job->id) != job || job->stop != stop || stop->load()) return;
        job->checking = false;
        if (!jobAllowed(job) || (!job->active && !job->parked())) return;
        const bool upload = job->direction == "upload";
        if (!r.ok()) {
            job->immediate = false;
            if (r.status == 404 && action.isEmpty() && !job->announced && job->active) {
                if (upload) return submitChatAttachment(job);
                job->offer = false;
                return handshake(job); // legacy committed attachment
            }
            if (r.status == 409 && action == "cloud" && r.json["error"].toString().contains("quota")) {
                job->canCloud = false;
                if (!upload) return transferError(job,onlyDirect);
                job->active = false;
                job->state = "waiting";
                persist(job); schedule(); return;
            }
            if (job->parked() && r.retryable()) {
                if (action == "cloud") fail(QStringLiteral("暂时无法请求云端发送，可稍后重试。"));
                return; // bounded poll, never re-publish
            }
            if (!job->active) job->active = true;
            return transferError(job,r.error,r.retryable());
        }
        if (!matches(r.json,*job)) {
            if (!job->active) job->active = true;
            return transferError(job, invalid);
        }
        if (!job->announced && upload) {
            if (m_store.get("message",job->message)["seq"].toInteger() == 0) fetchMessage(job->message);
            m_store.erase("outbox",job->message);
        }
        job->announced = true;
        const auto stage = r.json["stage"].toString();
        if (upload && std::exchange(job->immediate,false) && stage == "waiting" && r.json["can_cloud"].toBool())
            return offerRequest(job,"cloud");
        if (!upload && job->recipient == m_deviceId && action.isEmpty() && job->active &&
            stage != "deleted" && stage != "declined" && stage != "cancelled")
            return offerRequest(job,"accept");
        if (action == "accept" && !r.json["accepted"].toBool()) return transferError(job,invalid);
        applyOffer(job,r.json);
    };
    if (action.isEmpty()) m_api.get(offerPath(job->id),std::move(done));
    else m_api.post(offerPath(job->id)+"/"+action,{},std::move(done));
}

void Desk::applyOffer(const Task &job,const QJsonObject &o) {
    const auto stage = o["stage"].toString();
    const bool upload = job->direction == "upload";
    const auto before = job->state;
    const bool previousCloud = job->canCloud, previousOnline = job->peerOnline;
    const bool known = std::exchange(job->offerKnown,true);
    job->delivered = o["delivered"].toBool();
    job->canCloud = o["can_cloud"].toBool();
    job->peerOnline = o["peer_online"].toBool();
    job->direct = o["direct"].toBool();
    if (stage == "deleted" || stage == "declined" || stage == "cancelled") {
        if (job->stop) job->stop->store(true);
        job->state = stage == "cancelled" ? "canceled" : stage;
        job->active = false; job->manifest = {}; job->speed = 0;
#ifdef PADESK_HAS_RTC
        m_relay->withdrawn(job->message);
#endif
        m_store.erase("snapshot",job->id);
        m_store.erase("pending-entry",job->id);
        persist(job); schedule(); return;
    }
    const bool allocated = stage == "uploading" || stage == "cloud";
    if (upload) {
        if (stage == "cloud_requested" || allocated) {
#ifdef PADESK_HAS_RTC
            m_relay->withdrawn(job->message);
#endif
            if (!job->active) {
                job->state = "uploading"; persist(job); schedule(); return;
            }
            return handshake(job);
        }
        if (job->canCloud && (!job->peerOnline || job->delivered))
            return offerRequest(job,"cloud");
        if (job->delivered) {
            job->state = "delivered"; job->done = job->size; job->manifest = {};
            m_store.erase("snapshot",job->id);
        } else job->state = job->direct ? "direct" : "waiting";
    } else {
        const bool original = job->recipient == m_deviceId && job->sender == job->peer;
        if (stage == "cloud" || (job->direct && original)) {
            if (!job->active) {
                job->state = "downloading"; persist(job); schedule(); return;
            }
            if (stage == "cloud") return handshake(job);
            if (!job->peerOnline && job->size > 0) return directFailure(job);
            return receiveBlocks(job);
        }
        if (!original || stage == "received" || stage == "waiting") {
            job->active = true;
            return transferError(job,QStringLiteral("此文件尚未归档，请在原接收设备上接收。"));
        }
        job->state = "cloudWait";
    }
    // A parked offer must not occupy an upload slot while its owner waits.
    job->active = false; job->speed = 0;
    if (!known || before != job->state || previousCloud != job->canCloud || previousOnline != job->peerOnline)
        persist(job);
    if (before != job->state) schedule();
}

void Desk::directFailure(const Task &job) {
    if (!job->direct || !job->offer || !current(job,job->stop)) return;
    job->direct = false; job->blocks = 0;
#ifdef PADESK_HAS_RTC
    m_relay->stopDownload(job->id);
#endif
    if (!job->canCloud) return transferError(job,onlyDirect);
    offerRequest(job,"cloud");
}

void Desk::acknowledgeOffer(const Task &job) {
    if (job->checking || !job->receiptPending || !job->offer || job->state != "saved" ||
        job->direction != "download" || job->recipient != m_deviceId || !jobAllowed(job)) return;
    job->checking = true;
    m_api.post(offerPath(job->id)+"/received",{},[this,job](Response r) {
        if (m_tasks.value(job->id) != job) return;
        job->checking = false;
        if (!r.ok() && r.retryable()) return;
        job->receiptPending = false;
        job->delivered = r.ok() && matches(r.json,*job) && r.json["delivered"].toBool();
        persist(job);
    });
}

void Desk::pollOffers() {
    if (!m_authenticated || !m_online || m_order.isEmpty()) return;
    int budget = 12;
    for (int n=0; n < m_order.size() && budget; ++n) {
        if (m_offerCursor >= m_order.size()) m_offerCursor = 0;
        const auto job = m_tasks.value(m_order.at(m_offerCursor++));
        if (!job || !job->offer || job->checking) continue;
        if (job->receiptPending) acknowledgeOffer(job);
        else if (job->parked()) offerRequest(job);
        else continue;
        --budget;
    }
}

void Desk::offerEvent(const QString &id,const QString &peer) {
    const auto job = m_tasks.value(id);
    if (job && job->peer == peer && job->offer && job->parked()) {
        offerRequest(job);
    } else if (job && job->peer == peer && job->offer && job->state == "hosted" &&
               !job->checking && !job->delivered && job->direction == "upload") {
        job->checking = true;
        m_api.get(offerPath(id),[this,job](Response r) {
            if (m_tasks.value(job->id) != job) return;
            job->checking = false;
            if (job->state != "hosted" || !r.ok() || !matches(r.json,*job) ||
                !r.json["delivered"].toBool()) return;
            job->delivered = true;
            persist(job);
        });
    } else if (peer == m_selectedDeviceId && !job) {
        // Refresh visible cards only. Never create a receive task from an event.
        for (const auto &card : std::as_const(m_window)) {
            if (card["transferId"] == id && m_fetching.size() < 8) {
                fetchMessage(card["id"].toString()); break;
            }
        }
    }
}

void Desk::sendImmediately(const QString &id) {
    const auto job = m_tasks.value(id);
    if (!job || !job->offer || !job->announced || job->direction != "upload" ||
        job->state != "waiting" || job->delivered || !job->canCloud) return;
    if (job->checking) { job->immediate = true; return; }
    offerRequest(job,"cloud");
}
void Desk::declineAttachment(const QString &mid) {
    const auto card = m_store.get("message",mid);
    const auto id = card["transferId"].toString();
    if (!isId(id) || card["recipient"] != m_deviceId || !validPeer(card["sender"].toString()) ||
        card["retracted"].toBool() || m_tasks.contains(id) || card["offerStage"] != "waiting") return;
    m_api.post(offerPath(id)+"/decline",{},[this,id,mid](Response r) {
        if (!r.ok()) return fail(r.error);
        if (r.json["id"] == id && r.json["message_id"] == mid && r.json["stage"] == "declined")
            fetchMessage(mid);
    });
}
} // namespace PaDesk
