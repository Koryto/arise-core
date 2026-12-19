#pragma once
// A creature's health regeneration (docs/creature-ai.md, "Health"; hotfix 2,
// stage 2, R13; `heal.regeneration`).
//
// Retail regenerates every NPC at its HealthRegeneration rate, in and out of
// combat and while it leashes: NPC_Base's HealthRegeneration is
// HealthRegenerationRating / Coeff_Regen (250) x 1 -- the x5 out-of-combat
// bonus is only for a CharacterType of 1 to 1.15 or 4, and NPC_Base sets -1
// (design/stat-definitions.json, SEEN) -- and the Health stat's own RegenRate
// is that stat, per second (`NpcStatCatalog::health_regen_per_second`). A
// level three Goblin_Gravehide regains 0.597 a second, a level seventeen
// rank-one Bear 8.99.
//
// This server's NPC health is a whole number (world/npc_combat.h), so the
// fraction is carried per creature from one second to the next: ten seconds
// of a Gravehide's 0.597 are five whole points with 0.97 carried. The server
// ticks this once a second (`GameServer::tick_npc_regeneration`) and tells
// every watcher the new health.
//
// Pure: no server, no clock of its own. `test_npc_regen` runs it.
#include "world/npc_combat.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>

namespace aoc::world {

/// Whether a creature regains health at all now: alive, not a training
/// dummy (`!spawn dummy` keeps whatever it was beaten down to, so a player
/// can read their damage off it), and short of its maximum.
inline bool regenerates(const NpcCombatant& npc) {
    return npc.alive() && !npc.dummy && npc.health < npc.max_health;
}

class NpcRegeneration {
public:
    /// How often the server ticks it.
    static constexpr double kPeriodSeconds = 1.0;
    /// The longest one tick counts, so a server that stalled does not heal a
    /// creature for the stall.
    static constexpr double kLongestElapsedSeconds = 5.0;

    /// `rate_per_second` for `elapsed_s` onto `actor`'s carry: the whole
    /// points it comes to, taken off the carry, which keeps the fraction.
    int32_t accrue(uint64_t actor, double rate_per_second, double elapsed_s) {
        if (!(rate_per_second > 0) || !(elapsed_s > 0)) return 0;
        auto& carry = carry_[actor];
        carry += rate_per_second * std::min(elapsed_s, kLongestElapsedSeconds);
        const double whole = std::floor(carry + 1e-9);
        if (whole < 1) return 0;
        carry = std::max(0.0, carry - whole);
        return whole > 2e9 ? 2000000000 : static_cast<int32_t>(whole);
    }
    /// What `actor` carries toward its next whole point.
    double carry(uint64_t actor) const {
        const auto it = carry_.find(actor);
        return it == carry_.end() ? 0.0 : it->second;
    }
    /// Forgotten: a death, a respawn, a creature back at full health.
    void forget(uint64_t actor) { carry_.erase(actor); }
    size_t size() const { return carry_.size(); }

private:
    std::map<uint64_t, double> carry_;
};

}  // namespace aoc::world
