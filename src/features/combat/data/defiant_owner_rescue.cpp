#include "features/combat/data/defiant_owner_rescue.h"

#include "abilities/effect_record_catalog.h"
#include "abilities/reaction_catalog.h"

#include <algorithm>

namespace aoc::combat {

namespace {

bool owner_only(const aoc::abilities::ReactionTargets& target) {
    return target.owner && !target.instigator && !target.targets && !target.hit_source
        && !target.hit_instigator && target.others.empty();
}

}  // namespace

bool is_defiant_owner_rescue(const aoc::abilities::EffectRecordCatalog& records,
                            const aoc::abilities::ReactionCatalog& reactions,
                            uint64_t hit, uint64_t reaction, uint64_t owner, uint64_t recipient) {
    if (!owner || owner != recipient || !hit || !reaction) return false;
    const auto* trigger = records.hit("Cleric_DefiantLight_Trigger");
    const auto* marker = records.find("Cleric_DefiantLight_Unkillable");
    if (!trigger || trigger->id != hit || !marker) return false;
    // design/effect-reactions.json: Unkillable -> OwnerIsHit -> Instigator Owner,
    // Target Owner -> Trigger. The separate HitInstigator stun is not a
    // rescue. Native 146116390 has no class gate; its eligible hit and
    // actual Instigator sheet decide the critical roll. Full native body:
    // docs/cleric-fixes.md.
    for (const auto& rule : reactions.reactions_of(marker->id)) {
        if (rule.id != reaction || !rule.events.owner_is_hit
            || !owner_only(rule.instigator) || !owner_only(rule.targets)) continue;
        if (std::any_of(rule.hits.begin(), rule.hits.end(),
                        [hit](const auto& fired) { return fired.id == hit; })) return true;
    }
    return false;
}

}  // namespace aoc::combat
