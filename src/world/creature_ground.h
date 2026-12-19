#pragma once
// A creature on the ground the landscape and every structure on it make
// together (world/world_ground.h, docs/structure-collision.md): where a
// spawn point stands it, and each step of its walks. What the server's
// movement asks (net/game_server/npc_movement.inl, monster_population.inl);
// pure over a WorldGround, so the tests drive it without a game running.
//
// The live report it answers (2026-10-04): creatures "clip into smaller
// rocks ... make sure they are always above ground, never clipping into any
// of the terrain and structures". Before this the server's ground was the
// landscape alone, so a chase walked into a rock, up a cliff face and
// through a ruin's wall, and a creature placed in a rock stood in it.
//
//  * A spawn point is `place`d once (`place_spawn`; the server caches it by
//    placement): where it stands if retail's navmesh agent can stand there,
//    else the nearest floor it can stand on within 10 m. The import already
//    put world.json's points there (docs/monster-population.md), so nearly
//    every one stays where it is.
//      - Feet inside a solid, or buried under the landscape with nothing
//        under them, or on a floor with no room for the body over it,
//        always come out: the nearest floor within 10 m, else the nearer of
//        the nearest open ground at the landscape's height within 30 m and
//        the first floor up through the solid with room for the body,
//        however far. Never onto a structure's floor inside the ground
//        (`WorldGround::under_landscape`).
//      - Feet in the open over a floor far down drop onto it, as retail's
//        SnapToGround drops a spawn (37 m and more) -- but on a node town's
//        own landscape (`NodePlatforms::keeps`: Wildport's 50 m over the
//        main one, which neither file has) a floor more than 3 m down or up
//        is not its floor, and the placement is kept (`kKeepDzCm`,
//        `SpawnGround::platform`).
//      - Feet in the open under a floor more than 3 m up with a floor of
//        their own under them and room for the body where they are (a
//        cave's, an overhang's) keep their placement too: the floor over
//        them is not theirs.
//    A kept creature walks on the landscape's heights (`SpawnGround::known`
//    false), never into a solid (`open_step`).
//  * Each step of a walk goes through `WorldGround::step` (`step_creature`):
//    on the floor a step up or down from the last, and never into a solid.
//    Where the straight way is stopped -- a wall, a ledge, a floor too
//    steep or too low -- it slides along whatever lies across its way, if
//    that gets it on, and otherwise stands (`CreatureStep::stuck`). A
//    creature whose feet are on no floor within a step when it starts one
//    -- on a steep rock's top, kept in the open, settled by the landscape
//    alone -- is put on the nearest floor first, as `WorldGround::step`
//    puts one; a node town's creature on its own landscape is not, and
//    nor is one with no floor near at all (`CreatureStep::known` false):
//    the caller walks those on the landscape's heights, as before, but
//    never through a solid's side or into one (`open_step`).
//  * `GroundProgress` tells a walk that goes nowhere -- stuck against a
//    wall, or sliding back and forth in a corner -- from one that is merely
//    slow: what retail's NavAbuse check counts as a target it cannot reach
//    (5 s, then the leash; docs/creature-ai.md, "Leash and reset").
#include "world/platform_heights.h"
#include "world/world_ground.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace aoc::world {

/// The agent a creature walks as: retail's navmesh agent (Verra's
/// RecastNavMesh-Default: height 144, step 100, SEEN in Verra_World_Master.umap;
/// walkable slope 52 deg, DefaultEngine.ini, on the landscape and on
/// structures alike, `GroundAgent`) -- every retail creature walks that navmesh,
/// whatever its size, in MOVE_NavWalking -- with the creature's own capsule
/// radius where it is wider than the agent's 35 cm, so a bear does not
/// brush its flank through a rock the agent passes (SERVER). At most
/// `kMaxAgentRadiusCm`: a giant's 3 m capsule would find a wall in every
/// gap retail walks it through.
inline constexpr double kMaxAgentRadiusCm = 100.0;
GroundAgent creature_agent(double body_radius_cm);
/// The agent a creature *walks* as: the navmesh agent its route was planned for. Retail's creatures walk in
/// MOVE_NavWalking, along the navmesh, so one on the Default agent's mesh (`large` false) walks as that agent, 35 cm
/// whatever its own capsule; one on the Large agent's mesh as `creature_agent`, never wider than the 200 cm the route
/// keeps clear. Walked as its own 70 cm, a minotaur stuck on rocks the 35 cm route passes and the NavAbuse leash took it
/// home at full health every 5 s (#1153, #1190).
GroundAgent walking_agent(double body_radius_cm, bool large);
/// `creature_agent`, as tall as the creature's own capsule -- twice its standing height less the clearance
/// (world/standing_height.h) -- where that is taller than the agent's 144 cm: the body `place_spawn` finds room for
/// where a world event stands it (M4a review: a 273 cm crab passed under an arch with 145-238 cm of headroom as the
/// 144 cm agent). The walk keeps `creature_agent`: retail's creatures all walk the one navmesh.
GroundAgent creature_body_agent(double body_radius_cm, double standing_cm);

