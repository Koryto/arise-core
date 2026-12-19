// Holds the bodies for creature_ground.h; its file comment explains the thing.
#include "world/creature_ground.h"
#include "world/monster_definition.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace aoc::world {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kOnFloorCm = WorldGround::kOnFloorCm;
// A spawn this close to where it was placed has not been moved.
constexpr double kStillCm = 5.0;
// Feet this close over a floor stand on it, for the keep under a floor far up:
// the import's own 50 cm a placement may float over the landscape and still be
// on it (tools/population_placement.py FLOAT_LIMIT_CM).
constexpr double kOnItsFloorCm = 50.0;
// The slide's turns off the way the step was going, tried in this order.
constexpr double kSlideTurnsDeg[] = {35.0, -35.0, 70.0, -70.0};
}  // namespace

GroundAgent creature_agent(double body_radius_cm) {
    GroundAgent agent;   // RecastNavMesh-Default: radius 35, height 144, step 100, slope 52
    if (std::isfinite(body_radius_cm)) agent.radius_cm = std::clamp(body_radius_cm, agent.radius_cm, kMaxAgentRadiusCm);
    return agent;
}

GroundAgent walking_agent(double body_radius_cm, bool large) {
    return large ? creature_agent(body_radius_cm) : GroundAgent{};
}

GroundAgent creature_body_agent(double body_radius_cm, double standing_cm) {
    auto agent = creature_agent(body_radius_cm);
    if (std::isfinite(standing_cm)) agent.height_cm = std::max(agent.height_cm, 2.0 * (standing_cm - kGroundClearanceCm));
    return agent;
}

const char* describe(SpawnGround::Why why) {
    switch (why) {
    case SpawnGround::Why::OnFloor: return "on its floor";
    case SpawnGround::Why::Moved: return "put on the nearest floor it can stand on";
    case SpawnGround::Why::NoData: return "no landscape or structure there";
    case SpawnGround::Why::NoFloor: return "no floor it can stand on within reach";
    case SpawnGround::Why::FarDown: return "in a node town: the only floor is more than 3 m under it";
    case SpawnGround::Why::FarUp: return "the only floor is more than 3 m over it, with a floor of its own under it";
    case SpawnGround::Why::RiderOffFiles: return "its rider stands on a floor the files do not hold";
    }
    return "?";
}

bool town_wildlife(const std::string& class_path) {
    return class_path.find("/PCRaces/Node/") == std::string::npos &&
           class_path.find("/PCRaces/Guards/") == std::string::npos;
}

bool stands_on_own_landscape(const std::string& map_name, std::optional<uint8_t> node_type,
                             const std::array<double, 3>& location) {
    return map_name == "Verra_World_Master" && node_type && *node_type != 0 &&
           (location[0] != 0.0 || location[1] != 0.0);
}

NodePlatforms::NodePlatforms(const std::vector<PlatformNode>& nodes, std::vector<PlatformLayout> layouts)
    : layouts_(std::move(layouts)) {
    for (const auto& node : nodes) {
        const auto layout = std::find_if(layouts_.begin(), layouts_.end(),
                                         [&](const PlatformLayout& l) { return l.guid == node.layout; });
        if (layout == layouts_.end()) {
            centres_.push_back({node.x, node.y});
            continue;
        }
        const double yaw = node.yaw_deg * kPi / 180.0;
        sites_.push_back({node.x, node.y, node.z, std::cos(yaw), std::sin(yaw),
                          static_cast<size_t>(layout - layouts_.begin()), node.guid});
    }
}

