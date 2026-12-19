#pragma once
// Where the population's creatures stand on a typed node town's own landscape:
// design/population-platform-ground.json, written by
// design generator out of the client's
// Landscape_Platforms levels (docs/monster-population.md, "On a node town's
// own landscape").
//
// A typed node stands its town on a landscape of its own, a level placed at
// the node that fills a hole the client cuts in the main landscape, some 50 m
// deep (docs/navmesh.md "Node platforms"). Neither of the server's files has
// it -- the heights file is the main landscape, the hole's floor as ordinary
// ground -- so the population import traced every slot inside a town's
// footprint onto the floor of the hole: Sunhaven's, Azmaran's and Aithanahr's
// node wilderness stood 19-63 m under their streets, where the client draws
// nothing (round 12, 2026-10-31). Retail stands them on the town's landscape
// at their class's standing height (SEEN, fixtures/population/
// retail-sightings.json: the table's provenance counts them).
//
// The table moves a slot -- an area's scattered point, or a point placement
// and its alternatives -- of world.json, or of the node layouts' own
// population (node-layouts.json, where that file is loaded), from the feet
// its file gives it (`from`) onto the level (`z`). `apply`, once the
// population files have joined, stands every placement and respawn
// alternative of a slot the table names with its feet at z, where the
// placement still stands at the row's (x, y) with feet `from` (its z less
// its class's standing height, world/standing_height.h; a `middle` row's
// `from` is the z itself, a node layout's spawner point its alternatives
// share); one that does not is stale -- its file was imported again since --
// and keeps its z. A slot on or over its level that the server's own
// placing would put under it (at the hole's rim, on the main landscape a
// metre or two under the town's) has a `keep` row: marked, its z as it is.
// A moved or kept placement is marked
// `NpcPlacement::platform_ground`: its floor is in neither file, so the
// server keeps it where it stands (net/game_server/npc_movement.inl
// `spawn_ground`, `population_lowers`). AOC_POPULATION_PLATFORM_GROUND_OFF=1
// leaves every z as its population file gives it (monster_population.inl).
//
// design/population-cave-ground.json (design generator) is
// read the same way: the Ursine Caves' slots on the cave's own floor, a
// landscape of its own neither file has (docs/monster-population.md "On a
// cave's own floor"); AOC_POPULATION_CAVE_GROUND_OFF=1 leaves them be.
#include "world/creature_ground.h"
#include "world/monster_population.h"
#include "world/npc.h"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <unordered_map>

namespace aoc::world {

struct PlatformGroundRow {
    double x_cm = 0, y_cm = 0;
    double from_cm = 0;   // the feet its population file gives the slot -- or, , its z
    double z_cm = 0;      // the feet on its town's own landscape
    /// A node layout's slot whose alternatives share their spawner's point,
    /// each with feet of its own ("match": "middle"): matched by that z.
    bool middle = false;
    /// On or over its level already, where the server's own placing would
    /// stand it under it ("keep": true): marked, its z as it is.
    bool keep = false;
    /// Placed inside a solid, which the server's placing would bring it out
    /// of onto the floor of the hole beside it ("to": [x, y]): it stands
    /// there, on the level, instead.
    bool across = false;
    double to_x_cm = 0, to_y_cm = 0;
};

class PopulationPlatformGround {
public:
    /// How far a placement may stand from the row's (x, y), and its feet
    /// from the row's `from`, and still be the slot the row was made for:
    /// world.json writes positions and floors to the hundredth of a cm, and a
    /// point row's z is its floor plus its standing height rounded so.
    static constexpr double kSameSpotCm = 1.0;
    static constexpr double kSameFeetCm = 2.0;

    struct Applied {
        size_t slots = 0;          // slots of the table one placement or more was moved at
        size_t placements = 0;     // placements moved
        size_t alternatives = 0;   // respawn alternatives moved
        size_t stale = 0;          // placements of a named slot standing elsewhere: kept
        size_t absent = 0;         // rows whose slot the population does not have
    };

    PopulationPlatformGround() = default;
    static PopulationPlatformGround load(const std::filesystem::path& path);
    static PopulationPlatformGround from_json(const nlohmann::json& document);

