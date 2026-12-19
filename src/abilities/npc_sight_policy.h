#pragma once
// Cast-time line-of-sight requirement policy for NPC StateTree combat plans.
//
// Some NPC caster spells (e.g. `ClayDunzenkell_Mage_ChainShock`,
// `ConstructDunzenkell_Mage_ArcaneBolt`, `Dunir_Mage_ArcaneBolt`) omit the
// ability-level `bCheckTargetValidity && bPerformLoSCheck` pair in
// `design/ability-los.json` (`los_at_use == false`), while their hit targeting
// records enforce `line_of_sight == true` and their StateTree chase sets
// `bCheckLOSAtArrival == true`. Without checking hit-time LOS before starting
// the cast, `fight_with_plan` repeatedly picks the spell through a wall/pillar
// so `!chosen` never triggers `sight_chase_stop` and every cast misses at
// landing in an infinite loop.

#include "abilities/npc_attack_catalog.h"

namespace aoc::abilities {

/// Decides whether an NPC StateTree option requires line of sight before casting.
class NpcSightPolicy final {
public:
    /// Returns true if the ability requires line of sight at cast time: either
    /// its own record asks `ability_los_at_use`, or the creature's StateTree
    /// chase enforces `chase_checks_los_at_arrival` and at least one offensive
    /// (non-Self) landing of `swing` requires line of sight on hit.
    static bool requires_los_to_cast(bool ability_los_at_use,
                                     bool chase_checks_los_at_arrival,
                                     const NpcSwing& swing) noexcept;
};

}  // namespace aoc::abilities
