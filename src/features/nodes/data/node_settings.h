#pragma once
// config/nodes.json: this server's own node settings, read once by GameServer::start() (native mode) -- a
// server-owned config file, the same "our own deviation in our own file" rule plots_tuning.h follows.
//
// minimum_level: a floor under the level of every node on Verra_World_Master but the harbours (protocol notes
// "A minimum level"). At every server start, before the node layouts are built and before any client can connect,
// each one stored below it is raised to it the way `!nodelevel` sets a level -- saved, its experience clamped into
// the level's span (NodeLevelService::raise_to_minimum). A node at or above it keeps its level. 0-6 (ENodeLevel:
// 1 Crossroads ... 6 Metropolis); 0 is off, retail's own start, where every node is Wilderness until it earns more
// and a `!nodelevel <node> 0` sticks across a restart. The shipped file says 1. It lifts the 26 settlements and the ten
// Default nodes that never show one (Lionhold, Samia's Hope, Aven's End, Bonfire, Hammerrest, the three artisan
// outposts, Mt. Dun, the Open Ocean), whose level shows on the map and changes nothing in the world.
//
// minimum_level_harbours: whether the floor also lifts the harbours -- the nine harbours and the Turquoise Sea Trading
// Post, the ten nodes whose design data details Wilderness (CityNodeRecord::details_level(0)). Off as shipped: their
// layout is drawn for Wilderness -- a harbour at Crossroads loses its set dressing, the trading post's buildings change.
//
// experience: what normal play pays a node (docs/node-growth.md "Sources built"), the raw amounts before the
// player-level modifier retail multiplies them by (NodeGrowthPlayerLevelModTable, StaticDesignTable.json:52, indexed by the
// player's level 0..10, the last entry for 10 and above; read in hundredths). docs/node-growth.md "The player-level
// modifier" has where each number is. gather = the Harvest curve at X=0, kill = Base_Kill_Node_Activity
// (times the creature's reward multiplier), caravan = a finished wagon turn-in (OUR OWN value, retail has none: the
// Quest curve at X=0, the same as a commission), caravans = whether a turn-in pays at all, public_works = whether
// finishing a Public Works project pays its building's CompletionNodeExperience. Commissions and story quests carry
// their own raw amounts (design/commissions.json, config/story-quests.json) and get the same modifier.
//
// building_resource_seconds: Node Resource Generation -- how often a standing building's CommoditiesToGiveNode reach its node's
// stockpile, the Factory's Weapons, Materials and Tools T1, the Farm's Food T1 and Alchemy T3 (features/nodes/net/
// settlement_generation.h, docs/settlement-building-boons.md "Node Resource Generation"), on the clock's whole multiples of it.
// Whole seconds, 0 off. The shipped 3600 is retail's NodePassiveIncomeTimeInterval (the client's DefaultAoCRecordConstants.ini,
// design/building-node-mods.json passive_income: the constant PROVEN, that it times this INFERRED).
// building_resource_cap: the most of one item a generation fills a stockpile to; 0 none (int32). Retail's is UNKNOWN; shipped 0.
// building_resource_push: whether the node's online mayors get the commodity list (256) again after a payout. Retail's is
// UNKNOWN; shipped true, and true when the key is missing.
//
// max_level_nodes: how many settlements of the map may stand at the maximum level (Town) at once -- retail's
// MaxNumOfMaxLevelNodes, 5 (CacheDB MaxLevelVassalshipDef). A Village whose experience reaches Town while that many stand
// waits at 100 percent (NodeExperience::level_after). 0 lifts the cap.
//
// maintenance: the weekly upkeep of the standing service buildings (node_maintenance.h, docs/settlement-building-boons.md
// "Maintenance"). `anchor` is one due instant in Unix seconds, `frequency_weeks` the whole weeks between two (retail's
// ServiceBuildingMaintenanceFrequencyInWeeks, classes.hpp:48604). The shipped anchor, 1771484649 (Thu 2026-02-19 07:04:09 UTC), is the
// TimeUntilNextMaintenance retail's node summaries carry (protocol notes:886): that it is a due instant of this schedule is
// INFERRED. An unpaid building is logged and recorded, nothing else changes.
//
// vassalship: when a node advances, the nodes it takes as vassals, and what holds a vassal back (node_vassalship.h,
// protocol notes "Vassalship"). Off when the object is absent.
//
//     { "minimum_level": 1, "minimum_level_harbours": false, "building_resource_seconds": 3600, "building_resource_cap": 0,
//       "building_resource_push": true, "max_level_nodes": 5,
//       "maintenance": { "anchor": 1771484649, "frequency_weeks": 1 },
//       "experience": { "player_level_mod": [0.79, 0.79, 0.83, 0.87, 0.91, 0.95, 1.0, 1.03, 1.07, 1.11, 1.15],
//                       "gather": 25, "kill": 34, "caravan": 270, "caravans": true, "public_works": true },
//       "vassalship": { "enabled": true, "minimum_level_to_acquire": 3, "max_vassals": 10,
//                       "region_size_at_level": [1, 1, 1, 2, 5, 11, 255], "acquire": "region",
//                       "region_required": false, "settlements_only": true } }
#include "features/nodes/data/node_experience.h"
#include "features/nodes/data/node_vassalship.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>

