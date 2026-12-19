// Holds the bodies for emberspring_ground.h; its file comment explains the thing.
#include "world/emberspring_ground.h"
#include "world/monster_definition.h"

#include <algorithm>
#include <cmath>
#include <random>

namespace aoc::world {

namespace {

double clamp_under_ceiling(const WorldGround& ground, double x, double y, double floor_z, double centre,
                           bool& under_ceiling) {
    // The capsule's top must stay under whatever solid lies over the floor, or it is let go with its head in a roof.
    for (const auto& f : ground.floors(x, y)) {
        if (std::abs(f.z - floor_z) > WorldGround::kOnFloorCm) continue;
        const double top = f.z + f.headroom_cm - WorldGround::kOnFloorCm;
        if (centre + kDefaultCapsuleHalfHeightCm > top) {
            centre = std::max(floor_z + kPlayerStandingHeightCm, top - kDefaultCapsuleHalfHeightCm);
            under_ceiling = true;
        }
        break;
    }
    return centre;
}

bool solid_covers_feet(const WorldGround& ground, double x, double y, double feet) {
    for (const auto& f : ground.floors(x, y))
        if (!f.terrain && f.bottom_cm < feet && feet < f.z - kStuckDepthCm) return true;
    return false;
}

}  // namespace

ArrivalGround grounded_arrival(const WorldGround& ground, const std::array<double, 3>& raw, double shrine_z,
                               double above_cm, double search_cm, bool node_platform) {
    ArrivalGround out;
    out.at = raw;
    out.floor_z = shrine_z;
    // A player standing at the arrival's (x, y) on the shrine's own height.
    out.placed = place_spawn(ground, raw[0], raw[1], shrine_z + kPlayerStandingHeightCm, kPlayerStandingHeightCm,
                             GroundAgent{}, search_cm, node_platform);  // the navmesh's default agent, which a
                                                                       // player's 22 cm capsule is widened to
    if (!out.placed.known) return out;
    out.grounded = true;
    out.floor_z = out.placed.z - kPlayerStandingHeightCm;
    // Retail's own height wherever it is sane: most shrines' z is about a
    // metre over their floor, so retail's arrival, 3 m over the shrine, is
    // about 4 m over the floor, and that is kept. Only an arrival lower than
    // `above_cm` over the floor (buried, inside, under a deck) is raised,
    // and one more than `kArrivalMaxExtraCm` over that (off a ledge) lowered.
    const double wanted = std::clamp(raw[2], out.floor_z + above_cm, out.floor_z + above_cm + kArrivalMaxExtraCm);
    const double centre = clamp_under_ceiling(ground, out.placed.x, out.placed.y, out.floor_z, wanted,
                                              out.under_ceiling);
    out.at = {out.placed.x, out.placed.y, centre};
    out.dz_cm = out.at[2] - raw[2];
    return out;
}

PointLanding land_player_point(const WorldGround& ground, double x, double y, double z, double above_cm,
                               double search_cm, bool node_platform, std::optional<double> nav_floor_z) {
    PointLanding out;
    out.at = {x, y, z};
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return out;
    const double feet = z - kPlayerStandingHeightCm;
    const GroundAgent agent{};  // RecastNavMesh-Default (radius 35, height 144), which a 22 cm player capsule widens to
    out.placed = place_spawn(ground, x, y, z, kPlayerStandingHeightCm, agent, search_cm, node_platform);
    if (!out.placed.known && out.placed.why == SpawnGround::Why::NoFloor && !node_platform) {
        if (const auto landscape = ground.landscape_z(x, y);
            landscape && std::abs(feet - *landscape) > kKeepDzCm) {
            out.placed = place_spawn(ground, x, y, *landscape + kPlayerStandingHeightCm, kPlayerStandingHeightCm, agent,
                                     std::max(search_cm, kOutOfSolidSearchCm), false);
        }
    }
    constexpr double kNavDeckLeadCm = 30.0;
    if (nav_floor_z && std::isfinite(*nav_floor_z) && std::abs(*nav_floor_z - feet) <= kStuckFallCm &&
        (!out.placed.known || *nav_floor_z > (out.placed.z - kPlayerStandingHeightCm) + kNavDeckLeadCm) &&
        !solid_covers_feet(ground, x, y, *nav_floor_z + WorldGround::kOnFloorCm)) {
        out.grounded = true;
        out.on_navmesh = true;
        out.floor_z = *nav_floor_z;
        out.at = {x, y, clamp_under_ceiling(ground, x, y, out.floor_z, out.floor_z + above_cm, out.under_ceiling)};
        return out;
    }
    if (out.placed.known) {
        out.grounded = true;
        out.floor_z = out.placed.z - kPlayerStandingHeightCm;
        out.at = {out.placed.x, out.placed.y,
                  clamp_under_ceiling(ground, out.placed.x, out.placed.y, out.floor_z, out.floor_z + above_cm,
                                      out.under_ceiling)};
        return out;
    }
    if (out.placed.why == SpawnGround::Why::FarUp) {
        std::optional<double> below_z;
        for (const auto& f : ground.floors(x, y))
            if (f.z <= feet + WorldGround::kOnFloorCm) below_z = f.z;
        if (below_z) {
            out.grounded = true;
            out.floor_z = *below_z;
            out.at = {x, y, clamp_under_ceiling(ground, x, y, out.floor_z, out.floor_z + above_cm, out.under_ceiling)};
            return out;
        }
    }
    if (const auto landscape = ground.landscape_z(x, y); landscape && feet < *landscape - kStuckDepthCm) {
        out.grounded = true;
        out.floor_z = *landscape;
        out.at = {x, y, *landscape + above_cm};
    }
    return out;
}

const char* describe(StuckWhy why) {
    switch (why) {
        case StuckWhy::None: return "not stuck";
        case StuckWhy::NoData: return "no data";
        case StuckWhy::InSolid: return "inside a solid";
        case StuckWhy::UnderGround: return "under the ground";
        case StuckWhy::Falling: return "falling under everything";
    }
    return "?";
}

StuckWhy stuck_at(const WorldGround& ground, const std::array<double, 3>& at) {
    const double x = at[0], y = at[1];
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(at[2])) return StuckWhy::NoData;
    const double feet = at[2] - kPlayerStandingHeightCm;
    const auto here = ground.floors(x, y);
    if (here.empty()) return StuckWhy::NoData;
    const GroundFloor* below = nullptr;  // the highest floor at or under the feet
    for (const auto& f : here) {
        // The landscape's own slab is judged by its surface, below.
        if (!f.terrain && f.bottom_cm < feet && feet < f.z - kStuckDepthCm) return StuckWhy::InSolid;
        if (f.z <= feet + WorldGround::kOnFloorCm) below = &f;
    }
    const auto landscape = ground.landscape_z(x, y);
    if (landscape && feet < *landscape - kStuckDepthCm &&
        (!below || feet - below->z > kStuckFallCm + WorldGround::kOnFloorCm))
        return StuckWhy::UnderGround;
    if (!below && !(landscape && *landscape > feet)) return StuckWhy::Falling;
    return StuckWhy::None;
}