    /// Moves and marks every placement and alternative of the table's slots.
    /// Slots are unique across the population files (MonsterPopulation::merge).
    Applied apply(MonsterPopulation& population) const;
    /// One placement: true when it was the row's and was moved.
    bool apply(NpcPlacement& placement) const;

    bool empty() const { return rows_.empty(); }
    size_t size() const { return rows_.size(); }
    /// Why nothing (or not everything) was read; empty when all was.
    const std::string& problem() const { return problem_; }
    const PlatformGroundRow* row(const std::string& slot) const;

private:
    std::unordered_map<std::string, PlatformGroundRow> rows_;
    std::string problem_;
};

/// Where `spawn_ground` stands a placement `apply` moved: as it stands, on
/// its town's own landscape (`SpawnGround::platform`), which neither file has
/// -- never put on a floor of theirs, which would be the hole's floor under
/// the town or, at the hole's rim, the main landscape the town's covers.
SpawnGround platform_ground_spawn(const NpcPlacement& placement);

/// Where a creature is set down at (x, y, z) off a walk or by a pull -- a
/// Tank's pull (`GameServer::teleport_struck`), a walk home or a leash walk
/// the ground gave up on (`ground_gives_up`): `place_spawn`'s answer, but for
/// a creature whose placement a table kept on its floor (`platform_kept`,
/// `NpcPlacement::platform_ground`) the point as asked, kept there as
/// `platform_ground_spawn` keeps its spawn (`known` false, `platform`). That
/// floor -- a node town's own landscape, a cave's own floor -- is in neither
/// file, and `place_spawn` reads feet on it under the main landscape with
/// nothing of the two files under them as buried and lifts them out onto the
/// landscape over them: Golbo Skinstrip, on the Ursine Caves' floor, onto
/// the hill 63-65 m up (test_population_cave_ground).
SpawnGround set_down_spawn(const WorldGround& ground, double x, double y, double z, double standing_cm,
                           const GroundAgent& agent, double search_cm, bool node_platform, bool platform_kept);

/// How far a settlement layout's own citizen or guard (`LAYOUT_*`, `!town_wildlife`) may stand above its node town's
/// platform landscape and still be grounded onto it:
///  * `SnapToGround` spawns up to `kSettlementSnapGroundMaxDzCm` (90 cm) are street-undulation floats (#1018, #897:
///    Hecribba's and Aithanahr's villagers at +54..+65 cm, Vexhelm's Scholar at +57 cm), whereas porches, carts, stairs
///    and watchtowers start at +130 cm and +570..+3030 cm.
///  * `ExactLocation` temple priests (`/Node_Priest_`) up to `kSettlementPriestGroundMaxDzCm` (130 cm) are the 14
///    `Node_Flat_A_L3_Temple` priests authored +120.2 cm over the flat temple lawn (#1037, Vexhelm and its sister
///    cities), whereas Kal Torhum's and Shorefoot's +136.1 cm coastal market priest is `SnapToGround` on a raised stand.
/// Every settlement citizen or guard whose feet then lie within `kOnSettlementGroundCm` (10 cm) of its town's platform
/// is also marked `platform_ground` and `interact_info.exact_location_spawn = true`, so the client's 10-120 s
/// `SnapToGround` line trace from 3 m overhead cannot lift street NPCs onto trees, trellises, wicker fences, market
/// canopies or roof eaves (#1018, #897, #968).
inline constexpr double kSettlementSnapGroundMaxDzCm = 90.0;
inline constexpr double kSettlementPriestGroundMaxDzCm = 130.0;
inline constexpr double kOnSettlementGroundCm = 10.0;

struct SettlementNpcGroundApplied {
    size_t grounded_placements = 0;
    size_t grounded_alternatives = 0;
    size_t exact_flagged_placements = 0;
    size_t exact_flagged_alternatives = 0;
};

SettlementNpcGroundApplied ground_settlement_layout_npcs(MonsterPopulation& population, const NodePlatforms& platforms,
                                                         const std::function<bool(int64_t)>& snaps_to_ground);

}  // namespace aoc::world
