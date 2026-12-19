#pragma once
// Whether a gatherable stands on the ground (docs/gathering-wire.md "Resources off the ground").
//
// A node's base is its actor's origin, which is the foliage instance's own translation: retail opens a spawner's
// AGatherableActor exactly there, 3 807 of 3 983 captured opens, sunk into the landscape or not (docs/gathering-wire.md
// "A rare on a rock leans with the ground", SEEN). So a node is measured by that one point against the surface nearest
// it on its vertical line: the floors of the server's ground (world/world_ground.h, without the harvestable trees and
// rocks, which come and go) and the landscape's own surface (`WorldGround::landscape_z`, which a rock's solid can hide
// from the floors), the main landscape's at its exact height under the instance (`use_exact_landscape`): the server's
// heights file keeps every other vertex and is up to 2.4 m off on cliffs (docs/terrain-heights.md), so the painted
// instances' own heights come from every vertex, on UE's triangles (design/foliage-instance-landscape.json).
//
// Over its surface by more than 1 cm it floats. Under it, it is the painter's sink and stays (retail stands its rares
// there too), unless no one can see or reach it: its mesh's top under the surface (design/gatherable-mesh-bounds.json),
// its base deeper than a harvest reaches (`kGatherableReachDepthCm`), or inside a structure's solid deeper than the
// client's interact radius reaches (`kGatherableInsideSolidDepthCm`).
#include "world/gathering/gatherable_spawn_index.h"
#include "world/world_ground.h"

#include <cmath>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <vector>