std::vector<PlatformLayout> NodePlatforms::read_layouts(const std::filesystem::path& path, std::string& problem) {
    std::vector<PlatformLayout> out;
    std::ifstream file(path);
    if (!file) {
        problem = "no such file";
        return out;
    }
    try {
        const auto doc = nlohmann::json::parse(file);
        for (const auto& entry : doc.at("layouts")) {
            PlatformLayout layout;
            layout.guid = static_cast<int64_t>(std::stoull(entry.at("guid").get<std::string>(), nullptr, 0));
            layout.name = entry.at("name").get<std::string>();
            layout.component_cm = entry.at("component_cm").get<double>();
            layout.columns = entry.at("columns").get<int>();
            layout.rows = entry.at("rows").get<int>();
            const auto& extent = entry.at("extent_cm");
            layout.x0 = extent.at(0).get<double>();
            layout.y0 = extent.at(1).get<double>();
            if (!(layout.component_cm > 0) || layout.columns <= 0 || layout.rows <= 0 || layout.columns > 1024 ||
                layout.rows > 1024)
                throw std::runtime_error(layout.name + ": no component grid");
            const double nan = std::numeric_limits<double>::quiet_NaN();
            layout.z.assign(static_cast<size_t>(layout.columns) * static_cast<size_t>(layout.rows), {nan, nan});
            for (const auto& row : entry.at("components")) {
                const double i = (row.at(0).get<double>() - layout.x0) / layout.component_cm;
                const double j = (row.at(1).get<double>() - layout.y0) / layout.component_cm;
                const long ci = std::lround(i), cj = std::lround(j);
                if (std::abs(i - ci) > 1e-3 || std::abs(j - cj) > 1e-3 || ci < 0 || cj < 0 || ci >= layout.columns ||
                    cj >= layout.rows)
                    throw std::runtime_error(layout.name + ": a component off its grid");
                layout.z[static_cast<size_t>(cj) * static_cast<size_t>(layout.columns) + static_cast<size_t>(ci)] = {
                    row.at(2).get<double>(), row.at(3).get<double>()};
            }
            out.push_back(std::move(layout));
        }
    } catch (const std::exception& e) {
        problem = e.what();
        out.clear();
        return out;
    }
    if (out.empty()) problem = "no layouts";
    return out;
}

bool NodePlatforms::in_box(double x, double y) const {
    for (const auto& c : centres_)
        if (std::abs(x - c[0]) < kNodePlatformBoxCm && std::abs(y - c[1]) < kNodePlatformBoxCm) return true;
    return false;
}

std::optional<NodePlatforms::InFootprint> NodePlatforms::in_footprint(double x, double y) const {
    if (!std::isfinite(x) || !std::isfinite(y)) return std::nullopt;
    for (const auto& site : sites_) {
        const auto& layout = layouts_[site.layout];
        // Into the level's frame: the world point turned back by the node's yaw.
        const double dx = x - site.x, dy = y - site.y;
        const double lx = site.cos_yaw * dx + site.sin_yaw * dy;
        const double ly = -site.sin_yaw * dx + site.cos_yaw * dy;
        const double i = std::floor((lx - layout.x0) / layout.component_cm);
        const double j = std::floor((ly - layout.y0) / layout.component_cm);
        if (i < 0 || j < 0 || i >= layout.columns || j >= layout.rows) continue;
        const auto& z = layout.z[static_cast<size_t>(j) * static_cast<size_t>(layout.columns) + static_cast<size_t>(i)];
        if (std::isnan(z[0])) continue;
        return InFootprint{&site, lx, ly, &z};
    }
    return std::nullopt;
}

std::optional<PlatformCell> NodePlatforms::cell(double x, double y) const {
    const auto at = in_footprint(x, y);
    if (!at) return std::nullopt;
    return PlatformCell{at->site->z + (*at->z)[0], at->site->z + (*at->z)[1]};
}

std::optional<double> NodePlatforms::landscape(double x, double y) const {
    if (const auto s = surface(x, y)) return s->z;
    return std::nullopt;
}

std::optional<TownGroundPoint> NodePlatforms::surface(double x, double y) const {
    if (heights_.empty()) return std::nullopt;
    const auto at = in_footprint(x, y);
    if (!at) return std::nullopt;
    const auto over = heights_.over_node(at->site->guid, at->lx, at->ly);
    if (!over) return std::nullopt;
    return TownGroundPoint{at->site->z + *over, std::hypot(at->lx, at->ly) <= kTownBowlRadiusCm};
}

