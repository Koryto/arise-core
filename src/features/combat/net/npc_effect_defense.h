#pragma once

#include "world/npc_combat.h"

namespace aoc::world { struct ReactionEvent; }

namespace aoc::net {

class EffectEngine;

struct NpcDamageResult {
    world::NpcStrike strike;
    double computed = 0;
    float absorbed = 0;
    bool floored = false;
    bool would_kill = false;
    bool incoming_notified = false;
};

// No mutation without a live held TempHealth shield or native unkillable flag;
// the NPC-on-NPC caller then keeps its original damage path unchanged.
std::optional<NpcDamageResult> apply_npc_effect_defenses(world::NpcCombatWorld& actors, EffectEngine& effects,
    uint64_t victim, double raw_amount, bool guard_lethal_floor, uint64_t attacker,
    world::ReactionEvent event, std::chrono::steady_clock::time_point now);

}  // namespace aoc::net
