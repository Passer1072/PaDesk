#include "peerrelay.h"
#include "filelink.h"
#include "desk.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QQueue>

namespace PaDesk::Network {
namespace {
constexpr qint64 memoryBudget = 32LL * 1024 * 1024;
constexpr qint64 sourceTtl = 30LL * 60 * 1000;
constexpr int maxSessions = 4;
constexpr int maxSignals = 640;
constexpr int refusalGraceMs = 1200;
constexpr auto capability = "files-direct-v1";
} // namespace

struct PeerRelay::Session {
    FileLink *transport = nullptr;
    QString id, tid, mid, peer, scope;
    bool requester = false, sending = false, ending = false, awaitingEnd = false;
    bool history = false, received = false;
    QByteArray partial;
    qsizetype total = 0;
    QSet<QString> requestedIds;
    Files::Stop canceled = std::make_shared<std::atomic_bool>(false);
    QQueue<QJsonObject> outgoing;
    Api::Callback reply;
    int requested = -1;
    qint64 queuedSize = 0;
};

PeerRelay::PeerRelay(Desk *desk) : QObject(desk), m_desk(desk) {
    m_clock.start();
    connect(desk, &Desk::signalReceived, this, &PeerRelay::receive);
    connect(desk, &Desk::devicesChanged, this, &PeerRelay::validate);
    connect(&desk->m_api, &Api::sessionReset, this, &PeerRelay::clear);
    connect(&m_expire, &QTimer::timeout, this, &PeerRelay::validate);
    m_expire.start(30000);
}
PeerRelay::~PeerRelay() { clear(); }

void PeerRelay::clear() {
    m_siblings.clear(); m_thread.clear(); m_gaps.clear(); m_retryAfter = 0;
    const auto links = m_sessions.values();
    for (const auto &link : links) {
        link->reply = {};
        close(link);
    }
    m_seen.clear();
    m_sources.clear();
}

bool PeerRelay::allowed(const QString &peer, bool history, const QString &scope) const {
    if (!m_desk->validPeer(peer)) return false;
    const auto row = m_desk->m_peers.value(peer);
    if (history) return !row["pending"].toBool() && row["mine"].toBool() &&
        row["ownerId"].toString()==m_desk->m_accountId && m_desk->m_authenticated &&
        m_desk->m_online && m_desk->m_driveReady && m_desk->m_historyReady &&
        row["capabilities"].toList().contains("history-direct-v1");
    if (!scope.isEmpty()) {
        const auto job = m_desk->m_tasks.value(scope);
        if (!job || !job->offer || !job->announced || job->delivered || !job->stop || job->stop->load() ||
            job->peer != peer || job->drive || job->manifest.id != scope || !m_desk->jobAllowed(job) ||
            row["pending"].toBool() || !row["capabilities"].toList().contains(capability)) return false;
        // The sender's event can trail the first frame. Require a live
        // GET /direct before opening the connection and before each block.
        if (job->direction == "upload") return job->sender == m_desk->m_deviceId && job->recipient == peer &&
            (job->state == "waiting" || job->state == "direct") && !job->committed && !job->reserved;
        return job->sender == peer && job->recipient == m_desk->m_deviceId &&
            job->active && job->direct && job->state == "downloading";
    }
    return !row["pending"].toBool() && row["directAllowed"].toBool() &&
           row["capabilities"].toList().contains(capability);
}
bool PeerRelay::allowed(const Link &link) const {
    if (!allowed(link->peer,link->history,link->scope)) return false;
    const auto job = m_desk->m_tasks.value(link->tid);
    if (link->scope.isEmpty()) return !job || !job->offer;
    return job && job->message == link->mid && job->id == link->scope;
}
PeerRelay::Source PeerRelay::source(const QString &tid) const {
    const auto job = m_desk->m_tasks.value(tid);
    if (!job || !job->offer) return m_sources.value(tid);
    if (job->direction != "upload" || !allowed(job->peer,false,tid)) return {};
    return {job->peer,job->message,job->source,job->manifest,m_clock.elapsed()+sourceTtl,0};
}
bool PeerRelay::active(const Link &link) const {
    return link && !link->canceled->load() && m_sessions.value(link->id) == link;
}

void PeerRelay::validate() {
    const auto now = m_clock.elapsed();
    m_seen.removeIf([now](auto it) { return it.value() <= now; });
    m_sources.removeIf([this, now](auto it) {
        const auto &source = it.value();
        return source.expires <= now || !m_desk->validPeer(source.peer) ||
               m_desk->m_deleted.contains(it.key());
    });
    const auto links = m_sessions.values();
    for (const auto &link : links)
        if (!allowed(link) || (!link->requester && !link->history && this->source(link->tid).message != link->mid)) close(link,false);
}

void PeerRelay::remember(const Job &job) {
    if (job.drive || !job.committed || job.direction != "upload" ||
        job.sender != m_desk->m_deviceId || job.recipient != job.peer ||
        !m_desk->validPeer(job.peer) ||
        job.source.isEmpty() || job.manifest.id != job.id || job.manifest.size <= 0 ||
        job.manifest.count() != job.manifest.chunkHashes.size() || !isId(job.message)) return;
    qint64 cost = 1024 + 96LL * job.manifest.count();
    for (const auto &entry : job.manifest.entries)
        cost += 256 + 2LL * (entry.path.size() + entry.output.size());
    if (cost > memoryBudget) return;
    m_sources.remove(job.id);
    qint64 total = cost;
    for (const auto &item : std::as_const(m_sources)) total += item.cost;
    while ((total > memoryBudget || m_sources.size() >= 16) && !m_sources.isEmpty()) {
        auto oldest = m_sources.begin();
        for (auto it = m_sources.begin(); it != m_sources.end(); ++it)
            if (it->expires < oldest->expires) oldest = it;
        total -= oldest->cost;
        m_sources.erase(oldest);
    }
    m_sources.insert(job.id, {job.peer,job.message,job.source,job.manifest,
                              m_clock.elapsed() + sourceTtl,cost});
    validate();
}

PeerRelay::Link PeerRelay::make(bool requester, const QString &sid, const QString &tid,
                                const QString &mid, const QString &peer) {
    const bool history = tid.isEmpty() && mid.isEmpty();
    const auto job = m_desk->m_tasks.value(tid);
    const auto scope = job && job->offer ? tid : QString{};
    if (!isId(sid) || (!history && (!isId(tid) || !isId(mid))) || !allowed(peer,history,scope) ||
        (!scope.isEmpty() && (job->message != mid || requester != (job->direction == "download"))) ||
        m_sessions.contains(sid) || m_sessions.size() >= maxSessions) return {};
    const auto host = QUrl(m_desk->m_serverUrl).host();
    auto link = std::make_shared<Session>();
    link->id = sid;
    link->tid = tid;
    link->mid = mid;
    link->peer = peer;
    link->requester = requester;
    link->history = history;
    link->scope = scope;
    auto *transport = new FileLink(requester, host == "127.0.0.1" || host == "::1", this, history);
    link->transport = transport;
    m_sessions.insert(sid,link);
    connect(transport,&FileLink::failed,this,[this,link] {
        if (!active(link)) return;
        if (link->transport->invalidFrame()) return close(link,false);
        if (link->scope.isEmpty()) return close(link);
        if (!allowed(link)) return close(link,false);
        if (link->ending && link->sending) return; // Let the ordered refusal finish posting.
        if (!link->requester) return close(link);
        // Older senders close SCTP as soon as PaCore accepts their refusal.
        // Preserve the scoped session and callback for a late authenticated end.
        if (link->awaitingEnd) return;
        link->awaitingEnd = true;
        QTimer::singleShot(refusalGraceMs,this,[this,link] {
            if (!active(link)) return;
            link->awaitingEnd = false;
            close(link,allowed(link));
        });
    });
    if (history) {
        connect(transport,&FileLink::historyFrame,this,[this,link](const QByteArray &frame) { historyFrame(link,frame); });
        if (requester) connect(transport,&FileLink::connected,this,[this,link] {
            if (!active(link) || !allowed(link->peer,true) || m_gaps.isEmpty() ||
                m_thread != m_desk->m_selectedDeviceId) return close(link);
            const auto ids = m_gaps.keys();
            link->requestedIds = QSet<QString>(ids.begin(),ids.end());
            link->transport->sendHistory({compact({{"v",1},{"sid",link->id},{"ids",QJsonArray::fromStringList(ids)}})});
        });
    }
    connect(transport,&FileLink::localSignal,this,
            [this,link](const QString &kind,const QJsonObject &data) { send(link,kind,data); });
    connect(transport,&FileLink::requested,this,[this,link](int index) { supply(link,index); });
    if (requester && !history) connect(transport,&FileLink::connected,this,[this,link] {
        if (!active(link) || !link->reply || !link->queuedSize) return;
        const auto size=std::exchange(link->queuedSize,0);
        if (!allowed(link) || !link->transport->request(link->requested,size)) close(link);
    });
    connect(transport,&FileLink::received,this,[this,link](int index,const QByteArray &box,
                                                           const QByteArray &digest) {
        if (!active(link)) return;
        if (!allowed(link) || !link->reply || link->requested != index) return close(link);
        auto done = std::exchange(link->reply,{});
        link->requested = -1;
        done({200,box,digest,{},{}});
    });
    // Include waiting for sender-side authorization in the setup deadline.
    QTimer::singleShot(7000,transport,[this,link] {
        if (active(link) && !link->ending && !link->awaitingEnd && !link->transport->ready()) close(link);
    });
    return link;
}
void PeerRelay::deny(const Link &link) {
    if (!active(link) || link->ending) return;
    if (link->scope.isEmpty() || link->requester || !allowed(link)) return close(link,false);
    link->ending = true;
    // Preserve order with earlier ICE frames. The receiver treats a scoped
    // authenticated end as a refusal and never changes route on this signal.
    send(link,"end",{});
    // A POST acknowledgement is not receipt by the peer. Let it close SCTP
    // first after processing end, with a hard cap if it has gone away.
    QTimer::singleShot(refusalGraceMs,this,[this,link] { if (active(link)) close(link,false); });
}
void PeerRelay::close(const Link &link,bool network) {
    if (!active(link)) return;
    link->canceled->store(true);
    m_sessions.remove(link->id);
    auto *transport = std::exchange(link->transport,nullptr);
    transport->close();
    transport->deleteLater();
    if (link->requester && link->history && !m_siblings.isEmpty() && !m_gaps.isEmpty())
        QTimer::singleShot(200,this,&PeerRelay::recoverNext);
    auto done = std::exchange(link->reply,{});
    if (done) {
        Response fallback;
        fallback.noRtcRoute = network;
        if (!network) fallback.status = 403;
        done(std::move(fallback));
    }
}

void PeerRelay::stopDownload(const QString &tid) {
    const auto links = m_sessions.values();
    for (const auto &link : links) if (link->requester && link->tid == tid) close(link,false);
}
void PeerRelay::withdrawn(const QString &mid) {
    m_sources.removeIf([&mid](auto it) { return it.value().message == mid; });
    const auto links = m_sessions.values();
    for (const auto &link : links) if (link->mid == mid) close(link,false);
}

void PeerRelay::prepare(const Job &job) {
    if (job.direction != "download" || (job.offer ? !job.direct : !job.committed) || job.drive ||
        job.manifest.count() < 1 || !allowed(job.peer,false,job.offer ? job.id : QString{}) ||
        !(job.offer ? job.peerOnline : m_desk->m_peers.value(job.peer)["online"].toBool())) return;
    const auto card = m_desk->m_store.get("message",job.message);
    if (card.isEmpty() || card["mine"].toBool() || card["retracted"].toBool() ||
        card["transferId"] != job.id || card["peer"] != job.peer) return;
    for (const auto &existing : std::as_const(m_sessions))
        if (existing->requester && existing->tid == job.id) return;
    const auto link = make(true,newId(),job.id,job.message,job.peer);
    if (link) link->transport->begin();
}

bool PeerRelay::fetch(const Job &job, int index, Api::Callback done, int waitMs) {
    if (job.drive || job.direction != "download" || !allowed(job.peer,false,job.offer ? job.id : QString{})) return false;
    const auto links = m_sessions.values();
    for (const auto &link : links) {
        if (!link->requester || link->tid != job.id || link->mid != job.message ||
            link->peer != job.peer || link->reply) continue;
        if (!link->transport->ready()) {
            if (waitMs<=0 || job.manifest.chunkBytes(index)<=0) return false;
            link->requested=index; link->queuedSize=job.manifest.chunkBytes(index);
            link->reply=std::move(done);
            QTimer::singleShot(waitMs,link->transport,[this,link] {
                if (!active(link) || link->awaitingEnd || !link->queuedSize || !link->reply) return;
                link->queuedSize=0; link->requested=-1;
                auto callback=std::exchange(link->reply,{});
                Response fallback; fallback.noRtcRoute=true;
                callback(std::move(fallback));
            });
            return true;
        }
        if (!link->transport->request(index,job.manifest.chunkBytes(index))) {
            close(link);
            return false;
        }
        link->requested = index;
        link->reply = std::move(done);
        return true;
    }
    return false;
}

void PeerRelay::send(const Link &link, const QString &type, QJsonObject detail) {
    if (!active(link) || (link->ending && type != "end") || link->awaitingEnd) return;
    if (!allowed(link) || link->outgoing.size() >= 8) return close(link);
    const auto id = newId();
    detail["v"] = 1;
    detail["id"] = id;
    detail["kind"] = link->history ? "history" : "files";
    detail["from"] = m_desk->m_deviceId;
    detail["to"] = link->peer;
    detail["sid"] = link->id;
    if (!link->history) { detail["mid"] = link->mid; detail["tid"] = link->tid; }
    detail["t"] = type;
    detail["at"] = QDateTime::currentSecsSinceEpoch();
    const auto box = m_desk->m_identity.seal(detail,m_desk->m_keys.value(link->peer));
    if (!box || box.value.size() > 110000) return close(link);
    link->outgoing.enqueue({{"id",id},{"to",link->peer},{"kind",detail["kind"]},
                            {"payload",QString::fromLatin1(box.value)}});
    if (!link->scope.isEmpty()) link->outgoing.last()["transfer_id"] = link->scope;
    dispatch(link);
}

void PeerRelay::dispatch(const Link &link) {
    if (!active(link) || link->sending || link->outgoing.isEmpty()) return;
    if (!allowed(link)) return close(link,false);
    link->sending = true;
    // Ordered POSTs keep the offer ahead of candidates even over HTTP/2.
    m_desk->m_api.post("/sessions",link->outgoing.dequeue(),[this,link](Response result) {
        if (!active(link)) return;
        link->sending = false;
        if (!result.ok()) {
            if (link->awaitingEnd && result.retryable()) return;
            return close(link,result.retryable());
        }
        if (link->awaitingEnd) return;
        dispatch(link);
    });
}

void PeerRelay::receive(const QJsonObject &event) {
    const auto peer = event["peer"].toString(), id = event["id"].toString();
    if (!isId(id) || !m_desk->validPeer(peer) || m_seen.contains(id)) return;
    if (event["signal"].isObject()) {
        process(event["signal"].toObject(),id,peer);
    } else {
        m_desk->m_api.get("/sessions/" + id,[this,peer,id](Response r) {
            if (r.ok()) process(r.json,id,peer);
        });
    }
}

void PeerRelay::process(const QJsonObject &envelope, const QString &id, const QString &peer) {
    const bool history = envelope["kind"]=="history";
    const auto scope = envelope["transfer_id"].toString();
    if ((!history && envelope["kind"] != "files") || envelope["id"] != id || envelope["from"] != peer ||
        envelope["to"] != m_desk->m_deviceId || !allowed(peer,history,scope) ||
        (!scope.isEmpty() && (history || !isId(scope))) ||
        m_seen.contains(id) || m_seen.size() >= maxSignals) return;
    const auto result = m_desk->m_identity.openFileSignal(envelope,m_desk->m_keys.value(peer));
    if (!result) return;
    const auto &msg = result.value;
    const auto at = msg["at"].toInteger(), now = QDateTime::currentSecsSinceEpoch();
    if (at < now - 45 || at > now + 15) return;
    const auto sid = msg["sid"].toString(), mid = msg["mid"].toString(), tid = msg["tid"].toString();
    const auto job = m_desk->m_tasks.value(tid);
    if (scope != (job && job->offer ? tid : QString{}) || (!scope.isEmpty() && job->message != mid)) return;
    const auto type = msg["t"].toString();
    m_seen.insert(id,m_clock.elapsed()+125000);
    if (type == "offer") {
        const auto src = source(tid);
        if ((!history && (src.message.isEmpty() || src.message != mid || src.peer != peer ||
            src.expires <= m_clock.elapsed())) || m_seen.contains(sid) ||
            msg["sdp"].toString().size() > 65536) return;
        for (const auto &current : std::as_const(m_sessions))
            if (!current->requester && current->tid == tid) return;
        m_seen.insert(sid,m_clock.elapsed()+125000);
        const auto link = make(false,sid,tid,mid,peer);
        if (!link) return;
        authorize(link,[link,sdp=msg["sdp"].toString()] {link->transport->begin(sdp);});
        return;
    }
    const auto link = m_sessions.value(sid);
    if (!active(link) || link->peer != peer || link->mid != mid || link->tid != tid || link->scope != scope) return;
    if ((link->awaitingEnd || link->ending) && type != "end") return;
    if (type == "ice") link->transport->candidates(msg);
    else if (type == "answer" && link->requester) link->transport->answer(msg["sdp"].toString());
    else if (type == "end") close(link,link->scope.isEmpty());
}

void PeerRelay::authorize(const Link &link, std::function<void()> accepted) {
    if (!active(link)) return;
    if (link->history) {
        if (!allowed(link->peer,true)) return close(link);
        return m_desk->m_api.get("/history/peer/"+link->peer,[this,link,accepted=std::move(accepted)](Response r) {
            if (!active(link)) return;
            if (!r.ok() || !r.json["ok"].toBool() || !allowed(link->peer,true)) return close(link);
            accepted();
        });
    }
    if (link->requester || !allowed(link)) return close(link);
    const auto path = "/transfers/" + link->tid + "/direct?message=" + link->mid + "&peer=" + link->peer;
    m_desk->m_api.get(path,[this,link,accepted=std::move(accepted)](Response r) {
        if (!active(link)) return;
        const auto src = source(link->tid);
        if (!r.ok() || !allowed(link) || src.message.isEmpty() ||
            src.peer != link->peer || src.message != link->mid || src.expires <= m_clock.elapsed() ||
            r.json["id"] != link->tid || r.json["message_id"] != link->mid ||
            r.json["from"] != m_desk->m_deviceId || r.json["to"] != link->peer ||
            r.json["size"].toInteger(-1) != src.manifest.size) {
            if (r.retryable()) return close(link);
            return deny(link);
        }
        accepted();
    });
}

void PeerRelay::recover(const QJsonArray &missing) {
    if (missing.isEmpty() || missing.size()>40 || !m_desk->m_historyReady) return;
    QHash<QString,QJsonObject> gaps;
    for (const auto &item : missing) {
        const auto row = item.toObject();
        const auto id = row["id"].toString();
        if (!isId(id) || row["available"] != false || row["retracted"] != false ||
            !m_desk->m_store.get("hidden",id).isEmpty()) continue;
        gaps.insert(id,row);
    }
    if (gaps.isEmpty()) return;
    if (m_thread==m_desk->m_selectedDeviceId && m_gaps==gaps && m_retryAfter>m_clock.elapsed()) return;
    m_siblings.clear();
    const auto activeLinks = m_sessions.values();
    for (const auto &link : activeLinks) if (link->history && link->requester) close(link);
    m_thread = m_desk->m_selectedDeviceId;
    m_gaps = std::move(gaps);
    for (auto it=m_desk->m_peers.cbegin(); it!=m_desk->m_peers.cend(); ++it)
        if (allowed(it.key(),true) && it->value("online").toBool()) m_siblings.append(it.key());
    m_retryAfter = m_siblings.isEmpty() ? 0 : m_clock.elapsed()+30000;
    recoverNext();
}
void PeerRelay::recoverNext() {
    if (m_thread!=m_desk->m_selectedDeviceId || m_gaps.isEmpty()) return;
    for (const auto &current : std::as_const(m_sessions)) if (current->history && current->requester) return;
    while (!m_siblings.isEmpty()) {
        const auto peer = m_siblings.takeFirst();
        const auto link = make(true,newId(),{},{},peer);
        if (link) return authorize(link,[link] { link->transport->begin(); });
    }
}
void PeerRelay::historyFrame(const Link &link, const QByteArray &frame) {
    if (!active(link) || !allowed(link->peer,true) || !link->history || frame.isEmpty()) return close(link);
    constexpr qsizetype recordLimit=8*1024*1024, pageLimit=16*1024*1024, fragment=16383;
    if (!link->requester) {
        if (std::exchange(link->received,true)) return close(link);
        const auto req = QJsonDocument::fromJson(frame).object();
        const auto ids = req["ids"].toArray();
        if (req.size()!=3 || req["v"]!=1 || req["sid"]!=link->id || ids.isEmpty() || ids.size()>40)
            return close(link);
        for (const auto &value : ids) {
            const auto id = value.toString();
            if (!isId(id) || link->requestedIds.contains(id)) return close(link);
            link->requestedIds.insert(id);
        }
        return authorize(link,[this,link] {
            QList<QByteArray> frames;
            for (const auto &id : std::as_const(link->requestedIds)) {
                const auto saved = m_desk->localRecord(id);
                if (saved.isEmpty()) continue;
                const auto record = compact(saved);
                if (record.size()>recordLimit || record.size()+link->total>pageLimit) continue;
                link->total+=record.size();
                for (qsizetype pos=0;pos<record.size();pos+=fragment)
                    frames.append(QByteArray(1,pos+fragment>=record.size() ? '\x02':'\x01') + record.mid(pos,fragment));
            }
            frames.append(QByteArray(1,'\x03'));
            link->transport->sendHistory(std::move(frames));
        });
    }
    const auto type = frame.at(0);
    if (m_thread!=m_desk->m_selectedDeviceId || type==3) return close(link);
    if ((type!=1 && type!=2) || frame.size()<2 || link->partial.size()+frame.size()-1>recordLimit ||
        link->total+frame.size()-1>pageLimit) return close(link);
    link->total+=frame.size()-1;
    link->partial.append(frame.constData()+1,frame.size()-1);
    if (type!=2) return;
    const auto row = QJsonDocument::fromJson(link->partial).object();
    wipe(link->partial);
    const auto id = row["id"].toString();
    if (!link->requestedIds.remove(id) || !m_gaps.contains(id) ||
        !m_desk->mergeRecord(row,m_gaps.value(id))) return close(link);
    m_gaps.remove(id);
    m_desk->m_render.start();
}

void PeerRelay::supply(const Link &link, int index) {
    if (!active(link) || link->ending) return;
    authorize(link,[this,link,index] {
        const auto source = this->source(link->tid);
        if (index < 0 || index >= source.manifest.count()) return deny(link);
        m_desk->worker([source,index,stop=link->canceled] {
            auto value = Files::readEncrypted(source.manifest,source.path,index,stop);
            auto digest = value ? sha256(value.value).toHex() : QByteArray{};
            return std::make_pair(std::move(value),std::move(digest));
        },[this,link,index](const auto &result) {
            if (!active(link)) return;
            if (!result.first || !allowed(link) || this->source(link->tid).message != link->mid)
                return deny(link);
            link->transport->reply(index,result.first.value,result.second);
        });
    });
}

} // namespace PaDesk::Network
