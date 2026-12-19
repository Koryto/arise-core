#pragma once
// The two clocks a player's in-combat state and regeneration run on, kept free of GameServer so they can be tested
// on a fake clock (src/tests/test_combat_state.cpp). Retail evidence: docs/game/combat-state.md.
#include <chrono>

namespace aoc::world {

/// DefaultCombat.ini GameSettings.General.InCombatTimer (extracted/raw/AOC/Config/DefaultCombat.ini). Retail's
/// ServerUpdateInCombatFlag (protocol-ref) clears bInCombat once `now - LastInCombatTime > InCombatTimer` and the
/// hate list is empty; SetInCombat(true, bIsPVP) (protocol-ref) restamps LastInCombatTime.
inline constexpr double kInCombatTimerSeconds = 6.0;

/// DefaultCombat.ini GameSettings.Stats.StatRegenTime: UAoCStatsComponent::TickComponent (protocol-ref) adds the frame
/// time to RegenTickTime and, once it reaches this period, applies rate * period.
/// Nothing accrues while a pool is full (the restore is clamped at the maximum), so a cost taken from a full pool is
/// followed by the next regular step -- there is no backlog to pay out and no restart of the period at the cost.
inline constexpr double kStatRegenSeconds = 1.0;

/// LastInCombatTime for combat that is not an NPC's hate: player-versus-player damage dealt or taken
/// (retail's hit processing protocol-ref / protocol-ref call SetInCombat for any damaging hit on another character).
/// A creature fight is already read from NpcAggro::hated_by_any; this only adds the 6 s that follow a PvP blow.
class CombatTimer {
public:
    using Clock = std::chrono::steady_clock;

    void stamp(Clock::time_point now) { last_ = now; }
    void clear() { last_ = {}; }

    bool active(Clock::time_point now) const {
        if (last_ == Clock::time_point{}) return false;
        return std::chrono::duration<double>(now - last_).count() <= kInCombatTimerSeconds;
    }

private:
    Clock::time_point last_{};
};

/// The regeneration gate `GameServer::regenerate_character` runs every pool, effect age and class resource through.
/// Returns the seconds since the previous step when one is due (the caller caps a stalled server's step), or 0;
/// `last` is the previous step (zero before the first). A spend never touches `last`, so a cost does not restart
/// the period and class-resource ticks keep their cadence.
inline double regen_step(std::chrono::steady_clock::time_point& last, std::chrono::steady_clock::time_point now) {
    if (last.time_since_epoch().count() == 0) {
        last = now;
        return 0.0;
    }
    const double seconds = std::chrono::duration<double>(now - last).count();
    if (seconds < kStatRegenSeconds) return 0.0;
    last = now;
    return seconds;
}

}  // namespace aoc::world
