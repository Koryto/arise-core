#include "features/combat/data/untimed_landing.h"

#include "abilities/damage_catalog.h"
#include "abilities/reaction_catalog.h"

namespace aoc::abilities {

const HitRow* untimed_enemy_landing(uint64_t ability, const DamageCatalog& damage,
                                    const ReactionCatalog& reactions) {
    // Tank_Reflect has no hit notifies; Tank_Reflect_Trigger delivers its
    // Tank_Deflect_Reflect_Hit only when OwnerIsHit passes. Retail confirms
    // only that reflected landing (docs/re/client-end-ability/
    // retail-ability-component-blocks-tank-165606.txt:271-272 and
    // docs/game/explain/tank/Tank_Reflect.txt:65-68).
    const auto* landing = damage.own_landing(ability, 0);
    return landing && !reactions.delivers(landing->hit_id) ? landing : nullptr;
}

}  // namespace aoc::abilities