std::optional<std::array<double, 4>> NodePlatforms::overlap_box(double min_x, double min_y, double max_x,
                                                                double max_y) const {
    if (sites_.empty() || heights_.empty()) return std::nullopt;
    double x0 = std::numeric_limits<double>::infinity(), y0 = x0;
    double x1 = -x0, y1 = -x0;
    for (const auto& s : sites_) {
        const auto& l = layouts_[s.layout];
        const double lx[2] = {l.x0, l.x0 + l.columns * l.component_cm};
        const double ly[2] = {l.y0, l.y0 + l.rows * l.component_cm};
        double sx0 = std::numeric_limits<double>::infinity(), sy0 = sx0, sx1 = -sx0, sy1 = -sx0;
        for (double u : lx)
            for (double v : ly) {
                const double wx = s.x + s.cos_yaw * u - s.sin_yaw * v;
                const double wy = s.y + s.sin_yaw * u + s.cos_yaw * v;
                sx0 = std::min(sx0, wx); sx1 = std::max(sx1, wx);
                sy0 = std::min(sy0, wy); sy1 = std::max(sy1, wy);
            }
        if (sx1 < min_x || sx0 > max_x || sy1 < min_y || sy0 > max_y) continue;
        x0 = std::min(x0, std::max(min_x, sx0));
        y0 = std::min(y0, std::max(min_y, sy0));
        x1 = std::max(x1, std::min(max_x, sx1));
        y1 = std::max(y1, std::min(max_y, sy1));
    }
    if (!(x0 <= x1 && y0 <= y1)) return std::nullopt;
    return std::array<double, 4>{x0, y0, x1, y1};
}

bool NodePlatforms::within(double x, double y) const { return cell(x, y).has_value() || in_box(x, y); }

bool NodePlatforms::within_margin(double x, double y, double margin_cm) const {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(margin_cm)) return false;
    const double m = margin_cm > 0.0 ? margin_cm : 0.0;
    const double m2 = m * m;
    for (const auto& c : centres_) {
        const double ddx = std::max(0.0, std::abs(x - c[0]) - kNodePlatformBoxCm);
        const double ddy = std::max(0.0, std::abs(y - c[1]) - kNodePlatformBoxCm);
        if (ddx * ddx + ddy * ddy <= m2) return true;
    }
    for (const auto& site : sites_) {
        const auto& layout = layouts_[site.layout];
        const double dx = x - site.x, dy = y - site.y;
        const double lx = site.cos_yaw * dx + site.sin_yaw * dy;
        const double ly = -site.sin_yaw * dx + site.cos_yaw * dy;
        const double x1 = layout.x0 + layout.columns * layout.component_cm;
        const double y1 = layout.y0 + layout.rows * layout.component_cm;
        if (lx < layout.x0 - m || lx > x1 + m || ly < layout.y0 - m || ly > y1 + m) continue;
        const int i0 = std::max(0, static_cast<int>(std::floor((lx - m - layout.x0) / layout.component_cm)));
        const int i1 = std::min(layout.columns - 1, static_cast<int>(std::floor((lx + m - layout.x0) / layout.component_cm)));
        const int j0 = std::max(0, static_cast<int>(std::floor((ly - m - layout.y0) / layout.component_cm)));
        const int j1 = std::min(layout.rows - 1, static_cast<int>(std::floor((ly + m - layout.y0) / layout.component_cm)));
        for (int cj = j0; cj <= j1; ++cj) {
            const double cy0 = layout.y0 + cj * layout.component_cm;
            const double cy1 = cy0 + layout.component_cm;
            const double ddy = std::max({0.0, cy0 - ly, ly - cy1});
            for (int ci = i0; ci <= i1; ++ci) {
                const auto& z = layout.z[static_cast<size_t>(cj) * static_cast<size_t>(layout.columns) + static_cast<size_t>(ci)];
                if (std::isnan(z[0])) continue;
                const double cx0 = layout.x0 + ci * layout.component_cm;
                const double cx1 = cx0 + layout.component_cm;
                const double ddx = std::max({0.0, cx0 - lx, lx - cx1});
                if (ddx * ddx + ddy * ddy <= m2) return true;
            }
        }
    }
    return false;
}