/// How far up or down from where a spawn point stands its creature a floor
/// may be before it is not that point's floor (`place_spawn`): the import's
/// own 3 m (tools/population_placement.py, "placed too far up or down,
/// kept").
inline constexpr double kKeepDzCm = 300.0;
/// How far across `place_spawn` looks for a floor: 10 m
/// (docs/structure-collision.md, "Wired in").
inline constexpr double kSpawnSearchCm = 1000.0;
/// How far across `place_spawn` looks for open ground beside a solid its
/// feet are inside, or the ground they are buried in, when no floor was
/// within `kSpawnSearchCm`: 30 m -- or up through the solid onto the first
/// floor with room, whichever is nearer.
inline constexpr double kOutOfSolidSearchCm = 3000.0;

/// The node towns that stand on a landscape of their own, which neither the
/// heights file nor the structure collision has (docs/structure-collision.md,
/// "Node towns"): every node layout of a typed node -- Layout_Flat_D,
/// Layout_River_C, Layout_Coastal_Flat_A -- fills a hole in the main
/// landscape with its `Landscape_Platforms` level instance, 49-57 m over the
/// heights file at Wildport and 53 m at Dhurgrum (SEEN: the user's positions,
/// retail's NPCs; docs/node-layout-wire.md). The Default nodes -- the start
/// areas, the artisan points, Lionhold, Samia's Hope, the harbours, the
/// trading post -- carry no platform: retail sends their NodeLayoutReplicator
/// no asset set at all (Aven's End, Lionhold and Samia's Hope, SEEN), and the
/// user's positions there settle on the main landscape (839 of 842 round
/// Lionhold).
///
/// That level's landscape is a square of 16 x 16 components of 63 quads at
/// 100 cm, 1008 m across, standing at the node's CityNodeRecord location and
/// turned by its yaw (config/world/node-platforms.json, tools/node_platforms.py,
/// from the client's paks; docs/navmesh.md "Node platforms"). Only a spawn
/// inside it is the town's (`NodePlatforms::keeps`). Where that file is
/// missing, a box of `kNodePlatformBoxCm` about each node's location stands
/// in, the rule before the footprint was read (2026-10-23: the box keeps
/// Vhalgadim's raptors 3 to 42 m in the air outside the town).
inline constexpr double kNodePlatformBoxCm = 75000.0;
/// Whether a CityNodeRecord stands on a landscape of its own: a node on
/// Verra_World_Master whose ENodeType is not Default (0), at a place.
bool stands_on_own_landscape(const std::string& map_name, std::optional<uint8_t> node_type,
                             const std::array<double, 3>& location);

/// One node layout's own landscape, in its level's frame
/// (config/world/node-platforms.json `layouts`).
struct PlatformLayout {
    int64_t guid = 0;        // the LayoutRecord's (design/node-layouts.json)
    std::string name;        // "Layout_River_C"
    double x0 = 0, y0 = 0;   // the footprint's corner, level cm
    double component_cm = 0; // a component's side
    int columns = 0, rows = 0;
    /// Per component, row (y) by row: its lowest and highest point in level
    /// cm; NaN where the level has no component.
    std::vector<std::array<double, 2>> z;
};
/// A typed node as its platform stands: the CityNodeRecord's location, its
/// rotation's yaw (`rotation[1]`, degrees), its layout guid and its own guid
/// (what terrain/node-platform-heights.bin keys its node table by).
struct PlatformNode {
    double x = 0, y = 0, z = 0, yaw_deg = 0;
    int64_t layout = 0;
    int64_t guid = 0;
};
/// The platform's component under a point, in world z.
struct PlatformCell {
    double bottom = 0, top = 0;
};

