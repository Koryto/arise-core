#pragma once
// What a settlement building and its finished expansions give their node while the building stands, as design data
// (design/building-node-mods.json, written by design generator out of CacheDB;
// docs/settlement-building-boons.md).
//
// FBuildingRecordBase.NodeModificationsIds and FExpansionRecordBase.NodeModificationsIds (client type layout,
// :31820) name t213 NodeModifications. Each one gives its node skill points (SkillPoints: the Factory 1 Node_Fabrication, the
// Memorial Site 1 Node_Cultural), and through its t209 node effects commodities for the node's stockpile (CommoditiesToGiveNode:
// the Factory's Weapons, Materials and Tools T1) and character effects for whoever stands in the node's zone of influence
// (ZOIEffects: the Factory's "Hardened Picks" mining speed, the Memorial Site's "Essence Font" health and death penalty). The
// service buildings' expansion ranks spend the points (FSkillRankRecordBase.SkillCost.SkillPointCosts): `rank_cost`.
#include "features/commissions/data/mayor_node_reward_catalog.h"

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::world {

/// One FSkillPointContainer of the node's own point types (design/leveling-types.json: Node_Civic .. Node_Vocational).
struct NodeSkillPoints {
    uint64_t type = 0;   // FSkillPointTypeId's record id
    std::string type_name;
    int32_t quantity = 0;
    bool operator==(const NodeSkillPoints&) const = default;
};

/// One FNodeCommodity of a node effect's CommoditiesToGiveNode: a CommodityDef and how many.
struct NodeCommodityGift {
    uint64_t commodity_def = 0;
    std::string name;
    int32_t quantity = 0;
};

/// A t213 NodeModification a building or an expansion gives.
struct BuildingNodeMod {
    uint64_t mod = 0;
    std::string name;
    std::vector<NodeSkillPoints> skill_points;
    std::vector<NodeCommodityGift> commodities;
    std::vector<NodeBoonEffect> effects;
};

class BuildingNodeModCatalog {
public:
    /// Throws std::runtime_error when the file cannot be read or is malformed.
    static BuildingNodeModCatalog load(const std::filesystem::path& path);
    static BuildingNodeModCatalog from_json(const nlohmann::json& document);

    /// The modifications a building / an expansion record names, in order; empty for one that names none.
    const std::vector<uint64_t>& building_mods(uint64_t building) const;
    const std::vector<uint64_t>& expansion_mods(uint64_t expansion) const;
    /// The modification, null when no building or expansion names it.
    const BuildingNodeMod* mod(uint64_t mod) const;
    /// The node skill points a skill rank costs; empty for one that costs none.
    const std::vector<NodeSkillPoints>& rank_cost(uint64_t rank) const;

    /// Retail's NodePassiveIncomeTimeInterval in seconds (design "passive_income", the client's DefaultAoCRecordConstants.ini via
    /// design generator --record-constants): Node Resource Generation's period. nullopt in a file without it.
    std::optional<double> passive_income_seconds() const { return passive_income_seconds_; }

    size_t buildings() const { return buildings_.size(); }
    size_t expansions() const { return expansions_.size(); }
    size_t mods() const { return mods_.size(); }

private:
    std::map<uint64_t, std::vector<uint64_t>> buildings_;
    std::map<uint64_t, std::vector<uint64_t>> expansions_;
    std::map<uint64_t, BuildingNodeMod> mods_;
    std::map<uint64_t, std::vector<NodeSkillPoints>> rank_costs_;
    std::optional<double> passive_income_seconds_;
};

}  // namespace aoc::world