LoginRescue rescue_saved_position(const WorldGround& ground, const NodePlatforms& nodes,
                                  const std::vector<ArrivalSite>& sites, const std::array<double, 3>& saved,
                                  double above_cm, double search_cm) {
    LoginRescue out;
    out.to = saved;
    double best = kRescueRadiusCm;
    for (size_t i = 0; i < sites.size(); ++i) {
        const double d = std::hypot(sites[i].shrine_x - saved[0], sites[i].shrine_y - saved[1]);
        if (d <= best) {
            best = d;
            out.site = static_cast<int>(i);
        }
    }
    if (out.site < 0) return out;
    out.site_distance_cm = best;
    if (nodes.within(saved[0], saved[1])) {
        out.platform = true;
        return out;
    }
    out.why = stuck_at(ground, saved);
    if (out.why == StuckWhy::None || out.why == StuckWhy::NoData) return out;
    const auto& site = sites[static_cast<size_t>(out.site)];
    // The town's rule for the arrival as the server's own arrival takes it
    // (`emberspring_arrival`): feet on the shrine's height there.
    const auto arrival = grounded_arrival(ground, site.raw, site.shrine_z, above_cm, search_cm,
                                          nodes.keeps(ground, site.raw[0], site.raw[1], site.shrine_z));
    if (!arrival.grounded || stuck_at(ground, arrival.at) != StuckWhy::None) {
        out.no_ground = true;
        return out;
    }
    out.moved = true;
    out.to = arrival.at;
    return out;
}

