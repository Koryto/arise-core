#pragma once
// Fast-path cadence gate for `PartyFrame::tick` (`TickPart::Players`, 62.5 Hz
// per grouped player).
//
// Even after `PartyFrameRelay::begin_pass`, calling `PartyFrame::tick` every
// 16 ms for every grouped player (~6,250 calls/sec at 100 grouped players)
// rebuilds `PartyFrameGroup`, `rows_of()`, and a 300-600 byte member-signature
// string just to confirm nothing changed between 1-2 s periodic update windows.
//
// `PartyFrameTickGate` short-circuits `PartyFrame::tick` in O(1) whenever a
// live topology revision is supplied, no forced/refused resend is pending, the
// revision matches the last sent frame, and no periodic stats/place/member-stats
// window has elapsed yet.

#include <chrono>
#include <cstdint>
#include <optional>

namespace aoc::net {

/// Stateless decision helper for skipping redundant 62.5 Hz `PartyFrame::tick` rebuilds.
class PartyFrameTickGate final {
public:
    using Clock = std::chrono::steady_clock;

    struct Inputs {
        bool force = false;
        bool party_shown = false;
        bool has_refused_send = false;
        bool stats_replace = false;
        std::optional<uint64_t> live_topology_rev;
        std::optional<uint64_t> shown_topology_rev;
        Clock::time_point now{};
        Clock::time_point stats_at{};
        Clock::time_point place_at{};
        Clock::time_point member_stats_at{};
        Clock::duration stats_every{};
        Clock::duration place_every{};
        Clock::duration member_stats_every{};
    };

    /// Returns true iff `PartyFrame::tick` can safely skip `group()`, `rows_of()`,
    /// and member-key string formatting on this 16 ms pass.
    static bool can_skip(const Inputs& in) noexcept;
};

}  // namespace aoc::net
