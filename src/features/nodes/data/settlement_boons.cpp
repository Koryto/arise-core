#include "features/nodes/data/settlement_boons.h"

#include <algorithm>

namespace aoc::world {

std::vector<const BuildingNodeMod*> standing_mods(const BuildingNodeModCatalog& catalog, const std::vector<SettlementPlot>& plots) {
    std::vector<const BuildingNodeMod*> out;
    const auto add = [&](const std::vector<uint64_t>& ids) {
        for (const auto id : ids)
            if (const auto* mod = catalog.mod(id)) out.push_back(mod);
    };
    for (const auto& plot : plots) {
        if (plot.state != kSettlementBuildingOperational || !plot.building) continue;
        add(catalog.building_mods(plot.building));
        for (const auto expansion : plot.expansions) add(catalog.expansion_mods(expansion));
    }
    return out;
}

std::vector<NodeSkillPoints> settlement_skill_points(const BuildingNodeModCatalog& catalog, const std::vector<SettlementPlot>& plots) {
    std::vector<NodeSkillPoints> out;
    for (const auto* mod : standing_mods(catalog, plots))
        for (const auto& points : mod->skill_points) {
            auto it = std::find_if(out.begin(), out.end(), [&](const NodeSkillPoints& p) { return p.type == points.type; });
            if (it == out.end()) out.push_back(points);
            else it->quantity += points.quantity;
        }
    return out;
}

std::vector<NodeBoonEffect> settlement_zoi_effects(const BuildingNodeModCatalog& catalog, const std::vector<SettlementPlot>& plots) {
    std::vector<NodeBoonEffect> out;
    for (const auto* mod : standing_mods(catalog, plots))
        for (const auto& effect : mod->effects) {
            auto it = std::find_if(out.begin(), out.end(), [&](const NodeBoonEffect& e) {
                return e.effect == effect.effect && e.characters == effect.characters;
            });
            if (it == out.end()) {
                out.push_back(effect);
                continue;
            }
            it->citizen_only = it->citizen_only && effect.citizen_only;
            it->min_rank = std::min(it->min_rank, effect.min_rank);
        }
    return out;
}

std::map<uint64_t, int32_t> settlement_commodities(const BuildingNodeModCatalog& catalog, const std::vector<SettlementPlot>& plots) {
    std::map<uint64_t, int32_t> out;
    for (const auto* mod : standing_mods(catalog, plots))
        for (const auto& gift : mod->commodities) out[gift.commodity_def] += gift.quantity;
    return out;
}

}  // namespace aoc::world
