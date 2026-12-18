// Pure packet-level regression. No sockets, PeerConnection, codecs, timers or Qt event loop.
// Only the order and presence of legitimate RTP packets vary between cases.
#include "h264ingress.h"
#include "keyframebudget.h"
#include <rtc/h264rtpdepacketizer.hpp>
#include <rtc/h264rtppacketizer.hpp>
#include <rtc/rtcpreceivingsession.hpp>
#include <rtc/rtp.hpp>
#include <rtc/rtcpnackresponder.hpp>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using Bytes = rtc::binary;
using Byte = rtc::byte;
using Packet = rtc::message_ptr;
using Packets = rtc::message_vector;
constexpr std::uint8_t payloadType = 102;
constexpr std::uint32_t ssrc = 0x13572468U, tick = 1500U, epoch = 90000U;
constexpr auto ignore = [](Packet) {};
constexpr auto separator = rtc::NalUnit::Separator::LongStartSequence;

void check(bool ok, std::string_view reason,
           std::source_location where = std::source_location::current()) {
    if (!ok) throw std::runtime_error(std::string(reason) + " at line " + std::to_string(where.line()));
}

void refreshBudget() {
    PaDesk::KeyframeBudget client, host, delayed;
    check(!client.request(-1, 0), "ignore an invalid clock");
    check(client.request(0, 0) && !client.request(119, 15), "first recovery and minimum spacing");
    check(client.request(120, 5) && client.request(240, 5), "two short recovery attempts");
    check(!client.request(360, 3) && client.request(400, 3), "burst capped");
    check(!client.request(799, 3) && client.request(800, 3), "back to normal budget");
    check(client.request(1000000, 3) && client.request(1000120, 3), "idle refills credits");
    check(delayed.request(0, 600) && !delayed.request(399, 600) && delayed.request(400, 600),
          "slow links wait for feedback");
    check(!delayed.request(610, 180) && delayed.request(620, 180), "track measured RTT");
    check(host.accept(42) && !host.accept(46) && host.accept(150) &&
          host.accept(266) && host.accept(415) && host.accept(810), "arrival-time jitter");
    for (const auto role : {false, true}) {
        PaDesk::KeyframeBudget limiter;
        int sent = 0, previous = -1000;
        for (int t = 0; t <= 60000; ++t) {
            if (!(role ? limiter.accept(t) : limiter.request(t, 10))) continue;
            check(t - previous >= (role ? 90 : 120), "shortest permitted interval");
            previous = t;
            check(++sent <= (role ? 4 : 3) + t / 400, "sustained burst budget");
        }
        check(sent >= 150, "recovery continues under sustained loss");
    }
}

Bytes filler(std::size_t count) {
    // H.264 filler_data_rbsp with a legal stop bit. No image or decoder is involved.
    Bytes bytes{Byte{12}};
    bytes.insert(bytes.end(), count, Byte{0xff});
    bytes.push_back(Byte{0x80});
    return bytes;
}

Bytes annexB(const Bytes &nal) {
    Bytes bytes{Byte{0}, Byte{0}, Byte{0}, Byte{1}};
    bytes.insert(bytes.end(), nal.begin(), nal.end());
    return bytes;
}

Packet rtp(std::uint16_t seq, std::uint32_t timestamp, bool marker, const Bytes &payload) {
    rtc::RtpHeader header{};
    header.preparePacket();
    header.setSsrc(ssrc);
    header.setPayloadType(payloadType);
    header.setTimestamp(timestamp);
    header.setSeqNumber(seq);
    header.setMarker(marker);
    auto data = rtc::make_message(sizeof(header) + payload.size());
    std::memcpy(data->data(), &header, sizeof(header));
    std::copy(payload.begin(), payload.end(), data->begin() + sizeof(header));
    return data;
}

struct Unit {
    std::uint32_t timestamp;
    Bytes bytes;
    Packets packets;
};

Unit fragments(std::uint16_t first, std::uint32_t timestamp, std::uint8_t type = payloadType) {
    // The pinned v0.25.0 packetizer produces exactly three FU-A packets, the
    // same 613/613/17-byte sequence as the offline empty-frame reproducer.
    auto cfg = std::make_shared<rtc::RtpPacketizationConfig>(ssrc, "ingress", type, 90000);
    cfg->sequenceNumber = first;
    rtc::H264RtpPacketizer tx(rtc::NalUnit::Separator::StartSequence, cfg, 1150);
    auto bytes = annexB(filler(1200));
    Packets packets{rtc::make_message(Bytes(bytes), std::make_shared<rtc::FrameInfo>(timestamp))};
    tx.outgoingChain(packets, ignore);
    check(packets.size() == 3, "fixture must contain start/middle/end");
    return {timestamp, std::move(bytes), std::move(packets)};
}

