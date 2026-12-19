#include "features/combat/data/mount_healing.h"

#include "features/combat/data/friendly_hit_target.h"
#include "world/mount_vitals.h"

#include <algorithm>
#include <cmath>

namespace aoc::combat {

bool friendly_mount_target(const abilities::AbilityDefinition& ability,
                         const abilities::EffectHit& hit, const world::HitCandidate& candidate) {
    // Mount_Base derives BaseCharacter, not PC/NPC/Vehicle: native type
    // filter protocol-ref, documented by world/mount_vitals.h:221.
    return !candidate.player && !candidate.is_source && candidate.alive && hit.applicable_types
        && world::hit_applies_to_mount(*hit.applicable_types)
        && friendly_hit_target(ability, hit, candidate);
}

float restore_mount_vitals(world::MountVitals& vitals, float amount) {
    if (vitals.dead || !std::isfinite(amount) || !(amount > 0)
        || !std::isfinite(vitals.health) || !(vitals.health > 0)
        || !std::isfinite(vitals.max) || !(vitals.max > vitals.health)) return 0;
    const float restored = std::min(amount, vitals.max - vitals.health);
    vitals.health += restored;
    return restored;
}

}  // namespace aoc::combat
