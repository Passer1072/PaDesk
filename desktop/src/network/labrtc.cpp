// Operator-only, in-memory origin and destination. Never accept an endpoint
// or ICE server from the command line, environment, or a transfer response.
#include "lab.h"
#include "crypto.h"
#include <QJsonDocument>
#include <rtc/rtc.hpp>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <variant>

namespace PaDesk::Lab {
namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
constexpr qsizetype frame = 16384;
constexpr size_t highWater = 512 * 1024, lowWater = 128 * 1024;

bool match(rtc::Candidate &candidate, const char *address) {
    return candidate.transportType() == rtc::Candidate::TransportType::Udp &&
           (candidate.isResolved() || candidate.resolve(rtc::Candidate::ResolveMode::Simple)) &&
           candidate.address().value_or("") == address && candidate.port().value_or(0) >= 1024;
}
void narrow(rtc::Description &desc, const char *address) {
    const auto fp = desc.fingerprint();
    require(desc.mediaCount() == 1 && desc.hasApplication() && fp &&
            fp->algorithm >= rtc::CertificateFingerprint::Algorithm::Sha256,"sdp-policy");
    auto all = desc.extractCandidates();
    require(all.size() <= 64,"ice-count");
    for (auto &c : all) {
        if (c.type() == rtc::Candidate::Type::Host && match(c,address))
            desc.addCandidate(std::move(c));
    }
    require(!desc.candidates().empty(), address == localAddress ? "ice-local" : "ice-remote");
    desc.endCandidates();
}
} // namespace

struct Rtc::State {
    std::shared_ptr<rtc::PeerConnection> pc;
    std::shared_ptr<rtc::DataChannel> dc;
    std::mutex mutex;
    std::condition_variable cv;
    bool opened = false, gathered = false, failed = false, active = false;
    qsizetype expected = 0;
    QByteArray header, data;
    void signal(bool &flag) {
        std::lock_guard lock(mutex);
        flag = true;
        cv.notify_all();
    }
    void waitFor(bool &flag, std::chrono::seconds timeout, const char *name) {
        std::unique_lock lock(mutex);
        require(cv.wait_for(lock,timeout,[&]{ return flag || failed; }) && flag && !failed,name);
    }
    void receive(rtc::message_variant msg) {
        std::lock_guard lock(mutex);
        if (failed || !active) {
            failed = true;
        } else if (auto *txt = std::get_if<std::string>(&msg)) {
            if (!header.isEmpty() || txt->size()>4096 || txt->empty()) failed=true;
            else header = QByteArray::fromStdString(*txt);
        } else {
            const auto &body = std::get<rtc::binary>(msg);
            if (header.isEmpty() || body.empty() || body.size()>size_t(frame) ||
                body.size() > size_t(expected-data.size())) failed=true;
            else data.append(reinterpret_cast<const char *>(body.data()),qsizetype(body.size()));
        }
        if (failed || (!header.isEmpty() && (data.isEmpty() || data.size()==expected))) cv.notify_all();
    }
    Chunk request(const QString &path,const Chunk &packet,qsizetype wanted) {
        const bool put = !packet.body.isEmpty();
        require((put ? wanted==0 : wanted>0) && wanted<=blockSize+40 &&
                packet.body.size()<=blockSize+40 && dc && dc->isOpen(),"rtc-size");
        {
            std::lock_guard lock(mutex);
            require(!active && !failed,"rtc-closed");
            active = true;
            header.clear();
            data.clear();
            data.reserve(wanted);
            expected = wanted;
        }
        const auto until = Clock::now()+30s;
        const auto json = compact({{"op",put ? "PUT" : "GET"},{"path",path},
                                   {"size",packet.body.size()},{"sha",QString::fromLatin1(packet.digest)}});
        dc->send(json.toStdString());
        for (qsizetype at=0; at < packet.body.size();) {
            while (dc->bufferedAmount() >= highWater) {
                std::unique_lock lock(mutex);
                require(!failed && Clock::now()<until,"rtc-backpressure");
                cv.wait_for(lock,10ms);
            }
            const auto n = std::min(frame,packet.body.size()-at);
            dc->send(reinterpret_cast<const rtc::byte *>(packet.body.constData()+at),size_t(n));
            at += n;
        }
        std::unique_lock lock(mutex);
        require(cv.wait_until(lock,until,[&]{ return failed || !header.isEmpty(); }) && !failed,"rtc-header");
        const auto response = QJsonDocument::fromJson(header).object();
        const auto status = response.value("status").toInt(-1);
        require(status==200 && response.value("size").toInteger(-1)==expected,"rtc-status",status);
        require(cv.wait_until(lock,until,[&]{return failed || data.size()==expected;}) && !failed,"rtc-body");
        active = false;
        return {std::move(data),response.value("sha").toString().toLatin1()};
    }
};

