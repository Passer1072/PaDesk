#pragma once
#include <algorithm>
#include <cstdint>

namespace PaDesk {
// One instance per role and session, called only from the owner's Qt thread.
// A receiver may need another IDR if the first one was itself lost. Allow
// short bursts, retaining the long-term budget of one refresh per 400 ms.
// The host has one spare credit and a tighter minimum interval so jitter
// cannot normally cause two identical throttles to skip a whole cycle.
class KeyframeBudget {
    using Time = std::int64_t;
    static constexpr Time cost = 400;
    Time last = -1;
    Time credit = 0;
    bool take(Time now, int gap, int capacity) {
        if (now < 0) return false;
        const auto maximum = capacity * cost;
        auto available = maximum;
        if (last >= 0) {
            if (now <= last || now - last < gap) return false;
            available = credit + (std::min)(now - last, maximum - credit);
        }
        if (available < cost) return false;
        credit = available - cost;
        last = now;
        return true;
    }
public:
    bool request(Time now, int rttMs) {
        return take(now, std::clamp(rttMs, 80, 360) + 40, 3);
    }
    bool accept(Time now) { return take(now, 90, 4); }
};
} // namespace PaDesk
