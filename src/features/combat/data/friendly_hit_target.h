#pragma once

#include "abilities/ability_catalog.h"
#include "abilities/effect_record_catalog.h"
#include "abilities/lingering_zone_catalog.h"
#include "world/relationships.h"

namespace aoc::combat {

// Help routing uses the hit's native target/type/life masks for every class.
// Missing masks are not all types.
bool friendly_hit_target(const abilities::AbilityDefinition& ability,
                            const abilities::EffectHit& hit, const world::HitCandidate& candidate);
// Fields use their actual native target/type/life masks. Missing
// metadata never inherits the generic zone's unknown-creature fallback.
bool field_hit_target(const abilities::AbilityDefinition* ability,
                        const abilities::EffectHit* hit, const world::HitCandidate& candidate);

// The shared zone reach hands a relationship-undefined creature only hits
// for enemies or prey, or Party hits when it is in the owner's party
// (LingeringZones::reaches). Healing/help-only hits
// additionally require actual Help.
bool friendly_creature_target(const abilities::AbilityDefinition* ability,
                                 const abilities::LingeringHit& applied,
                                 const abilities::EffectHit* hit, bool healing,
                                 const world::HitCandidate& candidate);

}  // namespace aoc::combat
