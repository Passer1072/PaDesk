#pragma once
#include <rtc/mediahandler.hpp>
#include <rtc/message.hpp>
#include <rtc/rtp.hpp>
#include <atomic>
#include <chrono>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <utility>

namespace PaDesk {
// libdatachannel's H264 depacketizer consumes its buffer as soon as a marker
// arrives. Give it only whole, ordered access units. A normal ordered frame
// leaves on its marker, with no timer and no added frame of buffering.
// There is one screen SSRC per session and no B-frame timestamp reordering.
class H264Ingress final : public rtc::MediaHandler {
    static constexpr unsigned maxPackets = 2048;
    static constexpr std::size_t maxBytes = 2 * 1024 * 1024 + 512 * 1024;
    struct Packet {
        rtc::message_ptr message;
        std::uint8_t kind = 0;
        bool start = false;
        bool end = false;
        bool fragment = false;
    };
    using Callback = std::function<void()>;
    const std::uint8_t m_payload;
    Callback m_missing, m_fatal;
    std::array<Packet, maxPackets> m_parts{};
    std::array<unsigned, maxPackets> m_used{};
    std::optional<std::uint32_t> m_stamp, m_source;
    std::optional<std::uint16_t> m_next, m_marker;
    std::uint16_t m_base = 0;
    int m_low = 0, m_high = 0;
    unsigned m_count = 0;
    std::size_t m_bytes = 0;
    bool m_done = true, m_failed = false, m_asked = false;
    std::atomic_bool m_nack = false;
    using Clock = std::chrono::steady_clock;
    Clock::time_point m_lastRequest{};
    std::atomic_uint m_requests = 0, m_recovered = 0;
    // Ask only when the marker exposes a small, specific gap in a frame.
    // One RTCP feedback part, no repeated requests or playout holdback.
    void recover(const rtc::message_callback &send) {
        if (m_asked || !m_nack.load() || !send || !m_source || !m_marker) return;
        const auto end = *m_marker;
        const auto start = m_next.value_or(seq(m_low));
        const unsigned span = std::uint16_t(end - start);
        if (span >= 512 || span + 1 <= m_count || span + 1 > m_count + 8) return;
        const auto now = Clock::now();
        if (m_lastRequest != Clock::time_point{} &&
            now - m_lastRequest < std::chrono::milliseconds(30)) return;
        std::optional<std::uint16_t> pid;
        std::uint16_t mask = 0;
        for (unsigned i = 0; i < span; ++i) {
            const auto candidate = std::uint16_t(start + i);
            if (m_parts[candidate % maxPackets].message) continue;
            if (!pid) { pid = candidate; continue; }
            const unsigned distance = std::uint16_t(candidate - *pid);
            if (!distance || distance > 16) break;
            mask |= std::uint16_t(1u << (distance - 1));
        }
        if (!pid) return;
        auto message = rtc::make_message(rtc::RtcpNack::Size(1), rtc::Message::Control);
        auto *nack = reinterpret_cast<rtc::RtcpNack *>(message->data());
        nack->preparePacket(*m_source, 1);
        nack->parts[0].setPid(*pid);
        nack->parts[0].setBlp(mask);
        m_lastRequest = now;
        m_asked = true;
        ++m_requests;
        send(std::move(message));
    }

    static unsigned get(const rtc::Message &p, std::size_t i) {
        return std::to_integer<unsigned>(p[i]);
    }
    static std::uint16_t read16(const rtc::Message &p, std::size_t i) {
        return static_cast<std::uint16_t>((get(p, i) << 8) | get(p, i + 1));
    }
    static std::uint32_t read32(const rtc::Message &p, std::size_t i) {
        return (std::uint32_t(read16(p, i)) << 16) | read16(p, i + 2);
    }
    static bool parse(const rtc::Message &p, Packet &part) {
        const unsigned h = get(p, 0);
        std::size_t first = 12 + 4 * (h & 15);
        std::size_t end = p.size();
        if (first >= end) return false;
        if (h & 16) {
            if (first + 4 > end) return false;
            first += 4 + 4 * read16(p, first + 2);
        }
        if (h & 32) {
            const unsigned padding = get(p, end - 1);
            if (!padding || padding >= end) return false;
            end -= padding;
        }
        if (first >= end) return false;
        const unsigned indicator = get(p, first);
        const unsigned type = indicator & 31;
        if (indicator & 128) return false;
        if (type >= 1 && type <= 23) return true;
        if (type == 28) { // FU-A
            if (end - first < 3) return false;
            const unsigned header = get(p, first + 1);
            const auto unit = header & 31;
            if (!unit || unit > 23 || (header & 192) == 192) return false;
            part.fragment = true;
            part.kind = static_cast<std::uint8_t>((indicator & 96) | unit);
            part.start = (header & 128) != 0;
            part.end = (header & 64) != 0;
            return true;
        }
        if (type != 24 || end - first < 4) return false; // STAP-A
        for (auto at = first + 1; at < end;) {
            if (end - at < 3) return false;
            const unsigned n = read16(p, at);
            at += 2;
            const unsigned nal = get(p, at);
            if (!n || n > end - at || (nal & 128) || !(nal & 31) || (nal & 31) > 23) return false;
            at += n;
        }
        return true;
    }

