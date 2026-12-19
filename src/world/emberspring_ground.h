#pragma once
// Where a player arriving at an Emberspring stands on the world's ground
// (world/world_ground.h): the respawn a dead player chose, an Emberspring
// travel, and `!goto <shrine>` -- and the login rescue of a character
// saved stuck at one (docs/embersprings.md, "Arriving on the ground").
//
// `EmberspringSet::arrival` (world/embersprings.h) puts the player 2 m in
// front of the shrine and 3 m over the SHRINE's z, as retail's respawns
// come down 2.96-3.16 m over retail's shrine. That is right only where the
// ground 2 m in front of the shrine is the shrine's own height. Where it is
// not -- a shrine on a quay, a terrace, a ledge, a dock's planks -- the
// arrival was under a structure's floor or inside the landscape, and the
// fall guard (docs/moving-a-player.md, "The fall guard") then caught a
// player who fell through the world, or one stood buried in a rock.
//
// The archive's design data has no better point: Attune.json's
// WorldLocation for each shrine is the transform config/world/embersprings
// .json already carries (the Turquoise Sea harbour's matches to the
// centimetre), and Respawn.json names the attune record and a display
// name, no location (tools/emberspring_ground_audit.py). So the fix is at
// the source of the height, not a per-shrine offset: the arrival's (x, y)
// is traced down (and out of any solid) onto the floor a player stands on
// there, with `place_spawn` -- the same placement every creature and every
// summoned mount gets (world/creature_ground.h) -- and the arrival is held
// between 3 and 5 m over THAT floor: kept as it was where it already is
// (almost every shrine: its z is about a metre over its floor, so retail's
// 3 m over the shrine is about 4 m over the floor), raised where it was
// under the floor, lowered where it hangs over a drop.
//
// Pure over a WorldGround, so the tests and the audit tool
// (src/tools/collision_probe.cpp `--embersprings`) drive it without a server.
#include "world/creature_ground.h"
#include "world/monster_definition.h"
#include "world/world_ground.h"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace aoc::world {

struct ArrivalGround {
    /// Where the player is put: a capsule centre, as every teleport takes it.
    std::array<double, 3> at{};
    /// The floor was found (`SpawnGround::known`): `at` is `above_cm` to
    /// `above_cm + kArrivalMaxExtraCm` over it (less, under a ceiling:
    /// `under_ceiling`). False keeps the raw
    /// arrival -- no data there, a node town's own landscape
    /// (`NodePlatforms`), or nothing to stand on within reach -- which is
    /// exactly what the server did before.
    bool grounded = false;
    /// What `place_spawn` made of the arrival's (x, y) standing on the
    /// shrine's own height.
    SpawnGround placed;
    /// The floor under `at` (`placed.z` less a player's standing height);
    /// the shrine's own z when not `grounded`.
    double floor_z = 0;
    /// `at[2]` less the raw arrival's z: how much higher (+) or lower (-)
    /// the player now arrives than the shrine's z alone put them.
    double dz_cm = 0;
    /// The solid over the floor (a roof, an arch, a quay's upper deck) is
    /// lower than a capsule `above_cm` over the floor reaches, so `at` is as
    /// high as the capsule fits under it instead -- never lower than
    /// standing on the floor. `place_spawn` only promises room for the
    /// agent's body (144 cm), not for the 3 m drop.
    bool under_ceiling = false;
};

/// How much higher than `above_cm` over the floor an arrival may stay. Most
/// shrines' z is 90-150 cm over the floor in front of them, so retail's
/// arrival (3 m over the shrine) lands 3.9-4.5 m over the floor; those are
/// kept as they are. Only one higher than this (a shrine on a ledge, its
/// arrival over the drop) is brought down.
inline constexpr double kArrivalMaxExtraCm = 200.0;

