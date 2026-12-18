#pragma once
#ifndef PADESK_SYNTHETIC_LINK
#error "For the isolated synthetic link test only"
#endif
#include <rtc/mediahandler.hpp>
#include <rtc/message.hpp>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <optional>

namespace PaDesk::Measurement {
// Enabled only by the local synthetic video test. These hooks never touch
// sockets or files. Drop a generated packet after it is cached for NACK
// and before it is sent. Dropping at the decoder would incorrectly mark
// the missing packet as already received in the receiver's SRTP session.
enum class SampleLoss { Off, Fragment, Marker };
inline SampleLoss plan = SampleLoss::Off;
inline std::atomic_uint discarded = 0;
class SampleLossHandler final : public rtc::MediaHandler {
    std::optional<std::uint32_t> base;
    unsigned lastDiscard = 0;
public:
    void outgoing(rtc::message_vector &messages, const rtc::message_callback &) override {
        std::erase_if(messages, [this](const auto &value) {
            if (!value || value->type != rtc::Message::Binary || value->size() < 13) return false;
            const auto &packet = *value;
            const auto byte = [&](unsigned pos) { return std::to_integer<unsigned>(packet[pos]); };
            if (byte(0) >> 6 != 2 || (byte(1) & 127) != 102) return false;
            const std::uint32_t stamp = (byte(4) << 24) | (byte(5) << 16) | (byte(6) << 8) | byte(7);
            if (!base) base = stamp;
            const auto frame = (stamp - *base) / 1500;
            if (frame <= lastDiscard) return false;
            const bool marker = byte(1) & 128;
            if (plan == SampleLoss::Fragment && !marker && frame % 48 == 29) {
                // The end marker will expose the gap before the next frame.
            } else if (plan == SampleLoss::Marker && marker && (frame % 120 == 39 ||
                       frame % 120 == 46 || frame % 120 == 53 || frame % 120 == 60)) {
                // Four lost markers straddling a single refresh interval.
            } else return false;
            lastDiscard = frame;
            ++discarded;
            return true;
        });
    }
};
} // namespace PaDesk::Measurement