/// Within this horizontal distance from a typed node's centre (`NodePlatforms::surface`), `Verra_World_Master` has a
/// visibility hole cut out for the town's level, so a hillside town carved into a mountain (Joeva #930 at r <= 141 m,
/// Mythbreak at r <= 267 m, Seahook at r <= 362 m) replaces the uncut mountain over it rather than taking `max`; every
/// outer-skirt sighting where `Verra_World_Master` is drawn over a sunken platform edge stands at r >= 460 m.
inline constexpr double kTownBowlRadiusCm = 38000.0;

class NodePlatforms {
public:
    NodePlatforms() = default;
    /// The fallback: boxes of `kNodePlatformBoxCm` about the platform towns'
    /// locations (x, y), `stands_on_own_landscape`'s.
    explicit NodePlatforms(std::vector<std::array<double, 2>> centres) : centres_(std::move(centres)) {}
    /// Each node's platform at its location and yaw. A node whose layout is
    /// none of `layouts` keeps the fallback box.
    NodePlatforms(const std::vector<PlatformNode>& nodes, std::vector<PlatformLayout> layouts);
    /// The layouts of config/world/node-platforms.json; empty, with
    /// `problem` saying why, when the file is missing or not understood.
    static std::vector<PlatformLayout> read_layouts(const std::filesystem::path& path, std::string& problem);

    /// Whether (x, y) is on a platform town's own landscape: inside a node's
    /// footprint, turned to its yaw (or within a fallback box). (Not `near`:
    /// windows.h defines that away.)
    bool within(double x, double y) const;
    /// Whether (x, y) lies inside, or horizontally within `margin_cm` of, any
    /// platform town's footprint (or fallback box).
    bool within_margin(double x, double y, double margin_cm) const;
    /// The platform component under (x, y), in world z; none outside every
    /// footprint (and for a fallback box, whose landscape nothing says).
    std::optional<PlatformCell> cell(double x, double y) const;
    /// The towns' own heights point by point (world/platform_heights.h), for
    /// `landscape`. Without them `landscape` answers nothing and everything
    /// else here is as before.
    void use_heights(PlatformHeights heights) { heights_ = std::move(heights); }
    /// The town's own landscape at (x, y) in world z, the point itself and not
    /// its component; none outside every footprint, with no heights given, or
    /// for a node they do not hold.
    std::optional<double> landscape(double x, double y) const;
    /// `landscape(x, y)` paired with whether (x, y) lies inside the node's carved inner bowl (`kTownBowlRadiusCm`,
    /// `WorldGround::use_town_surface`, #930).
    std::optional<TownGroundPoint> surface(double x, double y) const;
    /// Whether a spawn at (x, y) with its feet at `feet` is the town's -- a
    /// floor far up or down from it is not its own (`place_spawn`
    /// `node_platform`): `within`, but not when its feet are more than
    /// `kKeepDzCm` over the highest point of the component under them while
    /// the floor of the two files under them is at or over that component's
    /// lowest point, less `kKeepDzCm`. There the platform lies under the main
    /// landscape (its edge, where the town's ground dips into the hole) and the
    /// spawn floats over the main landscape, which is its floor: retail stands
    /// Rocklings and bandits inside Vexhelm's footprint on it, 5-35 m over the
    /// platform's top. Over the hole -- the floor under the platform -- it is
    /// the town's still.
    bool keeps(const WorldGround& ground, double x, double y, double feet) const;
    /// Tight world-XY box of all footprint sites overlapping [min_x, max_x] x [min_y, max_y], clipped to it.
    std::optional<std::array<double, 4>> overlap_box(double min_x, double min_y, double max_x, double max_y) const;
    size_t size() const { return sites_.size() + centres_.size(); }
    /// How many of them stand by their platform's footprint, not a box.
    size_t footprints() const { return sites_.size(); }

private:
    struct Site {
        double x = 0, y = 0, z = 0, cos_yaw = 1, sin_yaw = 0;
        size_t layout = 0;
        int64_t guid = 0;
    };
    // The footprint component under a world point: its site, the point in the site's frame, its height range.
    struct InFootprint {
        const Site* site = nullptr;
        double lx = 0, ly = 0;
        const std::array<double, 2>* z = nullptr;
    };
    std::optional<InFootprint> in_footprint(double x, double y) const;
    bool in_box(double x, double y) const;
    std::vector<std::array<double, 2>> centres_;
    std::vector<PlatformLayout> layouts_;
    std::vector<Site> sites_;
    PlatformHeights heights_;
};

