#pragma once
// When a handshake-complete connection is due its next periodic keepalive
// (docs/open-defects.md, "A client that goes away keeps its state" --
// the "Still open" bullet on `send_periodic_keepalives`).
//
// `GameServer::send_periodic_keepalives` used to run only when `recvfrom`
// timed out after 100 ms of silence (`GameServer::run_loop`, `SO_RCVTIMEO`
// at game_server.h:1133-1138). Retail client packets arrive a median
// 25-33 ms apart, so one client playing is traffic enough to keep that
// timeout from ever firing, for every connection on the process, not just
// its own. `run_loop` now calls the pass after every packet as well, the
// way `reap_idle_connections` already does.
//
// `keepalive_due` is the per-connection schedule, lifted out of the pass
// unchanged in meaning: 200 ms once NMT_Join has gone out (`nmt_state >=
// 4`), 500 ms before it, nothing before `HANDSHAKE_COMPLETE`, and nothing
// for a `CONNECTED` client whose own bootstrap or replay thread is already
// sending -- two threads racing to advance `out_seq` produces sequence gaps
// the client cannot make sense of. It is the only gate: calling the pass
// after every packet cannot send faster than this interval, because it
// still checks `now - cs.last_keepalive_sent` every time. Since 2026-10-31
// the pass also has its own 10 ms clock (`GameServer::kKeepaliveSweep`):
// the walk per packet under `client_mu_` was one lock wait per datagram on
// the receive thread, which fell behind the clients with 67 players.
//
// The 500 ms figure predates this file (moved here unchanged from the old
// inline loop) and is not itself checked against a capture: retail's own
// cadence across the Welcome-to-Join window this branch alone covers is
// closer to 200 ms (`fixtures/reference trace`, packets #4-21, at 171-3578
// ms, i.e. 71-3478 ms after the Welcome at 100 ms). Changing the interval to
// match is out of scope here -- this change is scheduling only.
//
// What this does not change: `send_keepalive` (game_server.h:5527) and its
// bytes on the wire, or the combat thread's 80 ms world clock
// (game_server.h:1708-1717). The native connect sequencer's 500 ms / 200 ms
// keepalives during and after map load (native_connect_sequencer.cpp:158-167,
// 273-283) are not independent of this pass: they advance
// `last_keepalive_sent` too (`GameServer::connection_upkeep_locked`), so a
// `CONNECTED` native connection gets one keepalive per interval, not one
// from each. The replay loop's keepalives do not touch the field.
#include "net/connection/client_state.h"

#include <chrono>

namespace aoc::net {

/// Whether `cs` is due its next periodic keepalive at `now`: past the
/// handshake, its interval elapsed since `last_keepalive_sent` (200 ms once
/// NMT_Join has gone out, 500 ms before it), and not a `CONNECTED` client
/// whose bootstrap or replay thread is already sending its own.
bool keepalive_due(const ClientState& cs, bool replay_active,
                   std::chrono::steady_clock::time_point now);

}  // namespace aoc::net
