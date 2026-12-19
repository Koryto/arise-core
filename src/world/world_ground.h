#pragma once
// The ground a creature stands on: the landscape (world/terrain_heights.h)
// and every structure on it (world/structure_collision.h) together, the way
// retail's navmesh sees them (docs/structure-collision.md).
//
// A vertical line through the world crosses solids: each structure
// placement's stretches inside it, and the landscape as a slab
// `terrain_thickness_cm` thick under its surface -- thin, so the caves dug
// under it (Kraken's Belly, 30 m down) stay open, as they are in the game,
// whose landscape has holes the heights file does not. Solids that touch or
// overlap are one; the top of each is a floor, with the room above it to the
// next one up (`headroom_cm`). Retail's navmesh, built by Recast from the
// same collision, has a floor wherever such a top is walkable -- sloped at
// most 52 deg -- with room for its agent (RecastNavMesh-Default: radius
// 35 cm, height 144 cm, step 100 cm; docs/navmesh.md "Agents").
//
// Recast voxelises surfaces, not volumes, so retail's navmesh also has floor
// on the landscape inside a big rock wherever the rock's top is a creature's
// height over it, and retail's creatures stand there, inside the rock: 63 of
// the 2,177 retail sightings this was checked against
// (docs/structure-collision.md, "Validation"). Here the inside of a rock is
// solid, so nothing is ever stood inside one: that is the user's "never
// clipping into the terrain and structures", and the one place this departs
// from retail on purpose.
//
// Neither file is required: without the structures this is the landscape
// alone, as before; without the landscape, the structures alone.
#include "world/secondary_landscapes.h"
#include "world/structure_collision.h"
#include "world/terrain_heights.h"
#include "world/terrain_holes.h"

#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <vector>

namespace aoc::world {

/// The navigation agent a creature is, by default retail's: Verra's
/// RecastNavMesh-Default (AgentRadius 35, AgentHeight 144,
/// NavDataConfig.AgentStepHeight 100) and its walkable slope, 52 deg: the
/// project's DefaultEngine.ini AgentMaxSlope=52, what nav_build's agents use
/// (docs/navmesh.md "Agents"). The engine's own 44 left a creature stuck
/// where the navmesh routed it, on 44-52 deg stair ramps (#180).
/// A creature bigger than that passes its own capsule: radius and full
/// height (twice CapsuleHalfHeight), scaled.
///
/// The landscape is held to the same slope: retail's creatures walk the
/// navmesh (MOVE_NavWalking, docs/navmesh.md), built to that AgentMaxSlope
/// (nav_build.cpp `retail_nav_agents`), so landscape steeper than 52 deg
/// has no navmesh and no creature on it. Before, the landscape was a floor
/// at any slope and a creature walked up a 60-degree cliff 87 cm a 50 cm
/// probe.
struct GroundAgent {
    double radius_cm = 35.0;
    double height_cm = 144.0;
    double step_cm = 100.0;
    double max_slope_deg = 52.0;
};

/// How far `settle` moves a creature's feet to a floor.
struct SettleReach {
    /// How far feet in the open fall: retail dropped a spawn 37 m onto its
    /// floor (docs/structure-collision.md, "Where retail stands a spawn").
    double down_cm = 3700.0;
    /// How far feet inside a solid, or buried under the landscape, are
    /// pushed up out of it: retail lifted a spawn 6.7 m.
    double rise_cm = 700.0;
    /// Only a floor the agent can stand on (`WorldGround::standable`).
    bool strict = false;
};

/// A floor: the top of a solid, world cm.
struct GroundFloor {
    double z = 0;
    /// The bottom of the solid it tops; -infinity filled underneath.
    double bottom_cm = 0;
    /// Up to the bottom of the next solid above; infinity under open sky.
    double headroom_cm = std::numeric_limits<double>::infinity();
    /// The z of the floor's outward normal: 1 flat, cos 52 deg (0.616) the
    /// steepest retail's navmesh walks. The landscape's is from its heights
    /// a metre either side.
    float normal_z = 1.0f;
    /// The landscape's own surface, not a structure's.
    bool terrain = false;
    /// The solid it tops takes in the landscape's slab: the ground itself,
    /// or a rock sunk into it.
    bool grounded = false;
    /// The structure's mesh and flags (StructureCollision), when not terrain.
    uint32_t mesh = 0, flags = 0;
};

/// A structure's floor this far under the landscape's surface, and no
/// farther, is inside the ground (`WorldGround::under_landscape`): the
/// import's own 2..300 cm (tools/population_placement.py BURIED_LIMIT_CM).
inline constexpr double kUnderLandscapeMinCm = 2.0;
inline constexpr double kUnderLandscapeMaxCm = 300.0;

struct GroundOptions {
    /// The landscape as a slab this thick under its surface.
    double terrain_thickness_cm = 50.0;
    /// Which structures count. By default every solid one; requiring
    /// `kNavRelevant` is retail's own navmesh, through whose 1,370 cave
    /// rocks and stalagmites its creatures walk.
    StructureCollision::Filter filter{};
};

/// Where `WorldGround::place` stands a spawn: the point, which may be to the
/// side of where it was placed, and the floor there.
struct GroundPlace {
    double x = 0, y = 0;
    GroundFloor floor;
};

/// Where a walk got to (`WorldGround::step`).
struct GroundStep {
    enum class Stop {
        None,     // it got there
        Wall,     // a solid in the way, taller than a step
        Ledge,    // no floor within a step down: a drop retail's navmesh does not take
        Cramped,  // a floor within a step, but too steep or too low for the agent
    };
    bool ok = false;
    /// How much of the way it covered, 0..1.
    double fraction = 0;
    /// Where it stands: the last point it reached and the floor there.
    double x = 0, y = 0, feet_z = 0;
    Stop stop = Stop::None;
    /// What stopped it, for a Wall: the structure's mesh (StructureCollision::mesh_name).
    uint32_t mesh = 0;
    /// The floor at (x, y, feet_z) when `climb` found it there (not a face it slides down): the next step from here can
    /// stand on it (`standing_on`) without asking the ground again.
    std::optional<GroundFloor> floor;
};

/// How far apart `WorldGround::step` stands its probes.
inline constexpr double kGroundProbeCm = 50.0;

/// A node town's own ground height at (x, y), and whether it replaces the main landscape even when the main
/// landscape is higher (`replaces_main`, true inside a town's carved visibility bowl, `kTownBowlRadiusCm`: Joeva's
/// uncut mountain in `Verra_World_Master` rises 114 m over its town bowl, #930).
struct TownGroundPoint {
    double z = 0;
    bool replaces_main = false;
};

class WorldGround {
public:
    /// Feet this close under a floor stand on it rather than inside its solid
    /// (creature_ground.cpp judges a creature's feet by the same number).
    static constexpr double kOnFloorCm = 5.0;

