#include "abilities/pet_kit_stats.h"

#include "stats/stat_design_data.h"

#include <string_view>

namespace aoc::abilities {

std::vector<uint64_t> standing_kit_effects(
    const std::map<uint64_t, uint32_t>& kit_effects,
    const std::map<uint64_t, std::chrono::steady_clock::time_point>& kit_effect_until,
    std::chrono::steady_clock::time_point now) {
    std::vector<uint64_t> out;
    for (const auto& [id, item] : kit_effects) {
        (void)item;
        const auto until = kit_effect_until.find(id);
        if (until == kit_effect_until.end() || !until->second.time_since_epoch().count() || until->second > now)
            out.push_back(id);
    }
    return out;
}

double standing_evasion(const std::vector<uint64_t>& effects, const EffectRecordCatalog& records,
                        NpcSchool school) {
    const std::string_view own = school == NpcSchool::Magical ? "MagicalEvasion" : "PhysicalEvasion";
    double total = 0;
    for (const auto id : effects) {
        const auto* record = records.find_by_id(id);
        if (!record) continue;
        for (const auto& name : record->stat_mods) {
            const auto* magnitude = records.magnitude(name);
            if (!magnitude || (magnitude->stat != "Evasion" && magnitude->stat != own)) continue;
            if (const auto value = aoc::stats::literal_bound(magnitude->value)) total += *value;
        }
    }
    return total;
}

}  // namespace aoc::abilities
