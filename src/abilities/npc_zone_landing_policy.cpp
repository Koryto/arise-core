#include "abilities/npc_zone_landing_policy.h"

#include <string>
#include <vector>

namespace aoc::abilities {

const LingeringZone* NpcZoneLandingPolicy::placeable_zone_for_hit(const EffectHit& hit,
                                                                  const EffectRecordCatalog& records,
                                                                  const LingeringZoneCatalog* zones) {
    if (!zones || hit.name.empty()) return nullptr;
    const auto recursion_of = [&](const std::string& hit_name) {
        std::vector<std::string> next;
        if (const auto* current = records.hit(hit_name)) {
            for (const auto& link : current->recursive) {
                if (!link.hit.empty()) {
                    next.push_back(link.hit);
                } else if (const auto* linked = link.hit_id ? records.hit_by_id(link.hit_id) : nullptr) {
                    next.push_back(linked->name);
                }
            }
        }
        return next;
    };
    for (const auto* zone : zones->spawned_through(hit.name, recursion_of)) {
        if (zone && zone->placeable()) return zone;
    }
    return nullptr;
}

}  // namespace aoc::abilities
