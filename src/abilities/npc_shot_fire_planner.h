#pragma once
// Multi-projectile launch planner for NPC ranged shots.
//
// `NpcAttackCatalog::resolve_shot` previously extracted only the single earliest
// entry from `AbilityTiming::Step::fires`, silently dropping every subsequent
// projectile in multi-fire abilities such as `RockElemental_RockThrow` (2 rocks),
// `Bandit_Musician_Discordance` (3 shots), `AnimatedArmor_Blaster_ArcaneBolt` (2),
// `GoblinShaman_OozingBombScatter` (4), and `Zombie_Disease_Infected_PlagueVomit` (2).
//
// `NpcShotFirePlanner` extracts every projectile launch from a step in
// chronological order (falling back to a single launch at `t = 0` when a step
// has speeds but no fire notifies, e.g. `Bandit_Healer_DivineShot`).

#include "abilities/timing_catalog.h"

#include <vector>

namespace aoc::abilities {

/// Extracts ordered projectile launch descriptors for an NPC shot step.
class NpcShotFirePlanner final {
public:
    struct Launch {
        int key = 0;
        float at = 0.0f;
    };

    /// Maximum time gap (seconds) between fires belonging to the same simultaneous
    /// scatter/fan salvo (e.g. `GoblinShaman_OozingBombScatter` firing 4 bombs
    /// within 1.3 ms). Simultaneous salvo fires collapse to one landing per salvo,
    /// while sequential throws (`RockElemental_RockThrow` 0.935 s apart,
    /// `Bandit_Musician_Discordance` ~0.3 s apart) each emit their own landing.
    static constexpr float kSimultaneousSalvoWindowS = 0.05f;

    /// Returns ordered projectile launches for `step`, collapsing simultaneous
    /// scatter salvos (`<= 50 ms`) and preserving sequential multi-fire volleys.
    /// Returns an empty vector if `step.speeds` is empty.
    static std::vector<Launch> launches(const AbilityTiming& step);
};

}  // namespace aoc::abilities
