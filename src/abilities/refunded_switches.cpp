#include "abilities/refunded_switches.h"

#include <algorithm>
#include <string>

namespace aoc::abilities {

std::vector<uint64_t> switched_self_effect_ids(uint64_t ability, const AbilityHitCatalog& hits,
                                               const EffectRecordCatalog& records) {
    // EAffectedTarget's Self bit (`EffectHit::targets`).
    constexpr uint8_t kSelf = 1;
    std::vector<uint64_t> ids;
    const auto* keys = hits.find(ability);
    if (!keys) return ids;
    std::vector<const EffectHit*> own;
    for (const auto& [key, id] : keys->hits)
        if (const auto* hit = records.hit_by_id(id)) own.push_back(hit);
    for (const auto* on : own) {
        if (!(on->targets & kSelf)) continue;
        for (const auto& applied : on->effects) {
            const auto* record = records.find_by_id(applied.effect_id);
            if (!record || !record->infinite_duration) continue;
            if (std::find(ids.begin(), ids.end(), record->id) != ids.end()) continue;
            const bool switched_off = std::any_of(own.begin(), own.end(), [&](const EffectHit* off) {
                const bool own_tick =
                    std::find(record->tick.begin(), record->tick.end(), off->name) != record->tick.end();
                return off != on && !own_tick
                    && std::find(off->removes.begin(), off->removes.end(), record->name) != off->removes.end();
            });
            if (switched_off) ids.push_back(record->id);
        }
    }
    return ids;
}

}  // namespace aoc::abilities