    /// Either may be null or empty. Neither is owned: both outlive this.
    WorldGround(const TerrainHeights* terrain, const StructureCollision* structures, GroundOptions options = {});

    /// Every floor on the vertical line at (x, y), lowest first.
    std::vector<GroundFloor> floors(double x, double y) const;

    /// A node town's own ground at (x, y), nothing outside every town (`NodePlatforms::surface` /
    /// `NodePlatforms::landscape`, world/creature_ground.h). Inside the town's carved inner bowl (`replaces_main`),
    /// the town's level replaces the main landscape's cut-out hill (#930); on the outer skirt, the landscape is the
    /// higher of the two where the town's level dips under the main landscape at its edges, where the main landscape
    /// is what is drawn. That rule puts 80 of retail's 81 creature sightings inside the towns' levels on their ground
    /// to 10 cm (the 81st on a rock); the main landscape alone, 48 (2026-11-09, "floating mobs" in Hecribba,
    /// Vinebreach, Arisalon, Azmaran, Joeva). Without it a town has the main landscape only, as before.
    using TownGround = std::function<std::optional<double>(double, double)>;
    using TownSurface = std::function<std::optional<TownGroundPoint>(double, double)>;
    void use_town_surface(TownSurface town) { town_surface_ = std::move(town); }
    void use_town_ground(TownGround town);
    /// The main landscape's visibility holes (world/terrain_holes.h, `tools/pak --terrain-holes`):
    /// where a hole is cut in Verra_World_Master (cave mouths, carved town bowls), `landscape_z`
    /// drops the main landscape slab so cave entrances stay open (#508, #764, #1066).
    /// Not owned: `holes` must outlive this WorldGround.
    void use_holes(const TerrainHoles* holes) { holes_ = holes; }
    /// Secondary (non-main) LandscapeStreamingProxy surfaces in Verra_World_Master
    /// (e.g. Ursine Caves' 63-quad floor, #916/#938): layered as 50 cm terrain slabs
    /// alongside the main landscape and structure collision. Not owned.
    void use_secondary_landscapes(const SecondaryLandscapes* landscapes) { secondary_landscapes_ = landscapes; }

    /// The landscape's own surface at (x, y), whatever stands on it (a rock
    /// sunk into the landscape's slab is one solid with it in `floors`, whose
    /// top is the rock's); nothing off the heights file. In a node town, the
    /// higher of the main landscape and the town's own (`use_town_ground`).
    std::optional<double> landscape_z(double x, double y) const;

    /// Whether a structure's floor at (x, y) lies inside the ground: from
    /// `kUnderLandscapeMinCm` to `kUnderLandscapeMaxCm` under the landscape's
    /// surface, where the heights file has no hole and the landscape is drawn
    /// over it -- the top of a rock sunk into the ground under a gap the
    /// landscape's 50 cm slab leaves. The import never traces a spawn onto
    /// one (tools/population_placement.py `point_height`); deeper is a cave
    /// or a crypt the landscape has a hole over (Kraken's Belly, 30 m).
    bool under_landscape(const GroundFloor& floor, double x, double y) const;

