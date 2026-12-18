#include "peerrelay.h"
#include "filelink.h"
#include "desk.h"

#include <QDateTime>
#include <QQueue>

namespace PaDesk::Network {
namespace {
constexpr qint64 memoryBudget = 32LL * 1024 * 1024;
constexpr qint64 sourceTtl = 30LL * 60 * 1000;
constexpr int maxSessions = 4;
constexpr int maxSignals = 640;
constexpr auto capability = "files-direct-v1";
} // namespace

struct PeerRelay::Session {
    FileLink *transport = nullptr;
    QString id, tid, mid, peer;
    bool requester = false, sending = false;
    Files::Stop canceled = std::make_shared<std::atomic_bool>(false);
    QQueue<QJsonObject> outgoing;
    Api::Callback reply;
    int requested = -1;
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
    const auto links = m_sessions.values();
    for (const auto &link : links) {
        link->reply = {};
        close(link);
    }
    m_seen.clear();
    m_sources.clear();
}

bool PeerRelay::allowed(const QString &peer) const {
    if (!m_desk->validPeer(peer)) return false;
    const auto row = m_desk->m_peers.value(peer);
    return !row["pending"].toBool() && row["directAllowed"].toBool() &&
           row["capabilities"].toList().contains(capability);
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
               !m_desk->m_peers.value(source.peer)["directAllowed"].toBool() ||
               m_desk->m_deleted.contains(it.key());
    });
    const auto links = m_sessions.values();
    for (const auto &link : links)
        if (!allowed(link->peer) || (!link->requester && !m_sources.contains(link->tid))) close(link);
}

