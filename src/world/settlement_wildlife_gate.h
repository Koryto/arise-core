#pragma once
// Caps ungated settlement-layout wildlife spawns that overlap a higher-level
// town's populated streets (#1925).
//
// In node-layouts.json, certain inner-ring wildlife/hostile population sets
// (e.g. Flat_A_Inner_Ring_G_Wolf_Pack in Joeva, New Aela, and Winstead, and
// inner-ring pirate/spider/toad sets in Arisalon, Tangled Post, and Wildport)
// carry no FilteringOverrideRecord in design/node-layout-gates.json even though
// they stand only a few metres from Level-4 town villagers (FO_Node_N4). At
// Node Level 4+, those mobs spawn right inside the settled city streets and
// PopulationHuntingMix turns overlapping Wolf slots into tameable Hunting_Wolf
// spawns inside town.
//
// SettlementWildlifeGate detects any ungated LAYOUT_* placement standing within
// `overlap_radius_cm` of a gated non-guard town citizen whose minimum node level
// is at least `min_settlement_level`, and binds a synthetic upper-level gate
// [0, min_citizen_level - 1] onto `layout_gates` before `world_population_gates`
// merges them and before hunting-mix twins copy their source's gate.

#include "world/monster_population.h"
#include "world/population_gates.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>

namespace aoc::world {

class SettlementWildlifeGate {
public:
    /// Reserved synthetic filter GUID prefix (disjoint from design/node-layout-gates.json
    /// 0xFFE0... and design/population-gates.json 0xFFF0...).
    static constexpr uint64_t kFilterIdPrefix = 0xFFEC000000000000ULL;

    struct Config {
        /// Horizontal overlap distance (cm) between an ungated layout spawn and a
        /// gated non-guard town citizen.
        double overlap_radius_cm = 1500.0;
        /// Minimum node_level_min of a town citizen filter that displaces wildlife.
        int min_settlement_level = 2;
    };

    struct Result {
        size_t gated_rows = 0;
        size_t regions_affected = 0;
        std::map<std::string, size_t> by_region;
    };

    /// Returns true if `region` is a settlement layout region (`LAYOUT_*`).
    static bool is_settlement_layout_region(std::string_view region);

    /// Returns true if `placement` is a settlement guard class (which patrols town
    /// gates and outskirts and therefore does not define interior citizen streets).
    static bool is_guard_class(const NpcPlacement& placement);

    /// Applies upper-level node gates to ungated `LAYOUT_*` placements (and respawn
    /// alternatives) that overlap gated non-guard town citizens in `layout_gates`.
    static Result apply(const MonsterPopulation& layout_population, PopulationGates& layout_gates,
                        const Config& config);
    static Result apply(const MonsterPopulation& layout_population, PopulationGates& layout_gates) {
        return apply(layout_population, layout_gates, Config{});
    }
};

}  // namespace aoc::world
