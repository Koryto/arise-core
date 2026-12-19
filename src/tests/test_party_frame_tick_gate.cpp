// Unit tests for aoc::net::PartyFrameTickGate.
#ifdef NDEBUG
#undef NDEBUG
#endif

#include "net/party_frame_tick_gate.h"

#include <cassert>
#include <chrono>
#include <cstdio>

int main() {
    using Gate = aoc::net::PartyFrameTickGate;
    using namespace std::chrono;

    const auto t0 = Gate::Clock::now();
    Gate::Inputs base{
        .force = false,
        .party_shown = true,
        .has_refused_send = false,
        .stats_replace = true,
        .live_topology_rev = 42,
        .shown_topology_rev = 42,
        .now = t0 + milliseconds(500),
        .stats_at = t0,
        .place_at = t0,
        .member_stats_at = t0,
        .stats_every = seconds(1),
        .place_every = seconds(5),
        .member_stats_every = seconds(2),
    };

    // Quiet tick inside cadence window with matching revision -> skip!
    assert(Gate::can_skip(base));

    // Forced push never skips.
    { auto in = base; in.force = true; assert(!Gate::can_skip(in)); }
    // First send (not yet shown) never skips.
    { auto in = base; in.party_shown = false; assert(!Gate::can_skip(in)); }
    // Refused send pending retry never skips.
    { auto in = base; in.has_refused_send = true; assert(!Gate::can_skip(in)); }
    // Missing revision (bot party / mock sink) never skips.
    { auto in = base; in.live_topology_rev.reset(); assert(!Gate::can_skip(in)); }
    { auto in = base; in.shown_topology_rev.reset(); assert(!Gate::can_skip(in)); }
    // Topology revision mismatch wakes immediately.
    { auto in = base; in.live_topology_rev = 43; assert(!Gate::can_skip(in)); }

    // With stats_replace=true, only member_stats_every (2s) wakes it.
    { auto in = base; in.now = t0 + milliseconds(1999); assert(Gate::can_skip(in)); }
    { auto in = base; in.now = t0 + seconds(2); assert(!Gate::can_skip(in)); }

    // With stats_replace=false, stats_every (1s) or place_every (5s) also wakes it.
    {
        auto in = base;
        in.stats_replace = false;
        in.now = t0 + milliseconds(999);
        assert(Gate::can_skip(in));
        in.now = t0 + seconds(1);
        assert(!Gate::can_skip(in));
    }

    std::puts("test_party_frame_tick_gate: ok");
    return 0;
}