/// Where a spawn point stands its creature.
struct SpawnGround {
    enum class Why : uint8_t {
        OnFloor,     // on a floor the agent stands on, where it was placed (to within a few cm)
        Moved,       // put on a floor: the nearest it stands on, out of a rock, off a ledge, down onto its floor
        NoData,      // neither file has anything there
        NoFloor,     // nothing to stand on within reach: kept
        FarDown,     // a node town's: the only floor is more than 3 m under feet in the open, kept
        FarUp,       // the only floor is more than 3 m over feet in the open with a floor of their own: kept
        RiderOffFiles, // a summoned mount's: its rider stands on a floor the two files do not hold: kept at their height
    };
    double x = 0, y = 0, z = 0;   // where it stands: z its middle, the floor plus its standing height
    bool known = false;           // on a floor of the two files: its walks step on WorldGround
    Why why = Why::NoData;
    double moved_cm = 0;          // across
    double dz_cm = 0;             // up (+) or down (-)
    bool was_inside = false;      // its feet were inside a solid where it was placed
    /// In the open under the landscape (or a rock sunk into it) with no floor
    /// it could stand on under its feet, or under anything with nothing under
    /// them at all: it came up as from a solid.
    bool buried = false;
    /// The floor `WorldGround::place` had for it left no room for its body
    /// over it (a ruin's floor slab 10 cm over the landscape), or was inside
    /// the ground (`WorldGround::under_landscape`): it came out as from a solid.
    bool cramped = false;
    /// Out of the solid or the ground by the wider search or onto the top,
    /// past the floors `WorldGround::place` reaches within `search_cm`.
    bool far_out = false;
    /// Kept for a node town's own landscape (`NodePlatforms`): its walks are
    /// never put on a floor of the two files.
    bool platform = false;
};
const char* describe(SpawnGround::Why why);

/// Whether a node town's population creature of class `class_path` (a Blueprint path) is wildlife: anything but the
/// town's own folk (`/PCRaces/Node/`) and guards (`/PCRaces/Guards/`). Folk and guards stand on the town's buildings,
/// walls and towers, which no file of ours has, so a floor far under one is not its own. Wildlife has nothing of the
/// kind under it: one whose placement holds it metres over the town's own ground (`WorldGround::use_town_ground`) is
/// put down onto it, as the client's own SnapToGround puts it there while it stands. Hecribba's raptors and plants
/// 8-10 m up, Wildport's, Arisalon's and Tangled Post's pirates 5-12 m up, popped up into the air whenever they moved
/// (2026-11-10).
bool town_wildlife(const std::string& class_path);

/// Where the spawn point (x, y, z) -- z its middle, as a population file
/// writes it -- stands a creature `standing_cm` tall walking as `agent`.
/// `node_platform`: the point is on a platform town's own landscape
/// (`NodePlatforms::keeps`), where a floor more than 3 m down is not its own.
SpawnGround place_spawn(const WorldGround& ground, double x, double y, double z, double standing_cm,
                        const GroundAgent& agent, double search_cm = kSpawnSearchCm, bool node_platform = false);

