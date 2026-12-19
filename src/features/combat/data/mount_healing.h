#pragma once

namespace aoc::abilities {
struct AbilityDefinition;
struct EffectHit;
}
namespace aoc::world {
struct HitCandidate;
struct MountVitals;
}

namespace aoc::combat {

bool friendly_mount_target(const abilities::AbilityDefinition& ability,
                         const abilities::EffectHit& hit, const world::HitCandidate& candidate);

float restore_mount_vitals(world::MountVitals& vitals, float amount);

}  // namespace aoc::combat