void PeerRelay::remember(const Job &job) {
    if (job.drive || !job.committed || job.direction != "upload" ||
        job.sender != m_desk->m_deviceId || job.recipient != job.peer ||
        !m_desk->validPeer(job.peer) || !m_desk->m_peers.value(job.peer)["directAllowed"].toBool() ||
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
    if (!isId(sid) || !isId(tid) || !isId(mid) || !allowed(peer) ||
        m_sessions.contains(sid) || m_sessions.size() >= maxSessions) return {};
    const auto host = QUrl(m_desk->m_serverUrl).host();
    auto link = std::make_shared<Session>();
    link->id = sid;
    link->tid = tid;
    link->mid = mid;
    link->peer = peer;
    link->requester = requester;
    auto *transport = new FileLink(requester, host == "127.0.0.1" || host == "::1", this);
    link->transport = transport;
    m_sessions.insert(sid,link);
    connect(transport,&FileLink::failed,this,[this,link] { close(link); });
    connect(transport,&FileLink::localSignal,this,
            [this,link](const QString &kind,const QJsonObject &data) { send(link,kind,data); });
    connect(transport,&FileLink::requested,this,[this,link](int index) { supply(link,index); });
    connect(transport,&FileLink::received,this,[this,link](int index,const QByteArray &box,
                                                           const QByteArray &digest) {
        if (!active(link)) return;
        if (!allowed(link->peer) || !link->reply || link->requested != index) return close(link);
        auto done = std::exchange(link->reply,{});
        link->requested = -1;
        done({200,box,digest,{},{}});
    });
    // Include waiting for sender-side authorization in the setup deadline.
    QTimer::singleShot(7000,transport,[this,link] {
        if (active(link) && !link->transport->ready()) close(link);
    });
    return link;
}
void PeerRelay::close(const Link &link) {
    if (!active(link)) return;
    link->canceled->store(true);
    m_sessions.remove(link->id);
    auto *transport = std::exchange(link->transport,nullptr);
    transport->close();
    transport->deleteLater();
    auto done = std::exchange(link->reply,{});
    if (done) {
        Response fallback;
        fallback.noRtcRoute = true;
        done(std::move(fallback));
    }
}

void PeerRelay::stopDownload(const QString &tid) {
    const auto links = m_sessions.values();
    for (const auto &link : links) if (link->requester && link->tid == tid) close(link);
}
void PeerRelay::withdrawn(const QString &mid) {
    m_sources.removeIf([&mid](auto it) { return it.value().message == mid; });
    const auto links = m_sessions.values();
    for (const auto &link : links) if (link->mid == mid) close(link);
}

void PeerRelay::prepare(const Job &job) {
    if (job.direction != "download" || !job.committed || job.drive ||
        job.manifest.count() < 2 || !allowed(job.peer) ||
        !m_desk->m_peers.value(job.peer)["online"].toBool()) return;
    const auto card = m_desk->m_store.get("message",job.message);
    if (card.isEmpty() || card["mine"].toBool() || card["retracted"].toBool() ||
        card["transferId"] != job.id || card["peer"] != job.peer) return;
    for (const auto &existing : std::as_const(m_sessions))
        if (existing->requester && existing->tid == job.id) return;
    const auto link = make(true,newId(),job.id,job.message,job.peer);
    if (link) link->transport->begin();
}

bool PeerRelay::fetch(const Job &job, int index, Api::Callback done) {
    if (job.drive || job.direction != "download" || !allowed(job.peer)) return false;
    const auto links = m_sessions.values();
    for (const auto &link : links) {
        if (!link->requester || link->tid != job.id || link->mid != job.message ||
            link->peer != job.peer || !link->transport->ready() || link->reply) continue;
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
    if (!active(link)) return;
    if (!allowed(link->peer) || link->outgoing.size() >= 8) return close(link);
    const auto id = newId();
    detail["v"] = 1;
    detail["id"] = id;
    detail["kind"] = "files";
    detail["from"] = m_desk->m_deviceId;
    detail["to"] = link->peer;
    detail["sid"] = link->id;
    detail["mid"] = link->mid;
    detail["tid"] = link->tid;
    detail["t"] = type;
    detail["at"] = QDateTime::currentSecsSinceEpoch();
    const auto box = m_desk->m_identity.seal(detail,m_desk->m_keys.value(link->peer));
    if (!box || box.value.size() > 110000) return close(link);
    link->outgoing.enqueue({{"id",id},{"to",link->peer},{"kind","files"},
                            {"payload",QString::fromLatin1(box.value)}});
    dispatch(link);
}

void PeerRelay::dispatch(const Link &link) {
    if (!active(link) || link->sending || link->outgoing.isEmpty()) return;
    if (!allowed(link->peer)) return close(link);
    link->sending = true;
    // Ordered POSTs keep the offer ahead of candidates even over HTTP/2.
    m_desk->m_api.post("/sessions",link->outgoing.dequeue(),[this,link](Response result) {
        if (!active(link)) return;
        link->sending = false;
        if (!result.ok()) return close(link);
        dispatch(link);
    });
}

void PeerRelay::receive(const QJsonObject &event) {
    const auto peer = event["peer"].toString(), id = event["id"].toString();
    if (!isId(id) || !allowed(peer) || m_seen.contains(id)) return;
    if (event["signal"].isObject()) {
        process(event["signal"].toObject(),id,peer);
    } else {
        m_desk->m_api.get("/sessions/" + id,[this,peer,id](Response r) {
            if (r.ok()) process(r.json,id,peer);
        });
    }
}

void PeerRelay::process(const QJsonObject &envelope, const QString &id, const QString &peer) {
    if (envelope["kind"] != "files" || envelope["id"] != id || envelope["from"] != peer ||
        envelope["to"] != m_desk->m_deviceId || !allowed(peer) ||
        m_seen.contains(id) || m_seen.size() >= maxSignals) return;
    const auto result = m_desk->m_identity.openFileSignal(envelope,m_desk->m_keys.value(peer));
    if (!result) return;
    const auto &msg = result.value;
    const auto at = msg["at"].toInteger(), now = QDateTime::currentSecsSinceEpoch();
    if (at < now - 45 || at > now + 15) return;
    const auto sid = msg["sid"].toString(), mid = msg["mid"].toString(), tid = msg["tid"].toString();
    const auto type = msg["t"].toString();
    m_seen.insert(id,m_clock.elapsed()+125000);
    if (type == "offer") {
        const auto src = m_sources.constFind(tid);
        if (src == m_sources.cend() || src->message != mid || src->peer != peer ||
            src->expires <= m_clock.elapsed() || m_seen.contains(sid) ||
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
    if (!active(link) || link->peer != peer || link->mid != mid || link->tid != tid) return;
    if (type == "ice") link->transport->candidates(msg);
    else if (type == "answer" && link->requester) link->transport->answer(msg["sdp"].toString());
    else if (type == "end") close(link);
}

void PeerRelay::authorize(const Link &link, std::function<void()> accepted) {
    if (!active(link)) return;
    if (link->requester || !allowed(link->peer)) return close(link);
    const auto path = "/transfers/" + link->tid + "/direct?message=" + link->mid + "&peer=" + link->peer;
    m_desk->m_api.get(path,[this,link,accepted=std::move(accepted)](Response r) {
        if (!active(link)) return;
        const auto src = m_sources.constFind(link->tid);
        if (!r.ok() || !allowed(link->peer) || src == m_sources.cend() ||
            src->peer != link->peer || src->message != link->mid || src->expires <= m_clock.elapsed() ||
            r.json["id"] != link->tid || r.json["message_id"] != link->mid ||
            r.json["from"] != m_desk->m_deviceId || r.json["to"] != link->peer ||
            r.json["size"].toInteger(-1) != src->manifest.size) return close(link);
        accepted();
    });
}

void PeerRelay::supply(const Link &link, int index) {
    if (!active(link)) return;
    authorize(link,[this,link,index] {
        const auto source = m_sources.value(link->tid);
        if (index < 0 || index >= source.manifest.count()) return close(link);
        m_desk->worker([source,index,stop=link->canceled] {
            auto value = Files::readEncrypted(source.manifest,source.path,index,stop);
            auto digest = value ? sha256(value.value).toHex() : QByteArray{};
            return std::make_pair(std::move(value),std::move(digest));
        },[this,link,index](const auto &result) {
            if (!active(link)) return;
            if (!result.first || !allowed(link->peer) || !m_sources.contains(link->tid))
                return close(link);
            link->transport->reply(index,result.first.value,result.second);
        });
    });
}

} // namespace PaDesk::Network
