#include "features/combat/data/hostile_hit_target.h"

namespace aoc::combat {

bool hostile_hit_target(const abilities::AbilityDefinition* ability,
                           const abilities::EffectHit* hit,
                           const world::HitCandidate& candidate, bool visible) {
    if (!ability || !hit || !hit->applicable_types || !hit->life_states || !visible
        || !(candidate.permissions & world::combat_action::kHarm)) return false;
    auto hostile = candidate;
    hostile.permissions &= world::combat_action::kHarm;
    return world::hit_is_for(hit->targets, *hit->applicable_types, *hit->life_states, hostile);
}

}  // namespace aoc::combat