Rtc::Rtc() : m_state(std::make_shared<State>()) {}
Rtc::~Rtc() {
    try {
        if (m_state->dc) m_state->dc->resetCallbacks();
        if (m_state->pc) m_state->pc->resetCallbacks();
        if (m_state->dc) m_state->dc->close();
        if (m_state->pc) m_state->pc->close();
    } catch (...) {}
}

void Rtc::connect(Http &http) {
    auto &state = *m_state;
    std::weak_ptr<State> weak = m_state;
    require(!state.pc,"rtc-already-connected");
    rtc::Configuration cfg;
    cfg.bindAddress = localAddress;
    cfg.disableAutoNegotiation = true;
    cfg.maxMessageSize = size_t(frame);
    require(cfg.iceServers.empty(),"ice-server-policy");
    state.pc = std::make_shared<rtc::PeerConnection>(cfg);
    const auto failed = [weak] { if (auto p = weak.lock()) p->signal(p->failed); };
    state.pc->onStateChange([failed](rtc::PeerConnection::State current) {
        using S = rtc::PeerConnection::State;
        if (current==S::Failed || current==S::Closed) failed();
    });
    state.pc->onGatheringStateChange([weak](rtc::PeerConnection::GatheringState current) {
        if (current == rtc::PeerConnection::GatheringState::Complete)
            if (auto p = weak.lock()) p->signal(p->gathered);
    });
    state.pc->onDataChannel([failed](std::shared_ptr<rtc::DataChannel>) { failed(); });
    state.dc = state.pc->createDataChannel("pacore-files-v1");
    state.dc->setBufferedAmountLowThreshold(lowWater);
    state.dc->onBufferedAmountLow([weak] { if (auto p = weak.lock()) p->cv.notify_all(); });
    state.dc->onOpen([weak] { if (auto p = weak.lock()) p->signal(p->opened); });
    state.dc->onClosed(failed);
    state.dc->onError([failed](const std::string &) { failed(); });
    state.dc->onMessage([weak](rtc::message_variant msg) {
        if (auto p = weak.lock()) p->receive(std::move(msg));
    });
    state.pc->setLocalDescription(rtc::Description::Type::Offer);
    state.waitFor(state.gathered,5s,"ice-gather");
    auto offer = state.pc->localDescription();
    require(offer.has_value(),"sdp-offer");
    narrow(*offer,localAddress);
    auto json = http.post("/rtc/offer",{{"type","offer"},{"sdp",QString::fromStdString(offer->generateSdp())}});
    const auto sdp = json.value("sdp").toString();
    require(json.value("type")=="answer" && !sdp.isEmpty() && sdp.size()<=65536,"sdp-answer");
    rtc::Description answer(sdp.toStdString(),rtc::Description::Type::Answer);
    narrow(answer,peerAddress);
    state.pc->setRemoteDescription(std::move(answer));
    state.waitFor(state.opened,10s,"rtc-handshake");
    rtc::Candidate a,b;
    require(state.pc->getSelectedCandidatePair(&a,&b) && match(a,localAddress) &&
            match(b,peerAddress) && state.dc->maxMessageSize()>=size_t(frame),"selected-pair");
}
void Rtc::put(const QString &path,const Chunk &packet) {
    m_state->request(path,packet,0);
}
Chunk Rtc::get(const QString &path,qsizetype size) {
    return m_state->request(path,{},size);
}
int Rtc::rttMs() const {
    const auto duration = m_state->pc->rtt();
    return duration ? int(duration->count()) : -1;
}
} // namespace PaDesk::Lab
