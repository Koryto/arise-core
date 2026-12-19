#pragma once
// World-space scale policy for NPC targeting volumes.
//
// In UE5, creature blueprints author `DefaultScale` (`MonsterDefinition::scale`,
// e.g. `CrawlerAutomata_C = 4.0`, `Spider_Giant_C = 2.0`, `Goblin_Flayer_C = 2.0`,
// `FlameElemental_C = 1.8`, `RockElemental_C = 1.25`), which scales actor-local
// targeting volumes (`FTargetingVolumeData`) alongside the actor's capsule.
// StateTree distance gates (`within_cm`, `chase.arrival_cm`) are already authored
// in world cm, so only hit-volume geometry (`volumes_forward_reach_cm`,
// `in_volumes`, `target_volume_contains_player`) should be multiplied by the
// creature's `DefaultScale`.

namespace aoc::abilities {

/// Computes the world-space scale factor for an NPC's hit-volume geometry.
class NpcVolumeScalePolicy final {
public:
    /// Returns `melee_reach_scale * sanitized_actor_scale`, where any non-finite
    /// or non-positive scale input defaults safely to `1.0`.
    static double effective_volume_scale(double melee_reach_scale,
                                         double actor_default_scale) noexcept;
};

}  // namespace aoc::abilities