bool NodePlatforms::keeps(const WorldGround& ground, double x, double y, double feet) const {
    const auto c = cell(x, y);
    if (!c) return in_box(x, y);
    if (!(feet > c->top + kKeepDzCm)) return true;
    // The last floor at or under the feet, as `place_spawn` reads it.
    std::optional<double> below;
    for (const auto& f : ground.floors(x, y))
        if (f.z <= feet + kOnFloorCm) below = f.z;
    return !(below && *below >= c->bottom - kKeepDzCm);
}

namespace {

// Room for the agent's body over a floor, and the floor not inside the ground
// (`WorldGround::under_landscape`): what a spawn may be stood on, steep or not.
bool roomy(const WorldGround& ground, const GroundPlace& place, const GroundAgent& agent) {
    return place.floor.headroom_cm >= agent.height_cm && !ground.under_landscape(place.floor, place.x, place.y);
}

// The floor `place_spawn` takes when `WorldGround::place` found none it may
// stand on for feet inside a solid, buried in the ground, or with no room for
// the body over them: never left in there. Of these two, the nearer -- across
// plus up or down from the height it is looked for from:
//  1. The nearest open ground within `kOutOfSolidSearchCm`, looked for from
//     the landscape's own surface: for feet inside a solid grounded in it
//     (above or below the surface) -- the floor retail's trace stands such a
//     spawn on, inside the rock -- so it stands beside the rock at its foot
//     rather than on a ledge its feet happened to be level with or a steep
//     cliff face over buried feet; over buried feet, the ground they are in.
//  2. Up through what it is in: the first floor at or over its feet with room
//     for its body -- the solid's own top, however far up, the surface over
//     buried feet, the floor over a slab too low to stand under -- without
//     overriding a standable floor from (1) with a non-standable slope.
std::optional<GroundPlace> out_of_solid(const WorldGround& ground, double x, double y, double feet, bool buried,
                                        const std::vector<GroundFloor>& here, const GroundAgent& agent,
                                        double search_cm) {
    double from = feet;
    if (const auto landscape = ground.landscape_z(x, y)) {
        if (buried) {
            if (*landscape > feet) from = *landscape;
        } else {
            for (const auto& f : here)
                if (f.bottom_cm < feet && feet < f.z - kOnFloorCm && f.grounded && *landscape > f.bottom_cm)
                    from = *landscape;
        }
    }
    std::optional<GroundPlace> best;
    double best_cost = std::numeric_limits<double>::infinity();
    if (const auto beside = ground.place(x, y, from, agent, SettleReach{}, std::max(search_cm, kOutOfSolidSearchCm));
        beside && roomy(ground, *beside, agent)) {
        best = beside;
        best_cost = std::hypot(beside->x - x, beside->y - y) + std::abs(beside->floor.z - from);
    }
    for (const auto& f : here)
        if (f.z >= feet - kOnFloorCm && f.headroom_cm >= agent.height_cm && !ground.under_landscape(f, x, y)) {
            const bool worse_slope =
                best && WorldGround::standable(best->floor, agent) && !WorldGround::standable(f, agent);
            if (!worse_slope && std::abs(f.z - from) < best_cost) best = GroundPlace{x, y, f};
            break;
        }
    return best;
}

}  // namespace