Unit mixed() {
    // A STAP-A with AUD + filler, then a single NAL and a fragmented NAL.
    const Bytes aud{Byte{0x09}, Byte{0x10}};
    const auto small = filler(1), single = filler(7);
    Bytes stap{Byte{24}};
    Bytes all;
    for (const auto &nal : {aud, small}) {
        stap.push_back(Byte{0});
        stap.push_back(static_cast<Byte>(nal.size()));
        stap.insert(stap.end(), nal.begin(), nal.end());
    }
    for (const auto &nal : {aud, small, single}) {
        const auto part = annexB(nal);
        all.insert(all.end(), part.begin(), part.end());
    }
    auto unit = fragments(102, epoch);
    all.insert(all.end(), unit.bytes.begin(), unit.bytes.end());
    unit.bytes = std::move(all);
    unit.packets.insert(unit.packets.begin(), {rtp(100, epoch, false, stap),
                                              rtp(101, epoch, false, single)});
    return unit;
}

class Probe {
public:
    explicit Probe(std::uint8_t type = payloadType, bool rtcp = true) {
        gate = std::make_shared<PaDesk::H264Ingress>(type, [this] { ++lost; }, [this] { ++fatal; });
        rx->addToChain(gate);
        if (rtcp) rx->addToChain(std::make_shared<rtc::RtcpReceivingSession>());
    }
    Probe(const Probe &) = delete;
    Probe &operator=(const Probe &) = delete;

    void push(const Packet &source) {
        // Fresh allocation for each datagram, including duplicate deliveries.
        Packets batch{std::make_shared<rtc::Message>(*source)};
        rx->incomingChain(batch, [this](Packet message) { feedback.push_back(std::move(message)); });
        for (auto &packet : batch) {
            check(bool(packet), "null output");
            if (packet->type == rtc::Message::Control) {
                control.push_back(std::move(packet));
                continue;
            }
            check(packet->frameInfo && !packet->empty(), "empty frame or missing timestamp");
            frames.push_back(std::move(packet));
        }
    }
    void deliver(const Unit &unit, std::string_view order) {
        for (char digit : order) push(unit.packets.at(static_cast<std::size_t>(digit - '0')));
    }
    void anchor(std::uint16_t first = 100, std::uint32_t timestamp = epoch) {
        const auto nal = filler(3);
        push(rtp(static_cast<std::uint16_t>(first - 1), timestamp - tick, true, nal));
        check(frames.size() == 1 && frames.front()->frameInfo->timestamp == timestamp - tick &&
              *frames.front() == annexB(nal) && !lost && !fatal, "single NAL did not pass immediately");
        frames.clear();
    }
    void exact(const Unit &unit, std::size_t index = 0) const {
        check(index < frames.size() && frames[index]->frameInfo->timestamp == unit.timestamp &&
              *frames[index] == unit.bytes, "wrong timestamp or partial access unit");
    }

    int lost = 0, fatal = 0;
    Packets frames, control, feedback;
    std::shared_ptr<PaDesk::H264Ingress> gate;
private:
    std::shared_ptr<rtc::H264RtpDepacketizer> rx = std::make_shared<rtc::H264RtpDepacketizer>(separator);
};

// Document the original empty/truncated-frame behavior separately. No faulty
// behavior of the raw dependency is required for this regression to pass.
void baseline() {
    const auto frame = fragments(100, epoch);
    auto raw = std::make_shared<rtc::H264RtpDepacketizer>(separator);
    raw->addToChain(std::make_shared<rtc::RtcpReceivingSession>());
    std::cout << "Raw FU-A without first packet:";
    for (std::size_t i = 1; i < frame.packets.size(); ++i) {
        Packets batch{frame.packets[i]};
        raw->incomingChain(batch, ignore);
        for (const auto &msg : batch)
            std::cout << " output_bytes=" << msg->size() << " frame_info=" << bool(msg->frameInfo);
    }
    std::cout << '\n';
}