namespace aoc::world {

/// What normal play pays a node, before the Town cap and the vassalship. The defaults are retail's (docs/node-growth.md
/// cites each), but caravan, which is this server's own.
struct NodeXpRules {
    std::array<int32_t, 11> player_level_mod_percent{79, 79, 83, 87, 91, 95, 100, 103, 107, 111, 115};
    int32_t gather = 25;
    int32_t kill = 34;
    int32_t caravan = 270;
    bool caravans = true;
    bool public_works = true;

    /// The modifier, in hundredths, for a player of `level` (below 0 reads as 0, above 10 as 10).
    int32_t modifier_percent(int32_t level) const {
        const auto last = static_cast<int32_t>(player_level_mod_percent.size()) - 1;
        return player_level_mod_percent[static_cast<size_t>(level < 0 ? 0 : (level > last ? last : level))];
    }
    /// `raw` x the modifier, truncated: a commission's 270 is 310 at level 10, a harvest's 25 is 28.
    int64_t scale(int64_t raw, int32_t level) const { return raw * modifier_percent(level) / 100; }
    /// A kill of a creature whose reward multiplier is `multiplier`: kill x multiplier x the modifier, truncated.
    int64_t kill_amount(float multiplier, int32_t level) const {
        const float raw = static_cast<float>(kill) * multiplier;  // truncated like the kill XP (docs/abilities.md:1750-1756)
        const int32_t percent = modifier_percent(level);
        const double scaled = static_cast<double>(raw) * percent / 100.0;
        if (!(scaled < 9.0e18)) return INT64_MAX / 2;  // never a float -> int64 overflow (UB); callers clamp to int32
        return static_cast<int64_t>(percent == 100 ? static_cast<double>(raw) : scaled);
    }
};

struct RelicSpawnRules {
    bool enabled = true;
    int64_t rally_seconds = 1800;
    int64_t ground_lifetime_seconds = 3600;
    bool map_marker = true;
    int32_t map_marker_radius_cm = 20000;

    bool operator==(const RelicSpawnRules&) const = default;
};

/// config/nodes.json `maintenance`: when the service buildings' upkeep falls due and what an unpaid one does.
struct MaintenanceRules {
    int64_t anchor = 1771484649;   // protocol notes:886 (retail's TimeUntilNextMaintenance); INFERRED to be a due instant
    int32_t frequency_weeks = 1;   // classes.hpp:48604 ServiceBuildingMaintenanceFrequencyInWeeks; retail's own value is UNKNOWN

    bool operator==(const MaintenanceRules&) const = default;
};

struct NodeSettings {
    uint8_t minimum_level = 0;
    bool harbours = false;
    NodeXpRules xp;
    int64_t building_resource_seconds = 0;
    int32_t building_resource_cap = 0;
    bool building_resource_push = true;
    int max_level_nodes = NodeExperience::kMaxLevelNodes;
    VassalshipRules vassalship;
    RelicSpawnRules relic_spawns;
    MaintenanceRules maintenance;

    /// A missing file or key is its default (0, false, 0, 0, true, 5, vassalship off, relic_spawns on at 1800s/3600s,
    /// the experience above); a file that cannot be read, a minimum_level that is not a whole number from 0 to 6, a
    /// minimum_level_harbours that is not true or false, a building_resource_seconds that is not a whole number from 0 to
    /// 31536000 (a year), a building_resource_cap that is not a whole number from 0 to 2147483647, a building_resource_push
    /// that is not true or false, a max_level_nodes that is not a whole number from 0 to 255, an experience value of the
    /// wrong kind or out of range, or a vassalship or relic_spawns whose keys are not the shapes above is every default,
    /// with one warning. maintenance takes anchor (a whole number from 0 to 4102444800, the year 2100), frequency_weeks (1 to 52);
    /// any other key or value is every default, with one warning.
    static NodeSettings load(const std::filesystem::path& path);
};

}  // namespace aoc::world
