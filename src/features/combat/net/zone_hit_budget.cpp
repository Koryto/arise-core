#include "features/combat/net/zone_hit_budget.h"

namespace aoc::net {

bool ZoneHitBudget::needs_count(const abilities::LingeringHit& hit,
                                const abilities::EffectRecordCatalog& records) {
    const auto* magnitude = records.magnitude(hit.damage);
    return magnitude && magnitude->stat == "Health"
        && magnitude->value.find("GetNumTargets") != std::string::npos
        && magnitude->value.find("GetHitInProgress") != std::string::npos;
}

void ZoneHitBudget::prepare(const std::vector<abilities::LingeringHit>& hits,
                            const std::vector<world::ZoneCandidate>& candidates,
                            const abilities::EffectRecordCatalog& records, const Allows& allows) {
    targets_.clear();
    for (const auto& hit : hits) {
        if (!needs_count(hit, records)) continue;
        auto& selected = targets_[hit.hit];
        std::set<uint64_t> visited;
        for (const auto& candidate : candidates) {
            if (!candidate.actor || !world::LingeringZones::reaches(hit, candidate)) continue;
            if (!visited.insert(candidate.actor).second) continue;
            if (!allows || allows(hit, candidate.actor)) selected.insert(candidate.actor);
        }
    }
}

std::optional<size_t> ZoneHitBudget::count(const std::string& hit) const {
    const auto found = targets_.find(hit);
    return found == targets_.end() ? std::nullopt : std::optional<size_t>(found->second.size());
}

bool ZoneHitBudget::includes(const std::string& hit, uint64_t actor) const {
    const auto found = targets_.find(hit);
    return found != targets_.end() && found->second.contains(actor);
}

}  // namespace aoc::net
