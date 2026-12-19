#include "abilities/npc_heal_landing_policy.h"

namespace aoc::abilities {

bool NpcHealLandingPolicy::is_friendly_heal_hit(const EffectHit& hit, const EffectRecordCatalog& records) {
    if ((hit.targets & kTargetSelf) == 0 || (hit.targets & kTargetEnemy) != 0) {
        return false;
    }
    bool has_heal = false;
    for (const auto& name : hit.stat_mods) {
        const auto* magnitude = records.magnitude(name);
        if (!magnitude) {
            continue;
        }
        if (magnitude->stat == "Health") {
            if (!magnitude->heals()) {
                return false;
            }
            has_heal = true;
        }
    }
    return has_heal;
}

bool NpcHealLandingPolicy::heals_allies(const EffectHit& hit) {
    return (hit.targets & kTargetAlly) != 0;
}

}  // namespace aoc::abilities
