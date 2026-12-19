// The heartbeat's character state step stepped down while the combat loop is behind (net/connection/upkeep_cadence.h):
// the rule, the schedule it makes of a 200 ms heartbeat, and that it gates that one step, in native mode, and nothing
// else.
#include "net/connection/upkeep_cadence.h"
#include "tests/source_pins.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#undef NDEBUG
#include <cassert>

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

namespace {
// How many of `beats` heartbeats, `every` apart and each `late` behind its time, run the step under a loop cycle of
// `cycle_ms`: the step's own gate, as connection_upkeep_locked holds it.
int runs(int beats, milliseconds every, milliseconds late, double cycle_ms) {
    const Clock::time_point t0 = Clock::time_point{} + milliseconds(100000);
    Clock::time_point due{};
    int ran = 0;
    for (int i = 0; i < beats; ++i) {
        const auto now = t0 + every * i + (i % 2 ? late : milliseconds(0));
        if (now < due) continue;
        due = now + aoc::net::character_state_period(cycle_ms);
        ++ran;
    }
    return ran;
}
}  // namespace

int main() {
    // The rule: nothing while the loop keeps up (60 passes a second, or 20), 300 ms once a cycle takes over 50 ms.
    assert(aoc::net::character_state_period(0.0) == milliseconds(0));
    assert(aoc::net::character_state_period(16.7) == milliseconds(0));
    assert(aoc::net::character_state_period(50.0) == milliseconds(0));
    assert(aoc::net::character_state_period(50.1) == milliseconds(300));
    assert(aoc::net::character_state_period(104.0) == milliseconds(300));   // live, 186 players: 9.6 passes/s

    // Keeping up: every heartbeat, as before. Behind: every other one, a late heartbeat included, never every third.
    assert(runs(100, milliseconds(200), milliseconds(0), 16.7) == 100);
    assert(runs(100, milliseconds(200), milliseconds(0), 104.0) == 50);
    assert(runs(100, milliseconds(200), milliseconds(90), 104.0) == 50);
    std::printf("  [ok] the character state replicates every heartbeat while the loop keeps up, every other one behind\n");

    // The gate stands on that one step; the keepalive, regeneration and the hit queue keep every heartbeat.
    const std::string rule = "connection_upkeep_locked steps down replicate_character_state alone";
    const auto code = source_pins::without_comments(
        source_pins::read_source(std::filesystem::path(AOC_REPO_ROOT) / "src/net/game_server/game_server.cpp"));
    const auto upkeep = source_pins::between(code, "void GameServer::connection_upkeep_locked(", "\n}\n", rule);
    const auto step = source_pins::between(upkeep, "step(\"replicate_character_state\"", "\n    });", rule);
    source_pins::pin(source_pins::has(step, "if (!config_.native_mode || now >= cs.character_state_due) {") &&
                         source_pins::has(step, "aoc::net::character_state_period(") &&
                         source_pins::has(step, "replicate_character_state(cs, addr, client_key);"),
                     rule, "the step is not gated on cs.character_state_due, or the gate reaches replay mode");
    source_pins::pin(source_pins::occurrences(upkeep, "character_state_due") == 2, rule,
                     "another step reads the character state's due time");
    source_pins::pin(source_pins::has(upkeep, "send_keepalive(cs, addr, client_key);") &&
                         source_pins::has(upkeep, "step(\"regenerate_character\", [&] { regenerate_character(cs, client_key); });") &&
                         source_pins::has(upkeep, "step(\"drain_pending_hits\", [&] { drain_pending_hits(cs, addr, client_key); });"),
                     rule, "the keepalive, regeneration or the hit queue left the every-heartbeat steps");
    std::printf("  [ok] only the character state step is stepped down\n");
    return 0;
}