    /// Where a creature with its feet at `feet_z` comes to stand, the way
    /// the engine settles a spawned character:
    ///   - feet in the open fall onto the first floor under them, at most
    ///     `reach.down_cm`;
    ///   - feet inside a solid -- a rock, a wall, the ground -- are pushed
    ///     out of its top, at most `reach.rise_cm` up;
    ///   - feet in the open under the landscape with nothing between them
    ///     and it -- a placement buried, not a cave with a ceiling of its
    ///     own -- rise to its surface, at most `reach.rise_cm`.
    /// Feet up to 5 cm under a floor stand on it. With `reach.strict`, only
    /// a floor the agent can stand on (`standable`). Nothing when that floor
    /// is out of reach or, strictly, not standable: `place` then looks to
    /// the side. A creature stands at the floor's z plus its standing height
    /// (world/standing_height.h).
    std::optional<GroundFloor> settle(double x, double y, double feet_z, const GroundAgent& agent = {},
                                      const SettleReach& reach = {}) const;

    /// Where to stand a spawn placed at (x, y) with its feet at `feet_z`:
    /// the floor the agent can stand on that is nearest, counting the
    /// distance across plus the distance up or down -- `settle` (strict) at
    /// the point itself, then in rings 25 cm apart out to `search_cm` --
    /// else `settle`'s own answer at (x, y), standable or not. Retail's
    /// navmesh projects a spawn onto the nearest polygon in its query
    /// extent (Default-Large: 200 cm across, 1000 up and down) the same way,
    /// so a placement inside a rock comes out beside it rather than on its
    /// point. Never onto a structure's floor inside the ground
    /// (`under_landscape`): the landscape is drawn over it.
    std::optional<GroundPlace> place(double x, double y, double feet_z, const GroundAgent& agent = {},
                                     const SettleReach& reach = {}, double search_cm = 200.0) const;

    /// The floor a walking agent with its feet at `feet_z` steps onto at
    /// (x, y): of the floors it can stand on within `agent.step_cm` up or
    /// down -- Recast's walkable climb -- the nearest. Nothing if none.
    /// Also a floor refused for its slope alone (not the landscape's, with
    /// headroom) when the agent stands on both sides of it, a radius away on
    /// some opposite pair of 8 directions, each within a step of it: a narrow
    /// chamfer or lip between two flats, which the voxel walk of retail's
    /// navmesh crosses. Ours, INFERRED (docs/structure-collision.md,
    /// "A narrow lip"); `standable` and `place` do not take it.
    std::optional<GroundFloor> climb(double x, double y, double feet_z, const GroundAgent& agent = {}) const;

    /// Whether a structure stands in the way of the agent's body moving from
    /// feet at `from` to feet at `to`: rays a step over the feet, at mid
    /// body and at the head, the middle one also a radius to either side,
    /// each carried a radius past `to`. A ray that starts inside a solid is
    /// not stopped by leaving it, so a creature caught in a rock can walk
    /// out of it.
    bool blocked(const double from[3], const double to[3], const GroundAgent& agent = {}) const;

    /// A walk from feet at (x, y, feet_z) towards (to_x, to_y), a probe each
    /// `probe_cm`: each probe stands on the floor `climb` finds from the
    /// last, and the body between them must not be `blocked`. Stops at the
    /// last good probe. A creature not on a floor it can stand on when it
    /// starts is put on one first (`place`), which is where the result
    /// starts from. `standing_on`: the floor `climb` already found at (x, y)
    /// from feet_z, which the step then stands on without asking the ground
    /// again (`step_creature`).
    GroundStep step(double x, double y, double feet_z, double to_x, double to_y, const GroundAgent& agent = {},
                    double probe_cm = kGroundProbeCm, const GroundFloor* standing_on = nullptr) const;

    /// Whether the agent can stand on `floor`: sloped no more than
    /// `max_slope_deg`, the landscape as much as a structure; and room for
    /// its height.
    static bool standable(const GroundFloor& floor, const GroundAgent& agent);

    const GroundOptions& options() const { return options_; }

    /// The main landscape's heights this ground was made with; null for none. A walk the ground has no floor for rides on
    /// them (`old_way_stride`, world/ambient_ground_check.h).
    const TerrainHeights* terrain() const { return terrain_; }

    /// Whether structure collision geometry is attached and non-empty.
    bool has_structures() const { return structures_ != nullptr && !structures_->empty(); }

private:
    // Whether `floor` at (x, y), refused for slope, is a lip `climb` crosses.
    bool lip(const GroundFloor& floor, double x, double y, const GroundAgent& agent) const;

    // The first structure `blocked` meets, which a walk names when it stops.
    std::optional<StructureCollision::Hit> obstacle(const double from[3], const double to[3], const GroundAgent& agent) const;

    const TerrainHeights* terrain_;
    const StructureCollision* structures_;
    const TerrainHoles* holes_ = nullptr;
    const SecondaryLandscapes* secondary_landscapes_ = nullptr;
    GroundOptions options_;
    TownSurface town_surface_;
};

}  // namespace aoc::world