/// The arrival `raw` (`EmberspringSet::arrival`: a capsule centre
/// `above_cm` over `shrine_z`) checked against the floor a player stands on
/// at its (x, y): kept where it is between `above_cm` and `above_cm +
/// kArrivalMaxExtraCm` over that floor (retail's own height, which almost
/// every shrine's is), else put the nearer of the two over it -- raised out
/// of the ground, a rock or a deck it was under, lowered over a drop. The
/// trace starts from a player
/// standing on the shrine's own height there, so the floor nearest the
/// shrine's level wins over one far below it (a quay over the sea bed)
/// or far above (a bridge overhead). `node_platform`: on a platform town's
/// own landscape (`NodePlatforms::keeps`, feet on the shrine's height).
ArrivalGround grounded_arrival(const WorldGround& ground, const std::array<double, 3>& raw, double shrine_z,
                               double above_cm, double search_cm = kSpawnSearchCm, bool node_platform = false);

struct PointLanding {
    /// Capsule centre the teleport places the player at (`above_cm` over `floor_z`, clamped under any low ceiling).
    std::array<double, 3> at{};
    bool grounded = false;
    /// True when `nav_floor_z` held a walkable surface above what `ground` had (a harbour pier, town stair or bridge).
    bool on_navmesh = false;
    bool under_ceiling = false;
    SpawnGround placed;
    double floor_z = 0;
};

/// Lands a point teleport (`!goto x y z`, `!tp x y z`, `!send`, `to_player`, or a GM map click) on the nearest
/// standable floor, `above_cm` (`ActionTeleport::kArrivalAboveCm`) over the surface so `MOVE_Falling` starts half a
/// metre above quantized heightmaps, Detour cells and road splines rather than inside them.
PointLanding land_player_point(const WorldGround& ground, double x, double y, double z, double above_cm,
                               double search_cm = kSpawnSearchCm, bool node_platform = false,
                               std::optional<double> nav_floor_z = std::nullopt);

// ---------------------------------------------------------------------------
// The login rescue.
// ---------------------------------------------------------------------------

/// Feet this deep inside a structure's solid, or under the landscape's
/// surface, are stuck in it; shallower is a capsule on a slope or in the
/// landscape's own 50 cm slab (`GroundOptions::terrain_thickness_cm`).
inline constexpr double kStuckDepthCm = 50.0;
/// Under the landscape, feet more than this over the floor under them --
/// or over none -- are in a void under the world, not stood in a cave: the
/// import's own buried limit (`kUnderLandscapeMaxCm`). Measured with the
/// `WorldGround::kOnFloorCm` the floor under the feet is found with: a cave
/// shrine standing a player's standing height over its floor has its arrival
/// (`EmberspringSet::kArrivalAboveCm` over it) with the feet exactly this far
/// over the floor, and is not stuck (#1114).
inline constexpr double kStuckFallCm = 300.0;
/// A saved position this close (across) to an Emberspring is rescued to its
/// arrival when stuck. Farther away nothing is moved: the rescue is for the
/// Embersprings' bad arrivals (and the falls they started, which go
/// straight down), not a general unstuck -- a dungeon floor a collision
/// file misjudges must not set it off.
inline constexpr double kRescueRadiusCm = 5000.0;

/// What is wrong with standing where a saved position is.
enum class StuckWhy : uint8_t {
    None,         // on a floor, in the open or in a cave: nothing to rescue
    NoData,       // neither file has anything at (x, y), or the point is not finite
    InSolid,      // feet `kStuckDepthCm` or more inside a structure's solid (a rock, the shrine, a wall)
    UnderGround,  // feet `kStuckDepthCm` or more under the landscape, no floor within `kStuckFallCm` under them
    Falling,      // no floor under the feet and no landscape over them: below everything
};
const char* describe(StuckWhy why);

/// Whether a player whose capsule centre is `at`, `kPlayerStandingHeightCm`
/// over its feet, is stuck there (`StuckWhy`).
StuckWhy stuck_at(const WorldGround& ground, const std::array<double, 3>& at);

/// One Emberspring as the rescue sees it.
struct ArrivalSite {
    std::string name;
    double shrine_x = 0, shrine_y = 0, shrine_z = 0;
    /// `EmberspringSet::arrival` for it.
    std::array<double, 3> raw{};
};

