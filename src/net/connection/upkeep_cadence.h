#pragma once
// How often a connection's heartbeat replicates its own character state (`GameServer::connection_upkeep_locked`, the
// "replicate_character_state" step: the stat array, the pawn's component blocks, the wallet, the reputation, the
// recipes). On every heartbeat (200 ms, native_connect_sequencer.cpp) while the combat loop keeps up; on every other
// one while a loop cycle -- pass start to pass start, the drain of the clients' datagrams and their heartbeats
// included -- takes over 50 ms, under 20 passes a second. The way the relevancy tiers step the radii down under load
// (features/relevancy/data/relevancy_tiers.h), this steps down the one upkeep step that is most of the upkeep's cost
// (perf on the live server, 2026-11-22, 186 players at 9.6 passes/s: about a third of connection_upkeep_locked).
//
// Only this step. The keepalive does not depend on it: `send_periodic_keepalives` sends one to any connection that
// went 200 ms without (net/connection/periodic_keepalive.h). Regeneration is a step of its own on its own one-second
// clock (`world::regen_step`), and everything with a time of its own (a cast bar's end, an item cast's montage times,
// the tank delivery windows, the hits queued) keeps the 200 ms heartbeat. What the client sees later is its own bars and
// the pawn's replicated state: at most one heartbeat later, while the loop already runs at a tenth of a second a pass.
#include <chrono>

namespace aoc::net {

/// A loop cycle over this is "behind": under 20 passes a second (the loop wants 60, game_server.h kCombatTick).
inline constexpr double kUpkeepBehindCycleMs = 50.0;
/// The step's period while behind: over one heartbeat and under two, so a heartbeat a little late still runs it every
/// second heartbeat and never every third.
inline constexpr std::chrono::milliseconds kCharacterStateBehindPeriod{300};

/// How long after this run of the step the next one is due, given the combat loop's last cycle; 0 is every heartbeat.
inline std::chrono::milliseconds character_state_period(double last_cycle_ms) {
    return last_cycle_ms > kUpkeepBehindCycleMs ? kCharacterStateBehindPeriod : std::chrono::milliseconds(0);
}

}  // namespace aoc::net