void complete(const Unit &unit, std::string_view order, bool anchored = true) {
    Probe probe;
    if (anchored) probe.anchor();
    probe.deliver(unit, order);
    check(probe.frames.size() == 1 && !probe.lost && !probe.fatal, "complete frame delayed or duplicated");
    probe.exact(unit);
    probe.deliver(unit, order);
    check(probe.frames.size() == 1 && !probe.lost && !probe.fatal, "late duplicate escaped");
}

void incomplete(const Unit &unit, std::string_view order) {
    Probe probe;
    probe.anchor();
    probe.deliver(unit, order);
    check(probe.frames.empty() && !probe.lost && !probe.fatal, "premature output or loss");
    const auto next = fragments(static_cast<std::uint16_t>(100 + unit.packets.size()), epoch + tick);
    probe.deliver(next, "0");
    check(probe.frames.empty() && probe.lost == 1 && !probe.fatal, "missing boundary loss notification");
    probe.deliver(unit, "012"); // Late packets cannot revive the abandoned timestamp.
    probe.deliver(next, "12");
    check(probe.frames.size() == 1 && probe.lost == 1 && !probe.fatal, "bad recovery after packet loss");
    probe.exact(next);
}

void wholeFrameLost() {
    Probe probe;
    probe.anchor();
    // Omit seq 100..102. A new frame can be held for one timestamp to
    // disambiguate a wholly missing frame from a late first packet.
    const auto after = fragments(103, epoch + tick);
    const auto tail = fragments(106, epoch + 2 * tick);
    probe.deliver(after, "012");
    probe.deliver(tail, "0");
    check(probe.frames.size() == 1 && probe.lost == 1 && !probe.fatal, "whole-frame loss did not resync");
    probe.exact(after);
    probe.deliver(tail, "12");
    check(probe.frames.size() == 2 && probe.lost == 1 && !probe.fatal, "loss reported twice");
    probe.exact(tail, 1);
}

void markerLost() {
    // Two valid single-NAL packets form one AU. Only the marker packet is
    // delayed past the next timestamp. The first NAL must not escape alone.
    Probe probe;
    probe.anchor();
    probe.push(rtp(100, epoch, false, filler(4)));
    check(probe.frames.empty() && !probe.lost, "unmarked NAL emitted");
    const auto after = fragments(102, epoch + tick);
    probe.deliver(after, "0");
    check(probe.frames.empty() && probe.lost == 1, "missing marker not detected");
    probe.push(rtp(101, epoch, true, filler(5)));
    probe.deliver(after, "12");
    check(probe.frames.size() == 1 && probe.lost == 1 && !probe.fatal, "late marker disturbed new frame");
    probe.exact(after);
}

void wraparound() {
    // One FU-A straddles the sequence rollover. The very next timestamp
    // wraps too. A delayed pre-wrap packet must compare older than both.
    constexpr std::uint32_t before = 0xfffffc00U;
    Probe probe;
    probe.anchor(65534, before);
    const auto frame = fragments(65534, before), next = fragments(1, before + tick);
    probe.deliver(frame, "201");
    check(probe.frames.size() == 1, "RTP sequence rollover");
    probe.exact(frame);
    probe.deliver(next, "01");
    probe.deliver(frame, "2");
    probe.deliver(next, "2");
    check(probe.frames.size() == 2 && !probe.lost && !probe.fatal, "timestamp rollover");
    probe.exact(next, 1);
}

void controlAndPayload() {
    // Leave RTCP consumption out of this one chain to observe passthrough.
    Probe probe(payloadType, false);
    const auto frame = fragments(100, epoch);
    probe.deliver(frame, "0");
    rtc::RtcpPli pli{};
    pli.preparePacket(ssrc);
    auto packet = rtc::make_message(sizeof(pli), rtc::Message::Control);
    std::memcpy(packet->data(), &pli, sizeof(pli));
    probe.push(packet);
    check(probe.control.size() == 1 && *probe.control.front() == *packet &&
          probe.frames.empty() && !probe.lost, "control was lost, changed, or drained pending video");
    probe.deliver(frame, "12");
    check(probe.frames.size() == 1 && !probe.fatal, "interleaved RTCP disturbed video");
    probe.exact(frame);

    Probe alt(103);
    alt.deliver(frame, "012");
    check(alt.frames.empty(), "accepted a different negotiated payload type");
    const auto other = fragments(100, epoch, 103);
    alt.deliver(other, "012");
    check(alt.frames.size() == 1 && !alt.lost && !alt.fatal, "negotiated payload ignored");
    alt.exact(other);
}