struct LoginRescue {
    /// Index into the sites of the nearest within `kRescueRadiusCm`; -1 none.
    int site = -1;
    double site_distance_cm = 0;
    /// What `stuck_at` found at the saved position; None when no site is
    /// near or in a platform town.
    StuckWhy why = StuckWhy::None;
    /// Inside a platform town's footprint (`NodePlatforms::within`): its own
    /// landscape is in neither file, so "under the ground" means nothing
    /// there and nothing is judged.
    bool platform = false;
    /// The saved position is to be replaced with `to`.
    bool moved = false;
    std::array<double, 3> to{};
    /// Stuck, but the site's arrival has no ground of its own either
    /// (not `ArrivalGround::grounded`, or stuck itself): left where it is.
    bool no_ground = false;
};

/// The login rescue for a character whose saved capsule centre is `saved`:
/// near an Emberspring (`kRescueRadiusCm`) and stuck there (`stuck_at`), it
/// is moved to that Emberspring's grounded arrival (`grounded_arrival`).
/// Idempotent: the arrival it moves to is checked not stuck itself, so a
/// second login with the rescued position moves nothing.
LoginRescue rescue_saved_position(const WorldGround& ground, const NodePlatforms& nodes,
                                  const std::vector<ArrivalSite>& sites, const std::array<double, 3>& saved,
                                  double above_cm, double search_cm = kSpawnSearchCm);

/// Non-zero synthetic respawn record carried by a wilderness corrupted respawn offer
/// (`PlayerRespawn::announced` and `judge` treat 0 as "nothing offered").
inline constexpr uint64_t kWildernessCorruptionRespawnRecord = 1ULL;

/// Horizontal exclusion disc around a town/outpost/harbour centre or an Emberspring.
struct WildernessRespawnExclusionDisc {
    double x_cm = 0.0;
    double y_cm = 0.0;
    double radius_cm = 0.0;
};

/// Tuning parameters (converted to centimetres from `config/balance.json` `corruption.wilderness_respawn_*`).
struct WildernessRespawnConfig {
    double min_distance_cm = 60000.0;
    double max_distance_cm = 80000.0;
    double min_town_distance_cm = 20000.0;
    double min_emberspring_distance_cm = 20000.0;
    double min_clearance_floor_cm = 10000.0;
    uint32_t max_attempts = 128;
    double arrival_above_cm = 300.0;
    double spawn_search_cm = kSpawnSearchCm;
    double world_bound_cm = 5000000.0;
};

struct WildernessRespawnPick {
    /// Ground anchor `{x, y, floor_z}` stored in `CorruptionRespawnPoint::point`.
    std::array<double, 3> point{};
    /// Grounded arrival `{x, y, centre_z}` over `point`.
    std::array<double, 3> arrival{};
    double distance_cm = 0.0;
    double town_clearance_cm = 0.0;
    double emberspring_clearance_cm = 0.0;
    bool relaxed_ring = false;
};

using WildernessWaterCheck = std::function<bool(double x_cm, double y_cm, double floor_z_cm)>;

/// Picks a random dry, standable, non-stuck wilderness respawn location around `body` within
/// `[min_distance_cm, max_distance_cm]` (default 600-800 m) that stays outside every platform town
/// (`platforms`), non-platform town/outpost/harbour disc (`towns`), and Emberspring (`embersprings`)
/// by at least the configured clearance margins. Relaxes clearance down to `min_clearance_floor_cm`
/// and then expands rings only when the primary annulus holds no valid dry ground (e.g. a narrow coast).
std::optional<WildernessRespawnPick> pick_corrupted_wilderness_respawn(
    const std::array<double, 3>& body, const WorldGround* ground, const NodePlatforms* platforms,
    const std::vector<WildernessRespawnExclusionDisc>& towns,
    const std::vector<WildernessRespawnExclusionDisc>& embersprings, const WildernessWaterCheck& is_in_water,
    const WildernessRespawnConfig& cfg, uint32_t seed);

}  // namespace aoc::world
