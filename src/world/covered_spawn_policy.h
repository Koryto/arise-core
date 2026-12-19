#pragma once
// Protects population placements standing under low roofs, canopies, or porches
// from the client's delayed SnapToGround trace (#1935, #968).
//
// When InteractInfo.bExactLocationSpawn is false, ANPCCharacter runs a floor
// snap 10-120 s after spawn that traces downward from 2.5 capsule half-heights
// above the capsule center (~3.5 half-heights above the feet, 3.4-4.0 m). Any
// roof or awning below that trace origin (such as the Ruins of Aela stables
// over Node_Animal_Horse) intercepts the trace first and teleports the NPC onto
// the roof. Flagging such covered placements with exact_location_spawn = true
// keeps them grounded on their authored floor while leaving open-sky spawns
// untouched.

#include "world/monster_population.h"
#include "world/world_ground.h"

#include <cstddef>

namespace aoc::world {

class CoveredSpawnPolicy {
public:
    struct Config {
        /// Client ANPCCharacter SnapToGround starts 2.5 half-heights above the
        /// capsule center (3.5 half-heights above the feet).
        double trace_half_height_multiplier = 3.5;
        /// Safety margin above the trace origin for sloped roofs and capsule clearance.
        double trace_margin_cm = 50.0;
        /// Minimum overhead ceiling distance (cm) considered unsafe for client SnapToGround.
        double min_overhead_check_cm = 400.0;
        /// Minimum headroom (cm) indicating a walkable covered interior rather than a
        /// placement buried immediately beneath a thin slab.
        double min_walkable_headroom_cm = 120.0;
        /// Maximum vertical distance (cm) between placement feet and a matching floor.
        double floor_match_tolerance_cm = 120.0;
    };

    struct Result {
        size_t flagged_placements = 0;
        size_t flagged_alternatives = 0;
    };

    /// Computes the overhead ceiling threshold (cm above feet) below which a client
    /// SnapToGround trace would hit a roof/canopy before reaching the placement's floor.
    static double trace_ceiling_threshold_cm(const NpcPlacement& placement, const Config& config);
    static double trace_ceiling_threshold_cm(const NpcPlacement& placement) {
        return trace_ceiling_threshold_cm(placement, Config{});
    }

    /// Returns true if `placement` is not yet exact_location_spawn and stands on a
    /// floor whose overhead structure lies below the client's SnapToGround trace origin.
    static bool is_under_low_cover(const NpcPlacement& placement, const WorldGround& ground, const Config& config);
    static bool is_under_low_cover(const NpcPlacement& placement, const WorldGround& ground) {
        return is_under_low_cover(placement, ground, Config{});
    }

    /// Flags every placement and respawn alternative standing under a low roof or canopy
    /// with `interact_info.exact_location_spawn = true`.
    static Result apply(MonsterPopulation& population, const WorldGround& ground, const Config& config);
    static Result apply(MonsterPopulation& population, const WorldGround& ground) {
        return apply(population, ground, Config{});
    }
};

}  // namespace aoc::world