std::optional<WildernessRespawnPick> pick_corrupted_wilderness_respawn(
    const std::array<double, 3>& body, const WorldGround* ground, const NodePlatforms* platforms,
    const std::vector<WildernessRespawnExclusionDisc>& towns,
    const std::vector<WildernessRespawnExclusionDisc>& embersprings, const WildernessWaterCheck& is_in_water,
    const WildernessRespawnConfig& cfg, uint32_t seed) {
    if (!std::isfinite(body[0]) || !std::isfinite(body[1]) || !std::isfinite(body[2])) return std::nullopt;
    const double min_r = std::max(0.0, cfg.min_distance_cm);
    const double max_r = std::max(min_r, cfg.max_distance_cm);
    if (!(max_r > 0.0) || !std::isfinite(min_r) || !std::isfinite(max_r)) return std::nullopt;

    const double strict_town = std::max(0.0, cfg.min_town_distance_cm);
    const double strict_shrine = std::max(0.0, cfg.min_emberspring_distance_cm);
    const double floor_clear = std::max(0.0, cfg.min_clearance_floor_cm);
    const double floor_town = std::min(strict_town, floor_clear);
    const double floor_shrine = std::min(strict_shrine, floor_clear);
    const uint32_t attempts = std::max<uint32_t>(1, cfg.max_attempts);
    constexpr double kTwoPi = 6.28318530717958647692;

    auto outside_exclusions = [&](double x, double y, double town_margin, double shrine_margin) -> bool {
        if (!std::isfinite(x) || !std::isfinite(y)) return false;
        if (std::abs(x) > cfg.world_bound_cm || std::abs(y) > cfg.world_bound_cm) return false;
        if (platforms && platforms->within_margin(x, y, town_margin)) return false;
        for (const auto& t : towns) {
            const double excl = std::max(0.0, t.radius_cm) + town_margin;
            const double dx = x - t.x_cm, dy = y - t.y_cm;
            if (dx * dx + dy * dy < excl * excl) return false;
        }
        for (const auto& s : embersprings) {
            const double excl = std::max(0.0, s.radius_cm) + shrine_margin;
            const double dx = x - s.x_cm, dy = y - s.y_cm;
            if (dx * dx + dy * dy < excl * excl) return false;
        }
        return true;
    };

    auto evaluate_candidate = [&](double cx, double cy, double r_lo, double r_hi, double town_margin,
                                  double shrine_margin, bool relaxed_ring) -> std::optional<WildernessRespawnPick> {
        if (!outside_exclusions(cx, cy, town_margin, shrine_margin)) return std::nullopt;

        std::array<double, 3> anchor{cx, cy, body[2]};
        std::array<double, 3> arrival{cx, cy, body[2] + cfg.arrival_above_cm};
        if (ground) {
            const auto lz = ground->landscape_z(cx, cy);
            if (!lz || !std::isfinite(*lz)) return std::nullopt;
            const std::array<double, 3> raw{cx, cy, *lz + cfg.arrival_above_cm};
            const auto grounded =
                grounded_arrival(*ground, raw, *lz, cfg.arrival_above_cm, cfg.spawn_search_cm, /*node_platform=*/false);
            if (!grounded.grounded) return std::nullopt;
            if (grounded.placed.why != SpawnGround::Why::OnFloor && grounded.placed.why != SpawnGround::Why::Moved)
                return std::nullopt;
            if (grounded.placed.was_inside || grounded.placed.buried || grounded.placed.cramped ||
                grounded.placed.far_out)
                return std::nullopt;
            if (stuck_at(*ground, grounded.at) != StuckWhy::None) return std::nullopt;
            if (!outside_exclusions(grounded.at[0], grounded.at[1], town_margin, shrine_margin)) return std::nullopt;
            anchor = {grounded.at[0], grounded.at[1], grounded.floor_z};
            arrival = grounded.at;
        }

        const double dist = std::hypot(anchor[0] - body[0], anchor[1] - body[1]);
        if (!std::isfinite(dist) || dist < r_lo || dist > r_hi) return std::nullopt;
        if (is_in_water && is_in_water(anchor[0], anchor[1], anchor[2])) return std::nullopt;
        return WildernessRespawnPick{anchor, arrival, dist, town_margin, shrine_margin, relaxed_ring};
    };

    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> unit(0.0, 1.0);

    auto try_ring = [&](double r_lo, double r_hi, double town_margin, double shrine_margin,
                        bool relaxed_ring) -> std::optional<WildernessRespawnPick> {
        if (!(r_hi > r_lo) && !(r_hi == r_lo && r_hi > 0.0)) return std::nullopt;
        const double r_lo2 = r_lo * r_lo;
        const double span2 = r_hi * r_hi - r_lo2;
        for (uint32_t i = 0; i < attempts; ++i) {
            const double r = std::sqrt(r_lo2 + unit(rng) * span2);
            const double theta = unit(rng) * kTwoPi;
            if (auto pick = evaluate_candidate(body[0] + r * std::cos(theta), body[1] + r * std::sin(theta), r_lo, r_hi,
                                               town_margin, shrine_margin, relaxed_ring))
                return pick;
        }
        // Deterministic stratified sweep with random phase so a narrow peninsula inside the annulus is never missed.
        const double phase = unit(rng) * kTwoPi;
        constexpr int kAngles = 36;
        constexpr double kRadialFracs[3] = {0.5, 0.2, 0.85};
        for (double frac : kRadialFracs) {
            const double r = r_lo + frac * (r_hi - r_lo);
            for (int a = 0; a < kAngles; ++a) {
                const double theta = phase + (kTwoPi * a) / static_cast<double>(kAngles);
                if (auto pick = evaluate_candidate(body[0] + r * std::cos(theta), body[1] + r * std::sin(theta), r_lo,
                                                   r_hi, town_margin, shrine_margin, relaxed_ring))
                    return pick;
            }
        }
        return std::nullopt;
    };

    // 1. Primary annulus [min_r, max_r] (600-800 m) with full strict town & Emberspring clearance (200 m).
    if (auto pick = try_ring(min_r, max_r, strict_town, strict_shrine, false)) return pick;
    // 2. Primary annulus with relaxed clearance down to floor (100 m) when coastal/cramped terrain blocks 200 m.
    if (floor_town < strict_town || floor_shrine < strict_shrine) {
        if (auto pick = try_ring(min_r, max_r, floor_town, floor_shrine, false)) return pick;
    }
    // 3. Expanded wilderness rings (only if the entire 600-800 m annulus is unstandable / ocean / town).
    if (auto pick = try_ring(max_r, max_r * 1.5, strict_town, strict_shrine, true)) return pick;
    if (floor_town < strict_town || floor_shrine < strict_shrine) {
        if (auto pick = try_ring(max_r, max_r * 1.5, floor_town, floor_shrine, true)) return pick;
    }
    const double inner_lo = std::min(min_r * 0.5, std::max(floor_town, floor_shrine));
    if (min_r > inner_lo + 1000.0) {
        if (auto pick = try_ring(inner_lo, min_r, strict_town, strict_shrine, true)) return pick;
        if (floor_town < strict_town || floor_shrine < strict_shrine) {
            if (auto pick = try_ring(inner_lo, min_r, floor_town, floor_shrine, true)) return pick;
        }
    }
    if (auto pick = try_ring(max_r * 1.5, max_r * 2.5, floor_town, floor_shrine, true)) return pick;
    return std::nullopt;
}

}  // namespace aoc::world