/// Where a summoned mount stands at (x, y) when its rider's capsule centre is
/// at `rider_z`: its capsule centre on the floor under that point, as high
/// over it as a player's own is over theirs (`kPlayerStandingHeightCm`) --
/// INFERRED from retail's summons, docs/mounts.md "Where a summoned mount
/// stands". `known` false: no floor of the two files, and x, y, z are the
/// rider's (x, y and `rider_z`), as before. `body_radius_cm`: the mount's
/// capsule is not cited anywhere, so the caller passes the default NPC one.
SpawnGround mount_spawn_spot(const WorldGround& ground, double x, double y, double rider_z, double body_radius_cm,
                             double search_cm = kSpawnSearchCm, bool node_platform = false);

/// `mount_spawn_spot` for a rider standing at (rider_x, rider_y): what a
/// summon asks (Round 18 bug 12, docs/mounts.md "Where a summoned mount
/// stands"). A rider in the open -- their feet not under the landscape at
/// their own place by more than `kUnderLandscapeMaxCm`, so not in a cave --
/// has the mount looked for from no lower than the landscape's surface at
/// (x, y). Up a slope steeper than some 26 deg that surface is more than 3 m
/// over the rider's feet 620 cm ahead, and looked for from the feet the search
/// stood the mount on whatever floor lay there inside the hill: the top of a
/// cliff mesh buried 3 to 8 m under the landscape (S_Riverlands_Cliff_02;
/// 18 of 9,600 summons simulated on the live files). INFERRED: retail's own
/// trace for a summon is not captured; from the surface down is what a trace
/// from the sky meets, as the population import stands a buried spawn. With
/// no floor known there either it keeps that height, never the rider's under
/// the slope. On a node town's platform (`node_platform`), whose landscape is
/// not this one, and for a rider in a cave: `mount_spawn_spot` as before.
///
/// On a slope the mount stands higher by `slope_lift_cm` with `kMountBodyRadiusCm`: a capsule's round bottom meets
/// the hill uphill of its centre, so its centre rides higher than its standing height over the ground under the
/// centre. Standing it there exactly, up a hill it stood in the ground ("mounts still get stuck in the ground if you
/// spawn them going up a hill", 2026-11-10).
///
/// A rider on a floor the two files do not hold keeps the mount at their height, `Why::RiderOffFiles`, `known`
/// false, whatever the landscape and the slope say. `rider_grounded`: their own moves have them on a floor right now
/// (`ContenderGround::on_floor_now`, `contender_floor`, asked before a mount already out goes: while it is ridden,
/// its moves are the rider's). The files do not hold it when `place_spawn` at their own spot finds them buried in the
/// files, or more than `kKeepDzCm` from the floor it would stand them on. A rider in the air, in a jump's grace too,
/// says nothing of the floor, and the mount goes on the ground as ever; so does a rider on a node town's landscape
/// (`place_spawn` keeps it, `platform`). The Weald, the ledge and the grace: docs/mounts.md "A rider on land the
/// files do not hold".
SpawnGround mount_summon_spot(const WorldGround& ground, double x, double y, double rider_x, double rider_y,
                              double rider_z, bool rider_grounded, double body_radius_cm,
                              double search_cm = kSpawnSearchCm, bool node_platform = false);

/// A mount's body radius for its slope lift. INFERRED: no mount capsule is captured (docs/mounts.md); a horse's
/// body is some 60 cm either side of its middle.
inline constexpr double kMountBodyRadiusCm = 60.0;
/// How much higher than on the level a capsule of `radius_cm` stands over the landscape at (x, y): radius x (1 / cos
/// of the slope - 1), the slope read 1 m either way, capped at a 60 degree one. 0 off the heights file.
double slope_lift_cm(const WorldGround& ground, double x, double y, double radius_cm);

/// The height of a dismissed mount's capsule centre after one step of its
/// run-off from (from_x, from_y), where it was at `z`, to (x, y): it keeps its
/// height over the floor, the floor under each point looked for as
/// `mount_summon_spot` looks (from no lower than the landscape's surface while
/// the mount is in the open). Before Round 18 bug 12 the run-off kept `z`, and
/// three seconds at 8.5 m a second up a slope ran the mount into the hill.
/// Its feet are a player's standing height under `z`
/// (`kPlayerStandingHeightCm`, as `mount_spawn_spot` stands it). No floor
/// known under either point: `z`.
double mount_run_off_z(const WorldGround& ground, double from_x, double from_y, double x, double y, double z,
                       double body_radius_cm);