SpawnGround place_spawn(const WorldGround& ground, double x, double y, double z, double standing_cm,
                        const GroundAgent& agent, double search_cm, bool node_platform) {
    SpawnGround out;
    out.x = x;
    out.y = y;
    out.z = z;
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !std::isfinite(standing_cm)) return out;
    const double feet = z - standing_cm;
    const auto here = ground.floors(x, y);
    if (here.empty()) {
        out.why = SpawnGround::Why::NoData;
        return out;
    }
    const GroundFloor* below = nullptr;   // the last floor at or under the feet
    const GroundFloor* over = nullptr;    // the first one over them
    for (const auto& f : here) {
        if (f.bottom_cm < feet && feet < f.z - kOnFloorCm) out.was_inside = true;
        if (f.z <= feet + kOnFloorCm) below = &f;
        else if (!over) over = &f;
    }
    // A floor of its own under it: room for its body over it, and not a
    // structure's floor inside the ground (`WorldGround::under_landscape`).
    const bool below_ok = below && below->headroom_cm >= agent.height_cm && !ground.under_landscape(*below, x, y);
    // In the open under the landscape (or a rock sunk into it) with nothing
    // under the feet it could stand on: a placement buried in the ground,
    // which comes out of it as feet inside a solid do -- not a cave, whose
    // floor would be under them. The landscape's slab is only 50 cm thick
    // (`GroundOptions::terrain_thickness_cm`), so feet deeper than that are
    // "in the open" to `floors` (review of the integration, 2026-10-04: a
    // wolf slot of RVR_M7_Front_Yard 4.55 m under the ground stood there).
    // So too with nothing at all under the feet and anything over them: what
    // a trace from the sky meets is where retail stands it ("rose",
    // tools/population_placement.py traced_floor; TUR_Seahook_Wilderness
    // spiders 76 m under the landscape, a crater's rock between).
    out.buried = !out.was_inside && !below_ok && over && (over->grounded || !below);
    auto placed = ground.place(x, y, feet, agent, SettleReach{}, search_cm);
    // Its body inside a solid over its feet where it was placed (a rubble
    // heap's underside 50 cm over them), or where `place` found nothing better
    // than a floor with no room for the body over it -- the landscape under a
    // ruin's floor slab 10 cm up: it comes out as from inside a solid.
    if (!out.was_inside && over && over->bottom_cm < feet + agent.height_cm) out.cramped = true;
    if (placed && !roomy(ground, *placed, agent)) {
        out.cramped = true;
        placed.reset();
    }
    const bool must_come_out = out.was_inside || out.buried || out.cramped;
    // Under a floor far up, standing on a floor of its own with room for its
    // body -- a cave's, an overhang's -- the floor over it is not its own.
    // Adrift in a hollow under the landscape, its feet metres over the rock
    // under them (a Western Beaches wolf 3.7 m under the surface, 4.8 m over a
    // cliff's top), it is not standing anywhere: up onto what `place` found.
    if (placed && !must_come_out && !node_platform && placed->floor.z - feet > kKeepDzCm && below &&
        feet - below->z <= kOnItsFloorCm) {
        out.why = SpawnGround::Why::FarUp;
        out.dz_cm = placed->floor.z - feet;
        return out;
    }
    if (!placed && must_come_out) {
        placed = out_of_solid(ground, x, y, feet, out.buried, here, agent, search_cm);
        out.far_out = placed.has_value();
    }
    if (!placed && !node_platform && below_ok && !must_come_out) {
        // In the open over a floor farther down than `SettleReach::down_cm`:
        // the first floor under it, as retail's SnapToGround finds it however
        // far (two Skeletons 74-77 m under their spawner,
        // docs/structure-collision.md "The research behind it").
        SettleReach far_down;
        far_down.down_cm = std::numeric_limits<double>::infinity();
        if (const auto f = ground.settle(x, y, feet, agent, far_down); f && roomy(ground, GroundPlace{x, y, *f}, agent)) {
            placed = GroundPlace{x, y, *f};
            out.far_out = true;
        }
    }
    // Within a node town's box, whatever the answer, a floor far down or up
    // is the main landscape under the town's own, or a floor over it, and none
    // at all is its own landscape: kept, as the import keeps it (`kKeepDzCm`)
    // -- but for feet in a solid or the ground, which always come out.
    if (node_platform && !out.was_inside && !out.buried &&
        (!placed || std::abs(placed->floor.z - feet) > kKeepDzCm)) {
        out.why = !placed ? SpawnGround::Why::NoFloor
                          : placed->floor.z < feet ? SpawnGround::Why::FarDown : SpawnGround::Why::FarUp;
        out.dz_cm = placed ? placed->floor.z - feet : 0.0;
        out.platform = true;
        out.far_out = false;
        return out;
    }
    if (!placed) {
        out.why = SpawnGround::Why::NoFloor;
        return out;
    }
    const double dz = placed->floor.z - feet;
    const double across = std::hypot(placed->x - x, placed->y - y);
    out.x = placed->x;
    out.y = placed->y;
    out.z = placed->floor.z + standing_cm;
    out.known = true;
    out.moved_cm = across;
    out.dz_cm = dz;
    out.why = across < kStillCm && std::abs(dz) < kStillCm ? SpawnGround::Why::OnFloor : SpawnGround::Why::Moved;
    return out;
}