namespace aoc::world {

struct GatherableFooting {
    /// The node's base less the surface's height: over it (+) or under it (-), cm.
    double off_cm = 0;
    /// The surface it is measured against, world z, and that surface's up normal (1 flat).
    double surface_z = 0;
    float normal_z = 1.0f;
    /// Inside a structure's solid: under the top of a rock, a cliff, a wall, not of the ground it stands on.
    bool inside = false;
};

/// `floors` and `landscape` at a point with the main landscape's surface at `exact` there instead of the heights file's
/// `main` (TerrainHeights::ground): a floor or a landscape height equal to `main` is the main landscape's; a town's
/// ground, a secondary landscape and a structure are left as they are.
inline void use_exact_landscape(std::vector<GroundFloor>& floors, std::optional<double>& landscape,
                                std::optional<double> main, double exact) {
    if (!main) return;
    for (auto& f : floors)
        if (f.terrain && std::abs(f.z - *main) < 1e-6) {
            f.bottom_cm += exact - f.z;
            f.z = exact;
        }
    if (landscape && std::abs(*landscape - *main) < 1e-6) landscape = exact;
}

/// The node with its base at `z` against `floors` (`WorldGround::floors` at its x, y) and the landscape's surface
/// there (`WorldGround::landscape_z`). Inside a structure's solid it is under that solid's top; else the nearest
/// surface over or under it decides. Nothing where neither knows any ground.
inline std::optional<GatherableFooting> gatherable_footing(const std::vector<GroundFloor>& floors,
                                                           std::optional<double> landscape, double z) {
    for (const auto& f : floors)
        if (!f.terrain && z > f.bottom_cm && z < f.z) return GatherableFooting{z - f.z, f.z, f.normal_z, true};
    std::optional<GatherableFooting> best;
    auto consider = [&](double surface, float normal_z) {
        if (!best || std::abs(z - surface) < std::abs(best->off_cm)) best = GatherableFooting{z - surface, surface, normal_z};
    };
    for (const auto& f : floors) consider(f.z, f.normal_z);
    // Not a floor where a sunk rock's solid takes it in: a node there is under it, not over what lies below.
    if (landscape) consider(*landscape, 1.0f);
    return best;
}

/// Over its surface by more than this, a node floats.
inline constexpr double kGatherableFloatCm = 1.0;

inline bool gatherable_floats(const GatherableFooting& footing) { return footing.off_cm > kGatherableFloatCm; }

/// The deepest a painted node's base can lie under where a player stands and still be harvested: the server's own reach
/// check, 1000 cm in 3D (config/anticheat.json reach.interact_cm, docs/gathering-wire.md "Plants off the ground"),
/// from a character's reported z, 74.7 cm over its feet (TerrainHeights::kCapsuleMiddleAboveGroundCm).
inline constexpr double kGatherableReachDepthCm = 1000.0 - 74.7;

/// The deepest a painted node's base can lie inside a structure's solid (`footing.inside`: under the top of a rock,
/// cliff or wall) and still be reached from its top: the client's own `InteractRadius` (250 cm on 88 of 136 non-test
/// gatherable `FPlayerInteractionDefRecordBase` records in CacheDB, including painted Coconut, Plumeria, Banyan,
/// Acacia, DatePalm, WesternLarch, all plants and all medium nodes; large rare trees such as `Tree_DragonTree_Large`
/// use 300 cm, which any horizontal offset from the trunk on a rock brings back into the same band), less a character's
/// reported z over its feet (`TerrainHeights::kCapsuleMiddleAboveGroundCm`, 74.7 cm). Tall trees whose crowns clear
/// the rock (`mesh_top_cm` 1100-7055 cm) still keep their actor origin inside it and are ungatherable past this depth
/// (#1682, #1991), while shallow painter sinks into rocks stay untouched.
inline constexpr double kGatherableInsideSolidDepthCm = 250.0 - TerrainHeights::kCapsuleMiddleAboveGroundCm;

/// Under its surface so far that no one can see or reach it: its mesh's top (`mesh_top_cm` over its base, the mesh's
/// render bounds) under the surface, its base deeper than kGatherableReachDepthCm, or inside a structure's solid
/// deeper than kGatherableInsideSolidDepthCm.
inline bool gatherable_buried(const GatherableFooting& footing, double mesh_top_cm) {
    return footing.off_cm < 0 &&
           (-footing.off_cm > mesh_top_cm || -footing.off_cm > kGatherableReachDepthCm ||
            (footing.inside && -footing.off_cm > kGatherableInsideSolidDepthCm));
}

/// Whether a held instance gets a stand-in on its surface: one in the air, on the surface under it; one buried under
/// the ground, on the ground over it. Not one inside a rock, a cliff or a wall, whose surface is that structure's top
/// -- its ground is inside the rock, and nobody ever saw it there -- nor one in a node town's footprint (`in_town`),
/// where the town's own level is the ground the client draws and the world's plants under or over it are not the
/// town's (its own are the node foliage's).
inline bool gatherable_stands_in(const GatherableFooting& footing, bool in_town) {
    return !in_town && !footing.inside;
}

/// The GatherableActorDef the server stands in a painted instance's place: one sharing the species' FoliageData
/// (`foliage_data_id`, the component's dde_record_id), else one named as the species is, with a seeded
/// PlayerInteractDefinition (`has_pid`) and an interaction. 0 when the species has none.
uint64_t gatherable_replacement_def(const GatheringCatalog& gathering, uint64_t foliage_data_id,
                                    const std::function<bool(uint64_t)>& has_pid);

/// One painted instance the server holds suppressed because it floats or is buried (`gatherable_floats`,
/// `gatherable_buried`), and what stands in its place: `def_id` at the instance's x, y and `z`, its surface; `def_id` 0
/// when the species has no actor the server can stand (`gatherable_replacement_def`), and then nothing does.
struct GatherableOffGroundEntry {
    int32_t key = 0;
    uint64_t def_id = 0;
    double z = 0;
};

/// config/world/gatherable-off-ground.json, by component, OriginalInstanceIndex ascending: written by
/// `test_gatherable_ground --write` from the deployed ground, design/foliage-instances.json,
/// design/foliage-instance-landscape.json and design/gatherable-mesh-bounds.json, which that test holds it to. A
/// missing or unreadable file is empty, with a warning.
using GatherableOffGround = std::map<GatherableComponentRef, std::vector<GatherableOffGroundEntry>>;
GatherableOffGround load_gatherable_off_ground(const std::filesystem::path& path);

}  // namespace aoc::world