    std::uint16_t seq(int offset) const {
        return static_cast<std::uint16_t>(int(m_base) + offset);
    }
    void clear() {
        while (m_count) m_parts[m_used[--m_count]] = {};
        m_bytes = 0;
        m_marker.reset();
        m_done = true;
    }
    void fatal() {
        clear();
        m_failed = true;
        m_fatal();
    }
    bool whole() const {
        if (!m_marker || seq(m_high) != *m_marker || m_high - m_low + 1 != int(m_count)) return false;
        unsigned open = 0;
        for (int i = m_low; i <= m_high; ++i) {
            const auto &part = m_parts[seq(i) % maxPackets];
            if (!part.fragment) {
                if (open) return false;
            } else if (part.start) {
                if (open) return false;
                open = part.kind;
            } else {
                if (open != part.kind) return false;
                if (part.end) open = 0;
            }
        }
        return !open;
    }
    void finish(rtc::message_vector &output, bool boundary) {
        const bool gap = m_next && seq(m_low) != *m_next;
        const bool complete = whole();
        if (!boundary && (gap || !complete)) return;
        // A preceding frame may have been lost entirely. Notify the viewer
        // before forwarding a new independently complete unit for IDR recovery.
        if (gap || !complete) m_missing();
        if (complete) {
            if (m_asked && !gap) ++m_recovered;
            output.reserve(output.size() + m_count);
            for (int i = m_low; i <= m_high; ++i)
                output.push_back(std::move(m_parts[seq(i) % maxPackets].message));
        }
        if (m_marker) m_next = static_cast<std::uint16_t>(*m_marker + 1);
        else m_next.reset();
        clear();
    }

public:
    H264Ingress(std::uint8_t payload, Callback missing, Callback fatalError)
        : m_payload(payload), m_missing(std::move(missing)), m_fatal(std::move(fatalError)) {}
    void enableNack(bool negotiated) { m_nack.store(negotiated); }
    unsigned requests() const { return m_requests.load(); }
    unsigned completedAfterRequest() const { return m_recovered.load(); }
    void incoming(rtc::message_vector &messages, const rtc::message_callback &send) override {
        rtc::message_vector output;
        for (auto &m : messages) {
            if (m_failed) break;
            if (!m) continue;
            if (m->type == rtc::Message::Control) {
                output.push_back(std::move(m));
                continue;
            }
            const auto &p = *m;
            if (m->type != rtc::Message::Binary || p.size() < 12 || get(p, 0) >> 6 != 2 ||
                (get(p, 1) & 127) != m_payload) continue;
            const auto source = read32(p, 8);
            if (m_source && source != *m_source) continue;
            const auto timestamp = read32(p, 4);
            const auto sequence = read16(p, 2);
            if (!m_stamp || timestamp != *m_stamp) {
                if (m_stamp && std::int32_t(timestamp - *m_stamp) <= 0) continue;
                if (!m_done) finish(output, true);
                m_source = source;
                m_stamp = timestamp;
                m_base = sequence;
                m_low = m_high = 0;
                m_done = false;
                m_asked = false;
            }
            if (m_done) continue;
            const int offset = std::int16_t(int(sequence) - int(m_base));
            const int low = std::min(m_low, offset), high = std::max(m_high, offset);
            if (high - low >= int(maxPackets)) { fatal(); break; }
            const auto slot = sequence % maxPackets;
            if (m_parts[slot].message) continue; // duplicate
            if (p.size() > maxBytes - m_bytes || m_count >= maxPackets) { fatal(); break; }
            Packet item;
            if (!parse(p, item) || ((get(p, 1) & 128) && m_marker)) {
                clear();
                m_next.reset();
                m_missing();
                continue;
            }
            if (get(p, 1) & 128) m_marker = sequence;
            m_low = low; m_high = high;
            m_bytes += p.size();
            m_used[m_count++] = slot;
            item.message = std::move(m);
            m_parts[slot] = std::move(item);
            if (m_marker) {
                finish(output, false);
                if (!m_done) recover(send);
            }
        }
        messages.swap(output);
    }
};
} // namespace PaDesk

