#pragma once

#include "world/pet_vessel.h"

#include <optional>

namespace aoc::world { struct ReactionEvent; }

namespace aoc::net {
class EffectEngine;
class PetEffectWorld;

struct CompanionDamageResult {
    float absorbed = 0;
    float health_damage = 0;
    bool would_kill = false;
    bool incoming_notified = false;
    float requested_damage = 0;
};

// The actual health field must belong to actors' sink. Defiant dispatches
// its Owner rescue after the lethal floor is applied, and that reaction
// restores this same live pool. A temporary copy would lose the rescue.
std::optional<CompanionDamageResult> apply_companion_effect_defenses(PetEffectWorld& actors, EffectEngine& effects,
    float& health, uint64_t victim, float amount, uint64_t attacker,
    world::ReactionEvent event, std::chrono::steady_clock::time_point now,
    std::optional<float> requested_amount = std::nullopt);

// Called after the existing Summoner Guard/rounding. An unprotected pet keeps
// the legacy route. Held TempHealth, Guardian Brace and native unkillable flags use this route.
std::optional<CompanionDamageResult> apply_pet_effect_defenses(PetEffectWorld& actors, EffectEngine& effects,
    world::PetPools& pools, uint64_t victim, float amount, uint64_t attacker,
    world::ReactionEvent event, std::chrono::steady_clock::time_point now);

}  // namespace aoc::net
