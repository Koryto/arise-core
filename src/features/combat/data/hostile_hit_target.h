#pragma once

#include "abilities/ability_catalog.h"
#include "abilities/effect_record_catalog.h"
#include "world/relationships.h"

namespace aoc::combat {

// Recheck every landing against the actual recipient at impact.
// Exported zero type/life masks are unrestricted; missing metadata is unknown.
// The caller supplies the hit's current sight result and current permissions.
bool hostile_hit_target(const abilities::AbilityDefinition* ability,
                           const abilities::EffectHit* hit,
                           const world::HitCandidate& candidate, bool visible);

}  // namespace aoc::combat
