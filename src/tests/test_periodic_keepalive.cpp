// The periodic keepalive schedule, with no server and no socket
// (net/connection/periodic_keepalive.h; docs/open-defects.md, "A client
// that goes away keeps its state" -- the "Still open" bullet on
// `send_periodic_keepalives`).
//
// Pinned here: the per-connection interval and its guards (`keepalive_due`,
// lifted unchanged from the old inline loop). The last two blocks replay
// retail-shaped traffic -- packets arriving instead of a receive timeout --
// to show the schedule the old code never reached because `recvfrom` never
// timed out under it, and that a packet spacing which does not divide the
// interval evenly still bounds the gap to the interval plus at most one
// packet gap, not further: there is no pass clock of its own to round up to
// (`GameServer::send_periodic_keepalives`, game_server.h, calls
// `keepalive_due` the same way on every packet -- what runs here is what it
// runs, not a copy of it).
#undef NDEBUG
#include "net/connection/periodic_keepalive.h"

#include <cassert>
#include <cstdio>
#include <vector>

using namespace aoc;
using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

namespace {
ClientState make(ClientState::Phase phase, int nmt_state, Clock::time_point last_sent) {
    ClientState cs;
    cs.phase = phase;
    cs.nmt_state = nmt_state;
    cs.last_keepalive_sent = last_sent;
    return cs;
}

// Feeds `keepalive_due` a "packet" every `spacing` for `span`, exactly the
// way `GameServer::run_loop` calls `send_periodic_keepalives` after every
// packet -- there is no pass clock of its own to gate on, so every tick here
// is a call that would actually happen. Returns the times a keepalive went
// out.
std::vector<Clock::time_point> sends_under_traffic(ClientState& cs, bool replay_active,
                                                    Clock::time_point t0, milliseconds spacing,
                                                    milliseconds span) {
    std::vector<Clock::time_point> sent;
    for (auto elapsed = spacing; elapsed <= span; elapsed += spacing) {
        const auto now = t0 + elapsed;
        if (net::keepalive_due(cs, replay_active, now)) {
            sent.push_back(now);
            cs.last_keepalive_sent = now;
        }
    }
    return sent;
}
}  // namespace

int main() {
    const auto t0 = Clock::now();

    {
        // Interval boundaries: 500 ms before NMT_Join, 200 ms after. Not a
        // tick short of it, not a tick early.
        auto welcome = make(ClientState::HANDSHAKE_COMPLETE, 2, t0);
        assert(!net::keepalive_due(welcome, false, t0 + milliseconds(499)));
        assert(net::keepalive_due(welcome, false, t0 + milliseconds(500)));

        auto joined = make(ClientState::CONNECTED, 4, t0);
        assert(!net::keepalive_due(joined, false, t0 + milliseconds(199)));
        assert(net::keepalive_due(joined, false, t0 + milliseconds(200)));
    }

    {
        // Never due before HANDSHAKE_COMPLETE, however long it has been quiet.
        auto stray = make(ClientState::AWAITING_INITIAL, 0, t0 - milliseconds(10000));
        assert(!net::keepalive_due(stray, false, t0));
        // (There is no CHALLENGE_SENT phase any more: a Challenge keeps no record.)
        auto challenged = make(ClientState::AWAITING_INITIAL, 0, t0 - milliseconds(10000));
        assert(!net::keepalive_due(challenged, false, t0));
    }

    {
        // A CONNECTED client whose own bootstrap or replay thread is
        // already sending is skipped -- two threads advancing out_seq at
        // once produces sequence gaps the client cannot make sense of.
        auto bootstrapping = make(ClientState::CONNECTED, 4, t0 - milliseconds(1000));
        bootstrapping.bootstrap_active = true;
        assert(!net::keepalive_due(bootstrapping, false, t0));
        assert(!net::keepalive_due(bootstrapping, true, t0));  // bootstrap alone already
                                                                // skips; replay_active on
                                                                // top changes nothing

        auto replaying = make(ClientState::CONNECTED, 4, t0 - milliseconds(1000));
        assert(!net::keepalive_due(replaying, /*replay_active=*/true, t0));

        // The guard is CONNECTED-only: a connection still mid-handshake is
        // due regardless of a replay running for someone else.
        auto welcome = make(ClientState::HANDSHAKE_COMPLETE, 2, t0 - milliseconds(1000));
        assert(net::keepalive_due(welcome, /*replay_active=*/true, t0));
    }

    {
        // Retail-shaped traffic: a packet every 25 ms (the captures' median
        // gap, docs/open-defects.md) for 3 s, dividing both intervals
        // exactly. The old schedule called the pass only on a 100 ms recv
        // timeout, so under this traffic -- no gap ever reaches 100 ms -- it
        // never ran at all. Calling `keepalive_due` on every packet instead,
        // with no clock of its own, recovers the schedule exactly: every
        // send lands on the interval, not late.
        auto welcome = make(ClientState::HANDSHAKE_COMPLETE, 2, t0);
        const auto welcome_sends = sends_under_traffic(welcome, false, t0, milliseconds(25), milliseconds(3000));
        assert(!welcome_sends.empty());
        for (size_t i = 1; i < welcome_sends.size(); ++i)
            assert(welcome_sends[i] - welcome_sends[i - 1] == milliseconds(500));

        auto joined = make(ClientState::CONNECTED, 4, t0);
        const auto joined_sends = sends_under_traffic(joined, false, t0, milliseconds(25), milliseconds(3000));
        assert(!joined_sends.empty());
        for (size_t i = 1; i < joined_sends.size(); ++i)
            assert(joined_sends[i] - joined_sends[i - 1] == milliseconds(200));
    }

    {
        // A spacing that does not divide the interval evenly still bounds
        // the gap to the interval plus at most one packet gap -- it cannot
        // be stretched further by a pass clock of its own, because there is
        // none. 90 ms does not divide 200 or 500; if `send_periodic_keepalives`
        // gated itself on a clock coarser than the traffic (as an earlier
        // version of this fix did, at a 100 ms clock), a connection's
        // keepalive would land on whatever multiple of that clock came due,
        // not the packet after its interval elapsed, and the observed gap
        // could exceed interval + spacing.
        auto joined = make(ClientState::CONNECTED, 4, t0);
        const auto joined_sends = sends_under_traffic(joined, false, t0, milliseconds(90), milliseconds(3000));
        assert(!joined_sends.empty());
        for (size_t i = 1; i < joined_sends.size(); ++i) {
            const auto gap = joined_sends[i] - joined_sends[i - 1];
            assert(gap > milliseconds(200) && gap <= milliseconds(200) + milliseconds(90));
        }

        auto welcome = make(ClientState::HANDSHAKE_COMPLETE, 2, t0);
        const auto welcome_sends = sends_under_traffic(welcome, false, t0, milliseconds(90), milliseconds(3000));
        assert(!welcome_sends.empty());
        for (size_t i = 1; i < welcome_sends.size(); ++i) {
            const auto gap = welcome_sends[i] - welcome_sends[i - 1];
            assert(gap > milliseconds(500) && gap <= milliseconds(500) + milliseconds(90));
        }
    }

    std::puts("test_periodic_keepalive: all passed");
    return 0;
}
