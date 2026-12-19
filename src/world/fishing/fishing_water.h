#pragma once
// Water for the lure (docs/fishing.md "Where you can fish"). SEEN in the records: retail's Cast Fishing Pole throws
// Fishing_Projectile (design/ability-hits.json; design/projectile-records.json: PROJECTILE_Arcing, speed 3500, range
// 15000); AWaterVolume has a FishingDataId (client type layout, the field only); and
// Economy_Fishing_Cast_Fail jumps the montage to CastFail on HasAbilityGatheringFailed(GetInstigator(), "Fishing"),
// which names no water or place. INFERRED from them: the volume the lure lands in picks the interaction, and a lure in
// none fails the gathering, so CastFail. Where it lands and when it fails are in no capture (none casts away from
// water), and which client line a dry cast shows ("Cast hit invalid fishing location." or "Looks like the fish aren't
// biting here.", both loaded in one client function) is UNKNOWN.
//
// The server holds retail's own water volumes (design/water-volumes.json, tools/pak --water; world/water_volumes.h):
// SEEN, every WaterPPV_C SwimmingVolume box, 4,313 of the 5,204 naming the very interaction design/fishing.json
// lists for their region (FishingDataId). The first answer is theirs (`probe_water_near`): water within the cast's
// reach of the player, any way it faces, its surface within a window round the feet, the ground under that surface
// (world/water_ground.h). Without the file the navmesh's water floors answer (`probe_water_ahead`: the polygons under
// every swim volume carry NavMesh::kFlagWater, docs/navmesh.md "Water"), along the line ahead of the player out to the
// reach, nearest first. Where neither can say (no file, no navmesh, a tile not held yet), the cast goes on as before.
#include "world/water_ground.h"
#include "world/water_volumes.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <numbers>
#include <optional>
#include <string>

namespace aoc::world::fishing {

/// How far apart the points along the line are, and how far round each one water counts: a 2 m wide strip with no
/// gap. Chosen, not read: no capture shows where a lure lands.
inline constexpr double kWaterProbeStepCm = 100.0;
inline constexpr double kWaterProbeRadiusCm = 100.0;

enum class WaterAhead { Water, Dry, Unknown };

inline const char* water_ahead_name(WaterAhead found) {
    switch (found) {
    case WaterAhead::Water: return "water";
    case WaterAhead::Dry: return "dry";
    case WaterAhead::Unknown: return "unknown";
    }
    return "unknown";
}

/// Who answered: retail's water volumes, the navmesh's water floors, or nobody.
enum class WaterSource { None, Volumes, Navmesh };

inline const char* water_source_name(WaterSource source) {
    switch (source) {
    case WaterSource::Volumes: return "water volumes";
    case WaterSource::Navmesh: return "navmesh";
    case WaterSource::None: return "none";
    }
    return "none";
}

struct WaterProbe {
    WaterAhead found = WaterAhead::Unknown;
    double distance_cm = 0;   // Water: how far away (Volumes) or ahead (Navmesh) the nearest point with water lies
    int samples = 0;          // the points asked
    int unknown = 0;          // of them, the ones the source could not answer
    WaterSource source = WaterSource::None;
    std::optional<double> surface_z;   // Volumes, Water: the surface found
    uint64_t fishing_id = 0;           // Volumes, Water: its box's FishingDataId (0: none saved)
    bool sea = false;                  // Volumes, Water: its box is the sea's
    bool ground_asked = false;         // Volumes: the ground under the surface was asked (world/water_ground.h)
};

/// A dry probe's `WaterVolumes::why_no_water` in words, for the cast's refusal and `!fishing`. `ground_is` names what the
/// ground was, for a miss on the ground (world/water_ground.h `water_floor_name`).
inline std::string water_miss_text(const WaterMiss& miss, double feet_z, const WaterWindow& window, const char* ground_is) {
    char text[256];
    const double over_feet = (miss.surface_z - feet_z) / 100.0;
    const char* side = over_feet <= 0 ? "under" : "over";
    switch (miss.test) {
    case WaterMiss::Test::NoBox:
        return "no water box in reach";
    case WaterMiss::Test::Window:
        std::snprintf(text, sizeof text, "the nearest box, %.1f m away, has its surface %.1f m %s the feet, which must be "
                      "at most %.1f m under and %.1f m over", miss.distance_cm / 100.0, std::abs(over_feet), side,
                      window.below_cm / 100.0, window.above_cm / 100.0);
        return text;
    case WaterMiss::Test::Anti:
        std::snprintf(text, sizeof text, "the nearest box, %.1f m away, its surface %.1f m %s the feet, is taken out by "
                      "an anti volume", miss.distance_cm / 100.0, std::abs(over_feet), side);
        return text;
    case WaterMiss::Test::Ground:
        std::snprintf(text, sizeof text, "the nearest box, %.1f m away, its surface %.1f m %s the feet, is on land: the "
                      "ground there (%s) stands %.1f m over that surface", miss.distance_cm / 100.0, std::abs(over_feet),
                      side, ground_is, (miss.ground_z - miss.surface_z) / 100.0);
        return text;
    }
    return "?";
}

/// Retail's own volumes answer (world/water_volumes.h `nearest`): Water with the distance, seen from above, to the
/// nearest point within `reach_cm` of (x, y) where a swim or sea box lies, in no anti box, its surface no more than
/// `window.below_cm` under `feet_z` and no more than `window.above_cm` over it, and -- `ground` given -- the ground there
/// under that surface; Dry when there is none. Unknown for numbers that are not finite or a reach below 0.
inline WaterProbe probe_water_near(const WaterVolumes& water, double x, double y, double feet_z, double reach_cm,
                                   const WaterWindow& window, const WaterGroundAt* ground) {
    WaterProbe out;
    out.source = WaterSource::Volumes;
    out.ground_asked = ground && *ground;
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(feet_z) || !std::isfinite(reach_cm) || reach_cm < 0)
        return out;
    out.samples = 1;
    const auto hit = water.nearest(x, y, feet_z, reach_cm, window, ground);
    if (!hit) {
        out.found = WaterAhead::Dry;
        return out;
    }
    out.found = WaterAhead::Water;
    out.distance_cm = hit->distance_cm;
    out.surface_z = hit->surface_z;
    if (hit->box) {
        out.fishing_id = hit->box->fishing_id;
        // tools/pak/Water.cs tags any volume whose top lies at sea_surface_z (3800) as Sea,
        // including inland lakes/splines sitting at sea level (e.g. Bonfire lakes in Nikua, #1578).
        // Only unowned open-ocean volumes count as the sea for fishing table refusal.
        out.sea = hit->box->kind == WaterBox::Kind::Sea && !hit->box->inland_body;
    }
    return out;
}

