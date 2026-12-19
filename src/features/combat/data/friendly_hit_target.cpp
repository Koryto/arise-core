#include "features/combat/data/friendly_hit_target.h"

namespace aoc::combat {

bool field_hit_target(const abilities::AbilityDefinition* ability,
                       const abilities::EffectHit* hit, const world::HitCandidate& candidate) {
    return ability && hit && hit->applicable_types && hit->life_states
        && world::hit_is_for(hit->targets, *hit->applicable_types, *hit->life_states, candidate);
}

bool friendly_hit_target(const abilities::AbilityDefinition&,
                            const abilities::EffectHit& hit, const world::HitCandidate& candidate) {
    if (!hit.applicable_types || !hit.life_states
        || !(candidate.permissions & world::combat_action::kHelp)) return false;
    auto friendly = candidate;
    friendly.permissions &= world::combat_action::kHelp;
    return world::hit_is_for(hit.targets, *hit.applicable_types, *hit.life_states, friendly);
}

bool friendly_creature_target(const abilities::AbilityDefinition* ability,
                                 const abilities::LingeringHit& applied,
                                 const abilities::EffectHit* hit, bool healing,
                                 const world::HitCandidate& candidate) {
    const bool help_only = applied.whom_read
        && (applied.targets & (world::affected_target::kAlly | world::affected_target::kParty))
        && !(applied.targets & world::affected_target::kEnemy);
    if (!healing && !help_only) return true;
    return ability && hit && friendly_hit_target(*ability, *hit, candidate);
}

}  // namespace aoc::combat
