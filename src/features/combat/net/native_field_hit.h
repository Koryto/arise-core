#pragma once
// A damaging field hit uses the native miss, block and critical sequence before
// evaluating damage. A miss returns only its flag; callers confirm it and
// stop before entering any effect, reaction or pool commit.
#include "net/effect_engine.h"

#include <optional>

namespace aoc::net {

struct FieldHitRolls {
    std::optional<uint16_t> miss, block, critical;
};

std::optional<EffectDamage> native_field_hit(EffectEngine& engine,
    const abilities::EffectHit& hit, const abilities::EffectMagnitude& magnitude, uint64_t actor,
    const world::EffectUse& use, EffectEngine::Clock::time_point now, world::ReactionEvent event,
    const FieldHitRolls& rolls = {});

}  // namespace aoc::net
