#pragma once
// What a node's standing buildings give it and the characters in its zone of influence (docs/settlement-building-boons.md):
// the NodeModifications of every Operational building on its plots and of every finished expansion of one
// (BuildingNodeModCatalog, design/building-node-mods.json), read as
//   - the node's skill points (FAoCNodeSummary.NodeSkillPoints): the sum of the mods' SkillPoints, one entry per point type
//     in the order a type is first met walking the plots. Retail's own Joeva reply (pcaps/ui_menu_captures.zip ::
//     aoc_map_open.pcap) carries Fabrication 6, Civic 4, Scholarly 2, Vocational 2 -- exactly that sum over its three Factories,
//     two Trade Bureaus, School of Construction and Farm and their one finished expansion each, and exactly what its
//     service expansions cost: the client subtracts the costs of the ranks it shows bought itself, as it does a
//     character's (docs/experience-progress.md);
//   - the character effects of their ZOIEffects (MayorNodeBoons puts them on, features/commissions/net/mayor_node_boons.h);
//   - the commodities of their CommoditiesToGiveNode, which the node's stockpile gains every generation period.
// Nothing here reads a plot store or a clock: the caller hands the node's plots in (GameServer::settlement_plots).
#include "features/nodes/data/building_node_mods.h"

#include <cstdint>
#include <map>
#include <set>
#include <vector>

namespace aoc::world {

/// One plot of a node, as the boons read it.
struct SettlementPlot {
    uint64_t building = 0;            // NodePlotState::building
    uint8_t state = 0;                // EBuildingState: only Operational (2) gives anything
    std::set<uint64_t> expansions;    // the finished expansions (NodePlots::enabled_expansions)
    int64_t plot = 0;                 // the plot's own guid, in the node layout's plot order (the maintenance bill's lines name it)
};

/// EBuildingState::Operational (client type layout).
inline constexpr uint8_t kSettlementBuildingOperational = 2;

/// The NodeModifications standing for `plots`, in plot order, each building's own before its expansions'.
std::vector<const BuildingNodeMod*> standing_mods(const BuildingNodeModCatalog& catalog, const std::vector<SettlementPlot>& plots);

/// The summed SkillPoints of the standing mods, one entry per type in first-met order (NodeSkillPoints).
std::vector<NodeSkillPoints> settlement_skill_points(const BuildingNodeModCatalog& catalog, const std::vector<SettlementPlot>& plots);

/// Every ZOI effect of the standing mods, once each. An effect two entries name -- the School of Construction's crafting speed,
/// once for everyone and once for citizens -- is held by whoever either entry admits: not citizens only when one entry is
/// not, at the lower of the two minimum ranks.
std::vector<NodeBoonEffect> settlement_zoi_effects(const BuildingNodeModCatalog& catalog, const std::vector<SettlementPlot>& plots);

/// What one generation gives the node's stockpile: CommodityDef -> quantity, summed over the standing mods.
std::map<uint64_t, int32_t> settlement_commodities(const BuildingNodeModCatalog& catalog, const std::vector<SettlementPlot>& plots);

}  // namespace aoc::world
