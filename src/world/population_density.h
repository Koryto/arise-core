#pragma once
// How much of the population stands (config/population-density.json; docs/monster-population.md "Density").
//
// OUR rule, not retail's; shipped off since 2026-11-15 (every slot stands, as retail's records say;
// docs/monster-population.md "Shipped off"). The population files hold where retail CAN stand a creature -- one
// alternative per slot, an area's MinNumSpawns..MaxNumSpawns -- and the server stood every point of it. Retail's
// captures (fixtures/population/retail-sightings.json, 1,243 creatures from 1,153 captures) had a creature at 49 % of
// our point slots where a capture looked, and at 33 % in the PCG wildernesses (2026-11-10; players killing some of
// them accounts for part of that). Retail's own knobs for it (FServerPerformanceConfig RespawnFactor, the population
// service's GlobalNormalRespawnMultiplier, ESpawningPerformanceStrategy) are server settings no file of ours holds, and
// which of a group's points it stands is not in any record.
//
// A density d in (0, 1] keeps each ordinary point slot with probability d, decided by the slot's own key (a hash, not
// the run's random draw), so the same slots stand every restart and the thinning is even across the map. A region's
// density is its own entry in `regions`, else the longest of `prefixes` its name starts with (PCG_), else `default`.
// Never thinned: an area's creatures (their count is already retail's MinNumSpawns..MaxNumSpawns) unless
// `thin_areas`, bosses, rare spawns, the curated supplemental files (`TRADE_`, `VENDOR_`, `STARTER_`, `QUEST_`,
// `HARBOUR_`), and a town's or outpost's non-hostile folk, guards, vendors and quest givers (`town_wildlife` is
// false: `/PCRaces/Node/`, `/PCRaces/Guards/`; plus `/PCRaces/ArtisanshipPOI/`, `/PCRaces/FIllerNPC/`,
// `/PCRaces/FillerNPC/`, `/PCRaces/Quest_NPC_Master`, `/DesignAssets/Quests/`, `#1107`).
//
// By node level (`node_levels`, the user's choice of 2026-11-13, docs/monster-population.md "Density"): a curve per
// prefix ("default" for the rest), Wilderness..Metropolis, read for the level of the node whose zone the slot stands
// in. Retail's captures show one node state only, so the curve is ours; it rises with the node. Under it the slot's own
// hash fraction decides, so a node that grows stands the slots it held plus more, and the start thins only what no
// level stands (`ceiling`). A slot whose node level is not known stands at the region's flat density above.
//
// The strong ones come with the node (`elites_from_node_level`, the user's rule of 2026-11-13): a creature of n stars
// stands only once its node has reached the level named for n (1 star Encampment, 2 Village, 3 Town as shipped); below
// it the slot stands one of its alternatives the node allows, or nothing. Once allowed, elites of `elites_stand` stars
// and up in a prefix's regions always stand: retail had 84 % of the PCG wildernesses' two-star slots up where it looked
// (Kal Torhum a Town then), against 27 % of their plain ones. Dungeons (`dungeons`: the regions named, and those whose
// name holds a marker) stay as they are: their flat density, every star, whatever the node.
#include "world/monster_population.h"

#include <array>
#include <cstddef>
#include <filesystem>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace aoc::world {

struct PopulationDensity {
    double fallback = 1.0;
    std::map<std::string, double> regions;
    std::map<std::string, double> prefixes;   // a region name's start -> its density, the longest match winning
    bool thin_areas = false;
    // Per node level (ENodeLevel 0..6): the prefix's curve, the longest match winning, else "default"'s.
    std::map<std::string, std::array<double, 7>> level_curves;
    std::map<std::string, int> elites_stand;   // a region prefix -> the elite rank from which its creatures always stand
    std::map<int, int> elites_from_node_level;     // a star rank -> the lowest node level (ENodeLevel) it stands at
    std::vector<std::string> dungeon_markers;      // a region whose name holds one is a dungeon
    std::set<std::string> dungeon_regions;         // and these, by their whole name
    std::string problem;   // why the file was not read (whole); empty when it was

    static PopulationDensity load(const std::filesystem::path& path);
    double of(const std::string& region) const;
    /// The curve the region's slots follow by node level; nullptr (flat) for a region with its own entry, one whose
    /// longest matching `prefixes` entry is longer than every matching curve's, or no curves.
    const std::array<double, 7>* curve_of(const std::string& region) const;
    /// The most of the region that stands at any node level: what the start keeps.
    double ceiling(const std::string& region) const;
    /// Never thinned at the start (the list above, and `elites_stand`).
    bool always_stands(const NpcPlacement& placement) const;
    bool dungeon(const std::string& region) const;
    /// Bosses, rare spawns, area creatures, the supplemental files and the non-hostile folk: never thinned or locked.
    bool always_stands_anyway(const NpcPlacement& placement) const;
    /// Whether the node at `node_level` holds back a creature of this many stars (`elites_from_node_level`).
    bool elite_locked(const NpcPlacement& placement, std::optional<uint8_t> node_level) const;
    /// Whether a node's level changes what stands: the level curves or the elites' node levels are set. Without either
    /// a slot's density answer is the same at every level.
    bool level_dependent() const { return !level_curves.empty() || !elites_from_node_level.empty(); }
    /// Whether the slot stands with its node at `node_level` (ENodeLevel; nothing: not known).
    bool stands(const NpcPlacement& placement, std::optional<uint8_t> node_level) const;
};

/// Whether a placement is one of an area's creatures: its id names the area point too
/// ("population:<group>:<instance>:<k>", MonsterPopulation::from_json), a point's does not.
bool area_creature(const NpcPlacement& placement);

/// Whether a slot of a region at density `density` stands: the slot key's FNV-1a hash as a fraction under it.
bool density_keeps(const std::string& slot, double density);

struct PopulationThinning {
    size_t kept = 0, removed = 0;
    std::map<std::string, std::pair<size_t, size_t>> by_region;   // region -> (kept, removed), thinned regions only
};

/// Takes out the slots no node level of their region stands (`ceiling`): their placements, their alternatives and
/// their count.
PopulationThinning thin_population(MonsterPopulation& population, const PopulationDensity& density);

}  // namespace aoc::world
