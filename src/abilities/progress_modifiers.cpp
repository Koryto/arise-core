#include "abilities/progress_modifiers.h"

namespace aoc::abilities {

std::vector<const EffectHit*> cast_modifying_hits(uint64_t ability, const AbilityHitCatalog& hits,
                                                const EffectRecordCatalog& records) {
    constexpr uint8_t kSelf = 1;  // EAffectedTarget::TARGET_Self
    std::vector<const EffectHit*> out;
    const auto* keys = hits.find(ability);
    if (!keys) return out;
    for (const auto& [key, hit_id] : keys->hits) {
        const auto* record = hit_id ? records.hit_by_id(hit_id) : nullptr;
        if (record && !record->progress_modifiers.empty() && (record->targets & kSelf)) out.push_back(record);
    }
    return out;
}

std::vector<const EffectHit*> consuming_hits(const EffectHit& struck, const EffectRecordCatalog& records) {
    std::vector<const EffectHit*> out;
    for (const auto& link : struck.recursive) {
        if (link.targeting != "Default_Self") continue;
        const auto* next = records.hit_by_id(link.hit_id);
        if (next && fires_back_on_self(struck, *next) && !next->removes.empty()) out.push_back(next);
    }
    return out;
}

}  // namespace aoc::abilities
