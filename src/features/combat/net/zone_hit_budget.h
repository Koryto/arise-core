#pragma once

#include "abilities/effect_record_catalog.h"
#include "abilities/lingering_zone_catalog.h"
#include "world/lingering_zones.h"

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace aoc::net {

// A zone's Health magnitude can share one amount among its hit's targets.
// Keep that target set before anyone is healed, killed or given an effect.
// Divine Flare's two magnitudes explicitly read GetNumTargets(GetHitInProgress())
// (design/effect-records.json:97922, :101687; docs/cleric-fixes.md).
class ZoneHitBudget {
public:
    using Allows = std::function<bool(const abilities::LingeringHit&, uint64_t)>;

    static bool needs_count(const abilities::LingeringHit& hit,
                            const abilities::EffectRecordCatalog& records);
    void prepare(const std::vector<abilities::LingeringHit>& hits,
                 const std::vector<world::ZoneCandidate>& candidates,
                 const abilities::EffectRecordCatalog& records, const Allows& allows);
    std::optional<size_t> count(const std::string& hit) const;
    bool includes(const std::string& hit, uint64_t actor) const;

private:
    std::map<std::string, std::set<uint64_t>> targets_;
};

}  // namespace aoc::net