/// Which table a cast on water the volumes found fishes (docs/fishing.md section 5): the interaction its box's
/// FishingDataId names; with none, a lake's or a river's box (Swim) the ZOI region's table, as every cast did before
/// #980, and the sea's (Sea: the 308 sea boxes that save none) nothing, refused -- #980 was the sea giving lake fish.
enum class WaterTable : uint8_t { Named, Region, Refused };
inline WaterTable water_table(const WaterProbe& water) {
    if (water.fishing_id) return WaterTable::Named;
    return water.sea ? WaterTable::Refused : WaterTable::Region;
}

/// The points every `step_cm` along `facing_deg` (Unreal's yaw: 0 is +x, 90 is +y) from (x, y) itself out to
/// `reach_cm`, the last one at the reach, asked in that order: `water_at(x, y)` answers true (water there), false
/// (dry) or nullopt (it cannot say). Water at the first point that has it; Dry when every point answered no;
/// Unknown when none had water and one or more could not say. A reach below 0, a step that is not positive, or more
/// than kMostWaterProbePoints points asks nothing: Unknown.
inline constexpr double kMostWaterProbePoints = 10000;
template <class WaterAt>
WaterProbe probe_water_ahead(double x, double y, double facing_deg, double reach_cm, double step_cm,
                             WaterAt&& water_at) {
    WaterProbe out;
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(facing_deg) || !std::isfinite(reach_cm) ||
        !std::isfinite(step_cm) || reach_cm < 0 || step_cm <= 0 || reach_cm / step_cm > kMostWaterProbePoints)
        return out;
    const double bearing = facing_deg * std::numbers::pi / 180.0;
    const double dx = std::cos(bearing), dy = std::sin(bearing);
    for (int i = 0;; ++i) {
        const double along = std::min(i * step_cm, reach_cm);
        ++out.samples;
        const std::optional<bool> wet = water_at(x + dx * along, y + dy * along);
        if (!wet) {
            ++out.unknown;
        } else if (*wet) {
            out.found = WaterAhead::Water;
            out.distance_cm = along;
            return out;
        }
        if (along >= reach_cm) break;
    }
    out.found = out.unknown ? WaterAhead::Unknown : WaterAhead::Dry;
    return out;
}

}  // namespace aoc::world::fishing