SpawnGround mount_spawn_spot(const WorldGround& ground, double x, double y, double rider_z, double body_radius_cm,
                             double search_cm, bool node_platform) {
    return place_spawn(ground, x, y, rider_z, kPlayerStandingHeightCm, creature_agent(body_radius_cm), search_cm,
                       node_platform);
}

namespace {

// The height feet at `feet` look for their floor at (x, y) from: no lower than
// the landscape's surface there while they stand in the open -- not under the
// landscape at (open_x, open_y), their own place, by more than
// `kUnderLandscapeMaxCm`. In a cave, or off the heights file: `feet`.
double looked_for_from(const WorldGround& ground, double x, double y, double feet, double open_x, double open_y) {
    const auto own = ground.landscape_z(open_x, open_y);
    if (!own || feet < *own - kUnderLandscapeMaxCm) return feet;
    const auto there = ground.landscape_z(x, y);
    return there ? std::max(feet, *there) : feet;
}

// Whether a rider on a floor, by their own moves, stands on one the files do not hold: `place_spawn` at their own
// spot finds them buried in the files, or more than `kKeepDzCm` from the floor it would stand them on. A node town's
// landscape is its own (`platform`): `place_spawn` keeps the point there, and that is the answer.
bool rider_off_files(const WorldGround& ground, double rider_x, double rider_y, double rider_z, double body_radius_cm,
                     double search_cm, bool node_platform) {
    const auto rider = place_spawn(ground, rider_x, rider_y, rider_z, kPlayerStandingHeightCm,
                                   creature_agent(body_radius_cm), search_cm, node_platform);
    return !rider.platform && (rider.buried || rider.dz_cm < -kKeepDzCm || (rider.known && rider.dz_cm > kKeepDzCm));
}

}  // namespace

double slope_lift_cm(const WorldGround& ground, double x, double y, double radius_cm) {
    constexpr double kAcrossCm = 100.0;
    const auto e = ground.landscape_z(x + kAcrossCm, y), w = ground.landscape_z(x - kAcrossCm, y);
    const auto n = ground.landscape_z(x, y + kAcrossCm), s = ground.landscape_z(x, y - kAcrossCm);
    if (!e || !w || !n || !s) return 0.0;
    const double gx = (*e - *w) / (2 * kAcrossCm), gy = (*n - *s) / (2 * kAcrossCm);
    // 1 / cos of the slope, sqrt(1 + tan^2); a cliff's worth (60 deg) at most.
    const double secant = std::min(2.0, std::sqrt(1.0 + gx * gx + gy * gy));
    return radius_cm * (secant - 1.0);
}

