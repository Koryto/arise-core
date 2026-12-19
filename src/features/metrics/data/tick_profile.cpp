// Holds the bodies of features/metrics/data/tick_profile.h; its file comment explains the thing.
#include "features/metrics/data/tick_profile.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace aoc::metrics {

const char* tick_part_name(TickPart part) {
    switch (part) {
        case TickPart::Spawns: return "spawns";
        case TickPart::Lock: return "lock";
        case TickPart::DevTools: return "devtools";
        case TickPart::Bots: return "bots";
        case TickPart::Deaths: return "deaths";
        case TickPart::Population: return "population";
        case TickPart::Gathering: return "gathering";
        case TickPart::World: return "world";
        case TickPart::Abilities: return "abilities";
        case TickPart::Ai: return "ai";
        case TickPart::Movement: return "movement";
        case TickPart::Respawns: return "respawns";
        case TickPart::Players: return "players";
        case TickPart::Network: return "network";
        case TickPart::Inbound: return "inbound";
        case TickPart::Upkeep: return "upkeep";
        case TickPart::Count: break;
    }
    return "?";
}

void TickProfile::enable(bool on) {
    if (!on) begun_ = false;
    enabled_ = on;
}

void TickProfile::begin(Clock::time_point now) {
    begun_ = enabled_;
    if (!begun_) return;
    started_ = last_ = now;
    current_.fill(0);
}

void TickProfile::lap(TickPart part, Clock::time_point now) {
    if (!begun_) return;
    current_[static_cast<size_t>(part)] += static_cast<uint64_t>((now - last_).count());
    last_ = now;
}

void TickProfile::end(Clock::time_point now) {
    if (!begun_) return;
    begun_ = false;
    totals_[next_] = static_cast<uint64_t>((now - started_).count());
    parts_[next_] = current_;
    next_ = (next_ + 1) % kWindow;
    filled_ = std::min(filled_ + 1, kWindow);
}

TickProfile::Spread TickProfile::spread(std::vector<uint64_t> ns) {
    Spread out;
    if (ns.empty()) return out;
    std::sort(ns.begin(), ns.end());
    const auto ms = [](uint64_t v) {
        return static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::duration(v)).count()) /
               1e6;
    };
    // Nearest rank: the smallest value at or above that share of the passes.
    const auto rank = [&](double share) {
        const auto at = static_cast<size_t>(std::ceil(share * static_cast<double>(ns.size())));
        return ns[std::min(ns.size(), std::max<size_t>(at, 1)) - 1];
    };
    out.p50_ms = ms(rank(0.50));
    out.p95_ms = ms(rank(0.95));
    out.max_ms = ms(ns.back());
    out.mean_ms = ms(std::accumulate(ns.begin(), ns.end(), uint64_t{0})) / static_cast<double>(ns.size());
    return out;
}

TickProfile::Spread TickProfile::total() const {
    return spread({totals_.begin(), totals_.begin() + static_cast<std::ptrdiff_t>(filled_)});
}

TickProfile::Spread TickProfile::part(TickPart which) const {
    std::vector<uint64_t> ns;
    ns.reserve(filled_);
    for (size_t i = 0; i < filled_; ++i) ns.push_back(parts_[i][static_cast<size_t>(which)]);
    return spread(std::move(ns));
}

}  // namespace aoc::metrics
