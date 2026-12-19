// Edge cases, limits, and precedence for periodic keepalive scheduling (net/connection/periodic_keepalive.h).
#include "net/connection/periodic_keepalive.h"

#include <chrono>
#include <iostream>
#undef NDEBUG
#include <cassert>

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
}  // namespace

int main() {
    const Clock::time_point t0 = Clock::time_point{} + milliseconds(100000);

    {
        // Limit values just below and just above the nmt_state >= 4 threshold:
        // nmt_state == 3 selects 500 ms, while nmt_state == 5 selects 200 ms.
        auto pre_boundary = make(ClientState::HANDSHAKE_COMPLETE, 3, t0);
        assert(!net::keepalive_due(pre_boundary, false, t0 + milliseconds(200)));
        assert(!net::keepalive_due(pre_boundary, false, t0 + milliseconds(499)));
        assert(net::keepalive_due(pre_boundary, false, t0 + milliseconds(500)));
        assert(net::keepalive_due(pre_boundary, false, t0 + milliseconds(501)));

        auto post_boundary = make(ClientState::HANDSHAKE_COMPLETE, 5, t0);
        assert(!net::keepalive_due(post_boundary, false, t0 + milliseconds(199)));
        assert(net::keepalive_due(post_boundary, false, t0 + milliseconds(200)));
        assert(net::keepalive_due(post_boundary, false, t0 + milliseconds(201)));

        auto negative_state = make(ClientState::HANDSHAKE_COMPLETE, -1, t0);
        assert(!net::keepalive_due(negative_state, false, t0 + milliseconds(200)));
        assert(net::keepalive_due(negative_state, false, t0 + milliseconds(500)));

        auto high_state = make(ClientState::HANDSHAKE_COMPLETE, 100, t0);
        assert(!net::keepalive_due(high_state, false, t0 + milliseconds(199)));
        assert(net::keepalive_due(high_state, false, t0 + milliseconds(200)));
    }

    {
        // Interval is governed strictly by nmt_state >= 4, decoupled from connection phase:
        // HANDSHAKE_COMPLETE with nmt_state >= 4 uses 200 ms, and CONNECTED with nmt_state < 4 uses 500 ms.
        auto hs_joined = make(ClientState::HANDSHAKE_COMPLETE, 4, t0);
        assert(!net::keepalive_due(hs_joined, false, t0 + milliseconds(199)));
        assert(net::keepalive_due(hs_joined, false, t0 + milliseconds(200)));
        assert(net::keepalive_due(hs_joined, false, t0 + milliseconds(201)));

        auto connected_pre_join = make(ClientState::CONNECTED, 3, t0);
        assert(!net::keepalive_due(connected_pre_join, false, t0 + milliseconds(200)));
        assert(!net::keepalive_due(connected_pre_join, false, t0 + milliseconds(499)));
        assert(net::keepalive_due(connected_pre_join, false, t0 + milliseconds(500)));

        auto connected_zero_nmt = make(ClientState::CONNECTED, 0, t0);
        assert(!net::keepalive_due(connected_zero_nmt, false, t0 + milliseconds(200)));
        assert(net::keepalive_due(connected_zero_nmt, false, t0 + milliseconds(500)));
    }

    {
        // Elapsed time boundaries: zero and negative elapsed times are never due, and elapsed > interval is due.
        auto hs_ready = make(ClientState::HANDSHAKE_COMPLETE, 2, t0);
        assert(!net::keepalive_due(hs_ready, false, t0));
        assert(!net::keepalive_due(hs_ready, false, t0 - milliseconds(1)));
        assert(!net::keepalive_due(hs_ready, false, t0 - milliseconds(500)));
        assert(net::keepalive_due(hs_ready, false, t0 + milliseconds(501)));
        assert(net::keepalive_due(hs_ready, false, t0 + milliseconds(60000)));

        auto conn_ready = make(ClientState::CONNECTED, 4, t0);
        assert(!net::keepalive_due(conn_ready, false, t0));
        assert(!net::keepalive_due(conn_ready, false, t0 - milliseconds(1)));
        assert(!net::keepalive_due(conn_ready, false, t0 - milliseconds(200)));
        assert(net::keepalive_due(conn_ready, false, t0 + milliseconds(201)));
    }

    {
        // Active send suppression applies only to CONNECTED phase; bootstrap_active on HANDSHAKE_COMPLETE is due.
        auto hs_bootstrapping = make(ClientState::HANDSHAKE_COMPLETE, 2, t0);
        hs_bootstrapping.bootstrap_active = true;
        assert(net::keepalive_due(hs_bootstrapping, false, t0 + milliseconds(500)));
        assert(net::keepalive_due(hs_bootstrapping, true, t0 + milliseconds(500)));

        // When elapsed < interval, keepalive is not due regardless of active_send flags.
        auto conn_early = make(ClientState::CONNECTED, 4, t0);
        conn_early.bootstrap_active = true;
        assert(!net::keepalive_due(conn_early, false, t0 + milliseconds(100)));
        assert(!net::keepalive_due(conn_early, true, t0 + milliseconds(100)));
        conn_early.bootstrap_active = false;
        assert(!net::keepalive_due(conn_early, false, t0 + milliseconds(100)));
        assert(!net::keepalive_due(conn_early, true, t0 + milliseconds(100)));
        assert(!net::keepalive_due(hs_bootstrapping, false, t0 + milliseconds(100)));
    }

    {
        // Early return before HANDSHAKE_COMPLETE rejects keepalives even when nmt_state >= 4 and elapsed time is large.
        auto stray_high_nmt = make(ClientState::AWAITING_INITIAL, 4, t0);
        assert(!net::keepalive_due(stray_high_nmt, false, t0 + milliseconds(1000)));
        assert(!net::keepalive_due(stray_high_nmt, false, t0));

        // (There is no CHALLENGE_SENT phase any more: a Challenge keeps no record.)
        auto challenged_high_nmt = make(ClientState::AWAITING_INITIAL, 5, t0);
        assert(!net::keepalive_due(challenged_high_nmt, false, t0 + milliseconds(1000)));
        assert(!net::keepalive_due(challenged_high_nmt, true, t0 + milliseconds(1000)));
        assert(!net::keepalive_due(challenged_high_nmt, false, t0));
    }

    {
        // Sequential lifecycle: step connection through each phase and state, verifying keepalive schedule at every step.
        ClientState cs = make(ClientState::AWAITING_INITIAL, 0, t0);
        assert(!net::keepalive_due(cs, false, t0 + milliseconds(600)));

        cs.phase = ClientState::AWAITING_INITIAL;   // (formerly CHALLENGE_SENT, which a Challenge no longer reaches)
        cs.nmt_state = 1;
        assert(!net::keepalive_due(cs, false, t0 + milliseconds(600)));

        cs.phase = ClientState::HANDSHAKE_COMPLETE;
        cs.nmt_state = 2;
        assert(!net::keepalive_due(cs, false, t0 + milliseconds(400)));
        assert(net::keepalive_due(cs, false, t0 + milliseconds(500)));
        cs.last_keepalive_sent = t0 + milliseconds(500);

        cs.nmt_state = 3;
        assert(!net::keepalive_due(cs, false, t0 + milliseconds(700)));
        assert(!net::keepalive_due(cs, false, t0 + milliseconds(999)));
        assert(net::keepalive_due(cs, false, t0 + milliseconds(1000)));
        cs.last_keepalive_sent = t0 + milliseconds(1000);

        cs.nmt_state = 4;
        assert(!net::keepalive_due(cs, false, t0 + milliseconds(1150)));
        assert(net::keepalive_due(cs, false, t0 + milliseconds(1200)));
        cs.last_keepalive_sent = t0 + milliseconds(1200);

        cs.phase = ClientState::CONNECTED;
        assert(!net::keepalive_due(cs, /*replay_active=*/true, t0 + milliseconds(1400)));
        assert(!net::keepalive_due(cs, /*replay_active=*/true, t0 + milliseconds(1600)));

        cs.bootstrap_active = true;
        assert(!net::keepalive_due(cs, /*replay_active=*/false, t0 + milliseconds(1800)));

        cs.bootstrap_active = false;
        assert(net::keepalive_due(cs, /*replay_active=*/false, t0 + milliseconds(1800)));
        cs.last_keepalive_sent = t0 + milliseconds(1800);

        assert(!net::keepalive_due(cs, false, t0 + milliseconds(1950)));
        assert(net::keepalive_due(cs, false, t0 + milliseconds(2000)));
    }

    std::cout << "test_periodic_keepalive_edges: all passed\n";
    return 0;
}