SpawnGround mount_summon_spot(const WorldGround& ground, double x, double y, double rider_x, double rider_y,
                              double rider_z, bool rider_grounded, double body_radius_cm, double search_cm,
                              bool node_platform) {
    const bool rider_finite = std::isfinite(rider_z) && std::isfinite(rider_x) && std::isfinite(rider_y);
    // The rider's own floor first: not in the files, the mount stays at the rider's height, no slope lift, no search.
    if (rider_grounded && rider_finite &&
        rider_off_files(ground, rider_x, rider_y, rider_z, body_radius_cm, search_cm, node_platform)) {
        SpawnGround kept;
        kept.x = x;
        kept.y = y;
        kept.z = rider_z;
        kept.why = SpawnGround::Why::RiderOffFiles;
        return kept;
    }
    SpawnGround out;
    if (node_platform || !rider_finite) {
        out = mount_spawn_spot(ground, x, y, rider_z, body_radius_cm, search_cm, node_platform);
    } else {
        const double feet = rider_z - kPlayerStandingHeightCm;
        // Trace continuously along walkable ground/stairs from a grounded rider toward (x, y)
        // (#1914): probing horizontally at constant `rider_z` 620 cm ahead lands in the hollow
        // air pocket underneath rising stairs (e.g. Duunhold SM_Dunz_GrandStairKit_03) and drops
        // the mount onto the lower floor beneath the stairs.
        // - `walked.ok`: reached (x, y) along walkable floors; probe from `walked.feet_z` (still
        //   lifted to the open-sky landscape via `looked_for_from` on exterior slopes).
        // - `Stop::Wall` / `Stop::Cramped` on a structure: place on the last reachable structure
        //   step in front of the wall or railing rather than behind or underneath it.
        // - `Stop::Ledge` (or airborne rider): fall through to the existing `looked_for_from`
        //   probe so summoning from a ledge places the mount on the open ground below.
        bool placed_from_step = false;
        if (rider_grounded) {
            const auto agent = creature_agent(body_radius_cm);
            const auto walked = ground.step(rider_x, rider_y, feet, x, y, agent);
            if (walked.ok) {
                const double from = looked_for_from(ground, x, y, walked.feet_z, rider_x, rider_y);
                out = mount_spawn_spot(ground, x, y, from + kPlayerStandingHeightCm, body_radius_cm, search_cm, false);
                placed_from_step = true;
            } else if ((walked.stop == GroundStep::Stop::Wall || walked.stop == GroundStep::Stop::Cramped) &&
                       walked.floor && !walked.floor->terrain) {
                const double from = looked_for_from(ground, walked.x, walked.y, walked.feet_z, rider_x, rider_y);
                out = mount_spawn_spot(ground, walked.x, walked.y, from + kPlayerStandingHeightCm, body_radius_cm,
                                       search_cm, false);
                placed_from_step = true;
            }
        }
        if (!placed_from_step) {
            const double from = looked_for_from(ground, x, y, feet, rider_x, rider_y);
            // Not known: `place_spawn` keeps the height it was asked at, so the surface's, never the rider's under it.
            out = mount_spawn_spot(ground, x, y, from + kPlayerStandingHeightCm, body_radius_cm, search_cm, false);
        }
    }
    // On a slope the capsule's round bottom meets the hill uphill of its centre, so its centre rides higher than on the
    // level (`slope_lift_cm`). Only on the landscape itself: a structure's floor is its own.
    if (out.known) {
        const auto surface = ground.landscape_z(out.x, out.y);
        if (surface && std::abs(out.z - kPlayerStandingHeightCm - *surface) <= 10.0) {
            const double lift = slope_lift_cm(ground, out.x, out.y, kMountBodyRadiusCm);
            out.z += lift;
            out.dz_cm += lift;
        }
    }
    return out;
}

double mount_run_off_z(const WorldGround& ground, double from_x, double from_y, double x, double y, double z,
                       double body_radius_cm) {
    if (!std::isfinite(z)) return z;
    const auto agent = creature_agent(body_radius_cm);
    const double feet = z - kPlayerStandingHeightCm;
    const auto was = ground.settle(from_x, from_y, looked_for_from(ground, from_x, from_y, feet, from_x, from_y), agent);
    if (!was) return z;
    const auto now = ground.settle(x, y, looked_for_from(ground, x, y, feet, from_x, from_y), agent);
    if (!now) return z;
    return z + (now->z - was->z);
}

bool open_step(const WorldGround& ground, const double from[3], const double to[3], const GroundAgent& agent) {
    if (!std::isfinite(to[0]) || !std::isfinite(to[1]) || !std::isfinite(to[2])) return false;
    if (ground.blocked(from, to, agent)) return false;
    for (const auto& f : ground.floors(to[0], to[1]))
        if (f.bottom_cm < to[2] && to[2] < f.z - kOnFloorCm) return false;
    return true;
}

