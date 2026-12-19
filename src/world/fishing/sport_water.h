#pragma once
// Where a hooked sport fish, and the corpse it leaves, may be: in the water a box of design/water-volumes.json holds
// and the ground lies under (world/water_ground.h: the swim boxes overhang the bank, so a box alone says "water" on
// the shore), no higher than the height the fish swims at, and off the floor there. The server owns the fish's
// position -- its root motion is integrated in GameServer::sport_move and every step goes out in the fish's
// ReplicatedMovement (docs/sport-fishing.md section 3) -- so nothing else keeps it out of the landscape (#1693).
//
// Pure: no GameServer. The caller hands it the ground (world/water_ground.h `water_ground_for`).
#include "world/fishing/sport_catalog.h"
#include "world/water_volumes.h"

#include <array>

namespace aoc::world::fishing {

/// The window round the fish's own height that its water's surface must lie in: the fish swims under its water's
/// surface by the spawn depth (design/sport-fishing.json rules fish_spawn_z_offset_cm, 60 cm), and the boxes the bite
/// was placed in lie within 6 m of it (GameServer::sport_bite asks its surface with the same window).
inline constexpr WaterWindow kSportFishWaterWindow{600.0, 600.0};

/// `candidate`, kept where the fish may be when it moves there from `from` (both in world cm):
///   - across: the farthest point on the way from `from` to `candidate` that lies in `water`'s boxes (swim boxes for
///     fresh water, the sea's for salt) with `ground` under their surface; `from` itself when it is in no such water;
///   - up and down: no higher than `swim_z` (the height the fish surfaced at), no deeper than `max_depth_cm` under
///     `swim_z` when positive (#1875: prevents stacked Dives sinking into deep ocean), and no lower than `body_cm` over
///     the floor `ground` gives there -- or the water's surface, where the water is shallower than that; never under
///     the floor.
/// `ground` may be null (no landscape loaded, or the fish under it): then the boxes alone answer and the floor is not
/// asked. Without water volumes the fish keeps `candidate` across.
std::array<double, 3> sport_keep_in_water(const WaterVolumes* water_volumes, const WaterGroundAt* ground, SportWater water,
                                          const std::array<double, 3>& from, const std::array<double, 3>& candidate,
                                          double swim_z, double body_cm, double max_depth_cm = 0.0);

}  // namespace aoc::world::fishing
