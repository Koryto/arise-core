#include "abilities/impact_landing.h"

#include <algorithm>
#include <cmath>

namespace aoc::abilities {

std::vector<ImpactLanding> impact_landings(int impact_key, int projectile,
                                           const std::vector<ImpactExtra>& extras, const ImpactReads& reads) {
    std::vector<ImpactLanding> out;
    // A key whose own record rules the enemy out lands nothing here at all:
    // a Bard song's or dance's fifth notify is one of these, and the last of
    // its four real landings had been getting a second, doubled one.
    if (!reads.excludes_enemy(impact_key)) {
        auto damage = reads.damage(impact_key, projectile);
        const auto inputs = reads.inputs_of ? reads.inputs_of(damage) : std::nullopt;
        // A key with no damage of its own still lands when its own record
        // asked for that -- `Mage_Blizzard`'s Chilled blow, confirmed for its
        // own effect rather than dropped.
        const bool native = reads.damage_at_landing && reads.damage_at_landing(impact_key, projectile, 0);
        const bool bare = !native && damage <= 0 && reads.lands_bare(impact_key, projectile);
        if (damage > 0 || bare || native) {
            // A charged ability is queued at full charge and taken down by
            // the release, because a release is what may not arrive.
            if (reads.full_charge)
                damage = std::max(1, static_cast<int32_t>(
                    std::lround(damage * reads.full_charge->second / reads.full_charge->first)));
            out.push_back({impact_key, projectile, damage, bare, 0, inputs});
        }
    }
    // What else the notify fires at this enemy, whether or not its own key
    // was for it: its own blow where the damage export reads one under that
    // key, otherwise a landing that moves nothing -- confirmed with no stat
    // mod, its effects and its recursion.
    for (const auto& extra : extras) {
        const int32_t blow = extra.damages ? reads.damage(extra.key, 0) : 0;
        const bool native = reads.damage_at_landing && reads.damage_at_landing(extra.key, 0, extra.record_id);
        out.push_back({extra.key, 0, blow, !native && blow <= 0, extra.record_id,
                       extra.damages && reads.inputs_of ? reads.inputs_of(blow) : std::nullopt});
    }
    return out;
}

}  // namespace aoc::abilities
