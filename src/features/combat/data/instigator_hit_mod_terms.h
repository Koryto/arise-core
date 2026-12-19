#pragma once
// Standing effects whose HitMod trigger references GetEffectInstigator() and binds DamageMod's
// DamageMult term (e.g. Tank_Taunt_DamageReduction, Status_Humiliated in design/effect-reactions.json)
// scale damage dealt to targets other than whoever applied the effect.
#include "world/npc_effect_context.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace aoc::combat {

// No matching live source entry returns 1. An active entry whose donor or
// exported expression cannot be resolved refuses instead of guessing.
std::optional<float> instigator_hit_mod_damage_multiplier(
    const abilities::ReactionCatalog& reactions, const stats::StatDesignData& design,
    const world::EffectUse& source, const world::EffectTargetView& target,
    uint64_t instigator_actor, uint64_t target_actor,
    const std::function<uint64_t(const std::string&)>& actor_of,
    std::chrono::steady_clock::time_point now);

} // namespace aoc::combat