CreatureStep step_creature(const WorldGround& ground, double x, double y, double feet_z, double to_x, double to_y,
                           const GroundAgent& agent, bool slide, bool place_first, const GroundFloor* standing_on) {
    CreatureStep out;
    out.x = x;
    out.y = y;
    out.feet_z = feet_z;
    double sx = x, sy = y, sz = feet_z;
    const auto here = standing_on ? std::optional<GroundFloor>(*standing_on) : ground.climb(x, y, feet_z, agent);
    if (here) {
        sz = here->z;
        out.floor = here;
    } else {
        // On no floor it can stand on within a step: on the nearest one
        // first, as `WorldGround::step` would put it, and the step from there.
        if (!place_first) return out;
        const auto placed = ground.place(x, y, feet_z, agent);
        if (!placed) return out;
        sx = placed->x;
        sy = placed->y;
        sz = placed->floor.z;
        out.placed = true;
    }
    out.known = true;
    out.x = sx;
    out.y = sy;
    out.feet_z = sz;
    const double dx = to_x - x, dy = to_y - y;
    const double len = std::hypot(dx, dy);
    if (!(len > 1e-6)) return out;
    // Standing on `here`, the step does not climb onto it again (`WorldGround::step`); from it, `climb` at its own height
    // finds the same floor (the nearest, the first of equals), so the step goes on as it did when it asked.
    const auto straight = ground.step(sx, sy, sz, to_x, to_y, agent, kGroundProbeCm, here ? &*here : nullptr);
    out.x = straight.x;
    out.y = straight.y;
    out.feet_z = straight.feet_z;
    out.floor = straight.floor;
    if (straight.ok) return out;
    out.obstructed = true;
    out.stop = straight.stop;
    out.mesh = straight.mesh;
    const double ux = dx / len, uy = dy / len;
    const auto along = [&](double px, double py) { return (px - x) * ux + (py - y) * uy; };
    double best = along(out.x, out.y);
    const double remaining = std::max(0.0, len - best);
    if (slide && remaining > 1.0) {
        bool slid_all_the_way = false;
        for (size_t i = 0; i < std::size(kSlideTurnsDeg); ++i) {
            // The wider turns only when neither narrow one got all the way.
            if (i == 2 && slid_all_the_way) break;
            const double a = kSlideTurnsDeg[i] * kPi / 180.0;
            const double vx = ux * std::cos(a) - uy * std::sin(a), vy = ux * std::sin(a) + uy * std::cos(a);
            const auto slide = ground.step(straight.x, straight.y, straight.feet_z, straight.x + vx * remaining,
                                           straight.y + vy * remaining, agent, kGroundProbeCm,
                                           straight.floor ? &*straight.floor : nullptr);
            const double got = along(slide.x, slide.y);
            if (got > best + 0.5) {
                best = got;
                out.x = slide.x;
                out.y = slide.y;
                out.feet_z = slide.feet_z;
                out.floor = slide.floor;
                out.slid = true;
                slid_all_the_way = slide.ok;
            }
        }
    }
    out.stuck = std::hypot(out.x - x, out.y - y) < 1.0;
    return out;
}

std::string ground_stop_words(GroundStep::Stop stop, uint32_t mesh, const StructureCollision& structures) {
    using Stop = GroundStep::Stop;
    switch (stop) {
    case Stop::Wall:
        return mesh ? "a wall (" + structures.mesh_name(mesh) + ")" : std::string("a wall");
    case Stop::Ledge: return "a ledge (no floor a step down)";
    case Stop::Cramped: return "ground too steep or too low";
    case Stop::None: break;
    }
    return "the ground";
}

bool GroundProgress::note(double dt_s, double asked_cm_now, double x, double y, bool obstructed_now) {
    if (!started) {
        // The first step's own start is where the walk began; close enough
        // to take its end, a step's length off, as the window's start.
        started = true;
        start_x = x;
        start_y = y;
    }
    if (std::isfinite(dt_s) && dt_s > 0) elapsed_s += dt_s;
    if (std::isfinite(asked_cm_now) && asked_cm_now > 0) asked_cm += asked_cm_now;
    obstructed = obstructed || obstructed_now;
    if (elapsed_s >= kWindowS) {
        const double got = std::hypot(x - start_x, y - start_y);
        stalled = obstructed && asked_cm > 1.0 && got < kShareOfAsked * asked_cm;
        elapsed_s = 0;
        asked_cm = 0;
        start_x = x;
        start_y = y;
        obstructed = false;
    }
    return stalled;
}

}  // namespace aoc::world