void repair(bool negotiated, std::uint16_t first) {
    auto frame = fragments(first, epoch);
    Probe receiver(payloadType, false);
    receiver.gate->enableNack(negotiated);
    receiver.anchor(first);
    rtc::RtcpNackResponder sender(512);
    sender.outgoingChain(frame.packets, ignore);
    receiver.deliver(frame, "022");
    check(receiver.frames.empty() && !receiver.fatal, "incomplete unit released");
    if (!negotiated) {
        check(receiver.feedback.empty() && !receiver.gate->requests(), "feedback without negotiation");
        return;
    }
    check(receiver.feedback.size() == 1 && receiver.gate->requests() == 1, "expected one request");
    Packets retry;
    sender.incomingChain(receiver.feedback, [&](Packet packet) { retry.push_back(std::move(packet)); });
    check(retry.size() == 1 && *retry[0] == *frame.packets[1], "incorrect retry");
    receiver.push(retry[0]);
    receiver.exact(frame);
    check(!receiver.fatal && !receiver.lost && receiver.gate->completedAfterRequest() == 1, "repair failed");
    receiver.push(retry[0]);
    check(receiver.frames.size() == 1, "duplicate retransmission");
}

void limits() {
    // Exercise quotas with ordinary, MTU-sized NALs, not malformed input.
    // 2048 x 15 bytes fits. 2049 trips the count, independently of bytes.
    // 2047 x 1281 bytes exceeds the byte cap by 767, under the packet cap.
    auto feed = [](Probe &probe, int count, std::size_t pad) {
        const auto nal = filler(pad);
        for (int i = 0; i < count; ++i)
            probe.push(rtp(static_cast<std::uint16_t>(i + 100), epoch, i + 1 == count, nal));
    };
    Probe atLimit;
    feed(atLimit, 2048, 1);
    check(!atLimit.fatal && !atLimit.lost && atLimit.frames.size() == 1 &&
          atLimit.frames.front()->size() == 2048 * annexB(filler(1)).size(), "valid packet count limit");
    Probe packetOverflow;
    feed(packetOverflow, 2049, 1);
    check(packetOverflow.fatal == 1 && packetOverflow.frames.empty(), "packet cap not enforced");
    Probe byteOverflow;
    feed(byteOverflow, 2047, 1267);
    check(byteOverflow.fatal == 1 && byteOverflow.frames.empty(), "byte cap not enforced");
    const auto another = fragments(2200, epoch + tick);
    packetOverflow.deliver(another, "012");
    byteOverflow.deliver(another, "012");
    check(packetOverflow.fatal == 1 && byteOverflow.fatal == 1 &&
          packetOverflow.frames.empty() && byteOverflow.frames.empty(), "fatal callback was not terminal");
}
} // namespace

int main() {
    std::string scenario = "baseline";
    try {
        baseline();
        const auto frame = fragments(100, epoch);
        for (const auto order : {"012", "021", "102", "120", "201", "210"}) {
            scenario = "FU-A order " + std::string(order);
            complete(frame, order, false);
            complete(frame, order);
        }
        scenario = "in-flight duplicates";
        complete(frame, "0022211");
        for (const auto order : {"12", "2", "02", "01", "1"}) {
            scenario = "loss pattern " + std::string(order);
            incomplete(frame, order);
        }
        scenario = "STAP-A + single NAL + FU-A";
        const auto combined = mixed();
        complete(combined, "01234");
        complete(combined, "41302");
        incomplete(combined, "0234");
        scenario = "missing marker";
        markerLost();
        scenario = "whole frame missing";
        wholeFrameLost();
        scenario = "sequence and timestamp wrap";
        wraparound();
        scenario = "RTCP and payload type";
        controlAndPayload();
        scenario = "negotiated missing-fragment recovery";
        repair(false, 100);
        repair(true, 100);
        repair(true, 65535);
        scenario = "packet and byte quotas";
        limits();
        scenario = "paced refresh after clustered loss";
        refreshBudget();
        std::cout << "PASS H264Ingress ordering, loss, duplicate, recovery, wraparound, RTCP and quotas\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << "FAIL " << scenario << ": " << error.what() << '\n';
        return 1;
    }
}