/// One step of a creature's walk.
struct CreatureStep {
    double x = 0, y = 0, feet_z = 0;   // where it stands after the step
    /// It started on a floor of the two files, or was put on one, and was
    /// stepped on them; false, nothing here moved it and the caller walks it
    /// the old way (`open_step`).
    bool known = false;
    /// It was not on a floor it can stand on within a step, and was put on
    /// the nearest one before stepping (`WorldGround::place`).
    bool placed = false;
    /// The straight way was stopped short of `to`.
    bool obstructed = false;
    /// And it went along what stopped it instead.
    bool slid = false;
    /// It moved nowhere (less than a centimetre) though it was asked to.
    bool stuck = false;
    GroundStep::Stop stop = GroundStep::Stop::None;
    uint32_t mesh = 0;   // what stopped it, for a wall
    /// The floor at (x, y, feet_z) when the ground's own climb found it there (`GroundStep::floor`): the walk's next step
    /// from this very spot passes it back as `standing_on`.
    std::optional<GroundFloor> floor;
};

/// A step from feet at (x, y, feet_z) toward (to_x, to_y). Its straight way
/// first (`WorldGround::step`); stopped short, the rest of the step turned
/// 35 and then 70 degrees either way, from where the straight way stopped,
/// whichever carries it farthest along the way it was going -- a slide along
/// a wall or round a rock's flank. Never back the way it came. `slide` false
/// stops it where the straight way stopped.
///
/// Feet on no floor it can stand on within a step: put on the nearest one
/// first (`WorldGround::place`, `CreatureStep::placed`) and stepped from
/// there, unless `place_first` is false -- a node town's creature on its own
/// landscape, which neither file has -- or nothing is in reach
/// (`CreatureStep::known` false either way).
///
/// `standing_on`: the floor the last step left the feet on (`CreatureStep::floor`), when they have not moved since; the
/// step stands on it rather than climbing at (x, y) again -- one `floors` column of the two or three a step costs, the
/// movement pass's largest cost live (2026-11-02). Climbing from a floor's own height finds that floor again.
CreatureStep step_creature(const WorldGround& ground, double x, double y, double feet_z, double to_x, double to_y,
                           const GroundAgent& agent, bool slide = true, bool place_first = true,
                           const GroundFloor* standing_on = nullptr);

/// Whether a step the caller walks the old way -- on the landscape's heights,
/// for a creature `step_creature` did not step -- may go from feet at `from`
/// to feet at `to`: not when a structure stands in the body's way
/// (`WorldGround::blocked`), nor when the feet would end inside a solid, the
/// landscape's slab among them. A step that leaves a solid it starts in is
/// let go.
bool open_step(const WorldGround& ground, const double from[3], const double to[3], const GroundAgent& agent);

/// Why the ground stopped a walk, in words: what the server's log says (`[Movement] X is stopped by <words> at ...`, and the
/// chat line of a `!walk`) and `collision_probe --legs` prints. A Wall names the mesh it met when it has one (`mesh` not 0).
/// `structures` is the set `mesh` indexes.
std::string ground_stop_words(GroundStep::Stop stop, uint32_t mesh, const StructureCollision& structures);

/// Whether a walk is getting anywhere. Fed every step with the ground the
/// walk asked to cover and where the creature stands after it; over each
/// `window_s` it asks whether the creature got a quarter as far as the walk
/// asked while something stood in its way (an obstructed or stuck step). A
/// walk that did not is stalled until the next window says otherwise.
struct GroundProgress {
    static constexpr double kWindowS = 1.5;
    static constexpr double kShareOfAsked = 0.25;
    double elapsed_s = 0;
    double asked_cm = 0;
    double start_x = 0, start_y = 0;
    bool started = false;
    bool obstructed = false;
    bool stalled = false;

    /// One step: `dt_s` of it, `asked_cm` the ground the walk meant to cover,
    /// (x, y) where it stands now, `obstructed` whether the ground stopped any
    /// of it. Returns `stalled`.
    bool note(double dt_s, double asked_cm_now, double x, double y, bool obstructed_now);
    void reset() { *this = GroundProgress{}; }
};

}  // namespace aoc::world
