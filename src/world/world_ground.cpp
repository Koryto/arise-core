// Holds the bodies for world_ground.h; its file comment explains the thing.
#include "world/world_ground.h"

#include <algorithm>
#include <cmath>

namespace aoc::world {

namespace {

constexpr double kInf = std::numeric_limits<double>::infinity();
constexpr double kPi = 3.14159265358979323846;
// Solids closer than this are one: two floor slabs laid edge to edge, a rock
// sunk into the landscape's slab.
constexpr double kTouchCm = 0.5;
constexpr double kOnFloorCm = WorldGround::kOnFloorCm;

struct Span {
    double bottom, top;
    float normal_z;
    bool terrain, grounded;
    uint32_t mesh, flags;
};

// How `settle` came to its floor.
enum class Came { None, Fell, Pushed, Rose };

struct Settled {
    const GroundFloor* floor = nullptr;
    Came came = Came::None;
};

// The settle rule over one line's floors (world_ground.h, `settle`).
Settled settle_on(const std::vector<GroundFloor>& all, double feet, const SettleReach& reach) {
    for (const auto& f : all)
        if (f.bottom_cm < feet && feet < f.z - kOnFloorCm) {
            // Inside a solid: out of its top.
            if (f.z - feet <= reach.rise_cm) return {&f, Came::Pushed};
            return {};
        }
    const GroundFloor* below = nullptr;
    const GroundFloor* ceiling = nullptr;
    for (const auto& f : all) {
        if (f.z <= feet + kOnFloorCm) below = &f;
        else if (!ceiling) ceiling = &f;
    }
    // In the open under the landscape with nothing between: buried, up to
    // its surface -- or, with nothing under the feet at all, up onto the
    // first floor over them. Standing over a secondary cave landscape
    // (`below->terrain && !below->grounded`) is a real cave floor, not buried.
    const bool on_secondary_cave = below && below->terrain && !below->grounded;
    if (ceiling && ((ceiling->grounded && !on_secondary_cave) || !below) && ceiling->z - feet <= reach.rise_cm)
        return {ceiling, Came::Rose};
    if (below && feet - below->z <= reach.down_cm) return {below, Came::Fell};
    return {};
}

}  // namespace

WorldGround::WorldGround(const TerrainHeights* terrain, const StructureCollision* structures, GroundOptions options)
    : terrain_(terrain), structures_(structures), options_(options) {}

std::vector<GroundFloor> WorldGround::floors(double x, double y) const {
    std::vector<Span> spans;
    if (structures_ && !structures_->empty())
        for (const auto& s : structures_->column(x, y, options_.filter))
            spans.push_back({s.bottom, s.top, s.top_normal_z, false, false, s.mesh, s.flags});
    // Pocket dungeons and caves built inside giant hollow mountain/cliff shells (e.g. Lost Abyss
    // inside 239 m SM_Desert_Rock_Cliff_06, Briarhome Cave inside 162 m SM_Mountain_01): a complex
    // triangle shell is hollow air inside in UE physics/Recast, but StructureCollision::column sees
    // one giant solid from its lowest down-face to its highest up-face. When a mountain-scale (>= 120 m)
    // structure solid strictly encloses another walkable structure floor (>= 50 cm above its bottom and
    // >= 200 cm below its top), keep the outer shell's top as a roof slab so interior dungeon rooms stay
    // open while overworld rocks, arches (<= 110 m), and craters stay solid.
    const size_t n_struct = spans.size();
    for (size_t i = 0; i < n_struct; ++i) {
        auto& outer = spans[i];
        if (!std::isfinite(outer.bottom) || !std::isfinite(outer.top) || outer.top - outer.bottom < 12000.0) continue;
        bool encloses_room = false;
        for (size_t j = 0; j < n_struct; ++j) {
            if (i == j) continue;
            const auto& inner = spans[j];
            if (std::isfinite(inner.bottom) && std::isfinite(inner.top) && inner.normal_z >= 0.615f &&
                inner.bottom >= outer.bottom + 50.0 && inner.top <= outer.top - 200.0) {
                encloses_room = true;
                break;
            }
        }
        if (!encloses_room && secondary_landscapes_ && !secondary_landscapes_->empty()) {
            for (const auto& sec : secondary_landscapes_->samples(x, y)) {
                if (sec.normal_z >= 0.615f && sec.z >= outer.bottom + 50.0 && sec.z <= outer.top - 200.0) {
                    encloses_room = true;
                    break;
                }
            }
        }
        if (encloses_room) outer.bottom = std::max(outer.bottom, outer.top - options_.terrain_thickness_cm);
    }
    if (secondary_landscapes_ && !secondary_landscapes_->empty())
        for (const auto& s : secondary_landscapes_->samples(x, y))
            spans.push_back({s.z - options_.terrain_thickness_cm, s.z, s.normal_z, true, false, 0, 0});
    if (const auto g = landscape_z(x, y)) {
        {
            // The landscape's slope from its heights a metre either way.
            float normal_z = 1.0f;
            const auto east = landscape_z(x + 50, y), west = landscape_z(x - 50, y);
            const auto north = landscape_z(x, y + 50), south = landscape_z(x, y - 50);
            if (east && west && north && south) {
                const double gx = (*east - *west) / 100.0, gy = (*north - *south) / 100.0;
                normal_z = static_cast<float>(1.0 / std::sqrt(1.0 + gx * gx + gy * gy));
            }
            spans.push_back({*g - options_.terrain_thickness_cm, *g, normal_z, true, true, 0, 0});
        }
    }
    std::sort(spans.begin(), spans.end(), [](const Span& a, const Span& b) { return a.bottom < b.bottom; });
    std::vector<Span> merged;
    for (const auto& s : spans) {
        if (!merged.empty() && s.bottom <= merged.back().top + kTouchCm) {
            auto& m = merged.back();
            m.grounded = m.grounded || s.grounded;
            if (s.top > m.top) {
                m.top = s.top;
                m.normal_z = s.normal_z;
                m.terrain = s.terrain;
                m.mesh = s.mesh;
                m.flags = s.flags;
            }
            continue;
        }
        merged.push_back(s);
    }
    std::vector<GroundFloor> out;
    for (size_t i = 0; i < merged.size(); ++i) {
        if (!std::isfinite(merged[i].top)) continue;
        GroundFloor f;
        f.z = merged[i].top;
        f.bottom_cm = merged[i].bottom;
        f.headroom_cm = i + 1 < merged.size() ? merged[i + 1].bottom - merged[i].top : kInf;
        f.normal_z = merged[i].normal_z;
        f.terrain = merged[i].terrain;
        f.grounded = merged[i].grounded;
        f.mesh = merged[i].mesh;
        f.flags = merged[i].flags;
        out.push_back(f);
    }
    return out;
}

void WorldGround::use_town_ground(TownGround town) {
    if (!town) {
        town_surface_ = nullptr;
        return;
    }
    town_surface_ = [fn = std::move(town)](double x, double y) -> std::optional<TownGroundPoint> {
        if (const auto z = fn(x, y)) return TownGroundPoint{*z, false};
        return std::nullopt;
    };
}

std::optional<double> WorldGround::landscape_z(double x, double y) const {
    std::optional<double> main;
    if (terrain_ && !terrain_->empty() && !(holes_ && holes_->hole(x, y))) main = terrain_->ground(x, y);
    if (!town_surface_) return main;
    // Inside a carved town bowl (`replaces_main`, #930) the town's level replaces the main landscape's cut-out hill;
    // on the outer skirt, the higher of the two where the town's edge dips under the main landscape.
    const auto town = town_surface_(x, y);
    if (!town) return main;
    if (town->replaces_main || !main) return town->z;
    return std::max(*main, town->z);
}

bool WorldGround::under_landscape(const GroundFloor& floor, double x, double y) const {
    if (floor.terrain) return false;
    const auto g = landscape_z(x, y);
    return g && floor.z < *g - kUnderLandscapeMinCm && floor.z >= *g - kUnderLandscapeMaxCm;
}

bool WorldGround::standable(const GroundFloor& floor, const GroundAgent& agent) {
    const double min_normal_z = std::cos(agent.max_slope_deg * kPi / 180.0);
    return floor.normal_z >= min_normal_z && floor.headroom_cm >= agent.height_cm;
}

std::optional<GroundFloor> WorldGround::settle(double x, double y, double feet_z, const GroundAgent& agent,
                                               const SettleReach& reach) const {
    if (!std::isfinite(feet_z)) return std::nullopt;
    const auto all = floors(x, y);
    const auto s = settle_on(all, feet_z, reach);
    if (!s.floor || (reach.strict && !standable(*s.floor, agent))) return std::nullopt;
    return *s.floor;
}

std::optional<GroundPlace> WorldGround::place(double x, double y, double feet_z, const GroundAgent& agent,
                                             const SettleReach& reach, double search_cm) const {
    if (!std::isfinite(feet_z)) return std::nullopt;
    std::optional<GroundPlace> best;
    double best_cost = kInf;
    {
        const auto all = floors(x, y);
        const auto s = settle_on(all, feet_z, reach);
        if (s.floor && standable(*s.floor, agent) && !under_landscape(*s.floor, x, y)) {
            // On a floor, or fallen onto one: where gravity puts it.
            if (s.came == Came::Fell) return GroundPlace{x, y, *s.floor};
            best = GroundPlace{x, y, *s.floor};
            best_cost = std::abs(s.floor->z - feet_z);
        }
    }
    // Pushed out of a solid, or nothing to stand on where it is: anything
    // nearer to the side.
    SettleReach strict = reach;
    strict.strict = true;
    // Rings 25 cm apart out to 2 m, then an eighth of their radius apart:
    // a search of 2 m is some 230 columns, of 10 m some 930.
    for (double r = 25.0, gap = 25.0; r <= search_cm + 1e-6 && r < best_cost; gap = std::max(25.0, r / 8), r += gap) {
        const int around = std::max(8, static_cast<int>(std::ceil(2 * kPi * r / gap)));
        for (int k = 0; k < around; ++k) {
            const double a = 2 * kPi * k / around;
            const double px = x + r * std::cos(a), py = y + r * std::sin(a);
            const auto f = settle(px, py, feet_z, agent, strict);
            if (f && r + std::abs(f->z - feet_z) < best_cost && !under_landscape(*f, px, py)) {
                best = GroundPlace{px, py, *f};
                best_cost = r + std::abs(f->z - feet_z);
            }
        }
    }
    if (best) return best;
    if (const auto f = settle(x, y, feet_z, agent, reach); f && !under_landscape(*f, x, y)) return GroundPlace{x, y, *f};
    return std::nullopt;
}

bool WorldGround::lip(const GroundFloor& floor, double x, double y, const GroundAgent& agent) const {
    // Only a structure's floor refused for its slope alone, with room above. Its only caller asks after `standable` said no, so a
    // floor with room above that is not terrain is too steep here; the slope is not asked again.
    if (floor.terrain || floor.headroom_cm < agent.height_cm) return false;
    // Whether the agent stands on a floor at (px, py) within a step of this one.
    const auto beside = [&](double px, double py) {
        for (const auto& g : floors(px, py))
            if (std::abs(g.z - floor.z) <= agent.step_cm && standable(g, agent)) return true;
        return false;
    };
    // Four pairs of opposite directions of the eight, a radius out.
    for (int k = 0; k < 4; ++k) {
        const double a = kPi * k / 4.0;
        const double ox = agent.radius_cm * std::cos(a), oy = agent.radius_cm * std::sin(a);
        if (beside(x + ox, y + oy) && beside(x - ox, y - oy)) return true;
    }
    return false;
}

std::optional<GroundFloor> WorldGround::climb(double x, double y, double feet_z, const GroundAgent& agent) const {
    std::optional<GroundFloor> best;
    for (const auto& f : floors(x, y))
        if (std::abs(f.z - feet_z) <= agent.step_cm && (!best || std::abs(f.z - feet_z) < std::abs(best->z - feet_z)) &&
            (standable(f, agent) || lip(f, x, y, agent)))
            best = f;
    return best;
}

std::optional<StructureCollision::Hit> WorldGround::obstacle(const double from[3], const double to[3],
                                                             const GroundAgent& agent) const {
    if (!structures_ || structures_->empty()) return std::nullopt;
    const double dx = to[0] - from[0], dy = to[1] - from[1];
    const double len = std::hypot(dx, dy);
    // Sideways and onwards by a radius, along the ground.
    const double ux = len > 1e-6 ? dx / len : 0.0, uy = len > 1e-6 ? dy / len : 0.0;
    const double side[2] = {-uy * agent.radius_cm, ux * agent.radius_cm};
    const double on[2] = {ux * agent.radius_cm, uy * agent.radius_cm};
    // Cast the low ray (and flank rays) just above walkable step height (capped just under head height) so
    // valid 73-100 cm stair/ledge risers (#573, #1191) pass while unsteppable (>step_cm) walls and flank rocks
    // still block.
    const double low = std::min(agent.step_cm + 1.0, std::max(0.0, agent.height_cm - 2.0));
    const double head = std::max(low, agent.height_cm - 1.0);
    const double mid = (low + head) / 2.0;
    struct Ray { double h, offset; };
    const Ray rays[] = {{low, 0}, {mid, 0}, {head, 0}, {low, -1}, {low, 1}};
    // One box round all five first: in the open, where most steps are, nothing stands in it and no ray is cast
    // (five segment queries a probe were the larger part of the movement pass live, 2026-11-04). A centimetre of
    // margin keeps a ray grazing a placement's bounds inside the box.
    double lo[3] = {from[0], from[1], from[2]}, hi[3] = {from[0], from[1], from[2]};
    for (const auto& r : rays)
        for (const double* p : {from, to}) {
            const bool end = p == to;
            const double q[3] = {p[0] + side[0] * r.offset + (end ? on[0] : 0.0),
                                 p[1] + side[1] * r.offset + (end ? on[1] : 0.0), p[2] + r.h};
            for (int i = 0; i < 3; ++i) {
                lo[i] = std::min(lo[i], q[i] - 1.0);
                hi[i] = std::max(hi[i], q[i] + 1.0);
            }
        }
    if (!structures_->touches(lo, hi, options_.filter)) return std::nullopt;
    for (const auto& r : rays) {
        const double a[3] = {from[0] + side[0] * r.offset, from[1] + side[1] * r.offset, from[2] + r.h};
        const double b[3] = {to[0] + side[0] * r.offset + on[0], to[1] + side[1] * r.offset + on[1], to[2] + r.h};
        if (auto hit = structures_->segment(a, b, options_.filter)) return hit;
    }
    return std::nullopt;
}

bool WorldGround::blocked(const double from[3], const double to[3], const GroundAgent& agent) const {
    return obstacle(from, to, agent).has_value();
}

GroundStep WorldGround::step(double x, double y, double feet_z, double to_x, double to_y, const GroundAgent& agent,
                             double probe_cm, const GroundFloor* standing_on) const {
    GroundStep out;
    out.x = x;
    out.y = y;
    out.feet_z = feet_z;
    // Standing somewhere first: on the floor at the feet, or put on one.
    // Left on a landscape face steeper than it stands on (`place`'s last
    // resort, out of reach of any floor it stands on): it may only go down
    // the face, each probe no higher than the last, until it stands again --
    // never stuck there, never up it. Each case answers `on_face` without a
    // second `climb` at the same point (one `floors` column each, the
    // movement pass's largest cost live, 2026-11-01): standing on a floor,
    // `climb` from that floor's own height finds it again; with neither a
    // floor nor a place, it would ask exactly what failed.
    bool on_face = true;
    const auto here = standing_on ? std::optional<GroundFloor>(*standing_on) : climb(x, y, feet_z, agent);
    if (here) {
        out.feet_z = here->z;
        out.floor = here;
        on_face = false;
    } else if (const auto placed = place(x, y, feet_z, agent)) {
        out.x = placed->x;
        out.y = placed->y;
        out.feet_z = placed->floor.z;
        out.floor = climb(out.x, out.y, out.feet_z, agent);
        on_face = !out.floor;
    }
    const auto down_face = [&](double px, double py, double feet) -> std::optional<GroundFloor> {
        std::optional<GroundFloor> best;
        for (const auto& g : floors(px, py))
            if (g.terrain && g.z <= feet && feet - g.z <= agent.step_cm && g.headroom_cm >= agent.height_cm &&
                (!best || g.z > best->z))
                best = g;
        return best;
    };
    const double x0 = out.x, y0 = out.y;
    const double dx = to_x - x0, dy = to_y - y0;
    const double len = std::hypot(dx, dy);
    if (!(len > 1e-6)) {
        out.ok = true;
        out.fraction = 1;
        return out;
    }
    const int probes = std::max(1, static_cast<int>(std::ceil(len / std::max(probe_cm, 1.0))));
    const double step_len = len / probes;
    auto advance = [&](double px, double py, double f) -> bool {
        auto floor = climb(px, py, out.feet_z, agent);
        const bool climbed = floor.has_value();
        if (floor) on_face = false;
        else if (on_face) floor = down_face(px, py, out.feet_z);
        // The body on its way there first: a wall, a rock's side.
        const double from[3] = {out.x, out.y, out.feet_z}, to[3] = {px, py, floor ? floor->z : out.feet_z};
        if (const auto hit = obstacle(from, to, agent)) {
            out.stop = GroundStep::Stop::Wall;
            out.mesh = hit->mesh;
            return false;
        }
        if (!floor) {
            // Why not: a floor within a step but too steep or too low, a
            // solid where the body would be, or no floor within a step.
            out.stop = GroundStep::Stop::Ledge;
            const auto all = floors(px, py);
            for (const auto& g : all)
                if (std::abs(g.z - out.feet_z) <= agent.step_cm) {
                    out.stop = GroundStep::Stop::Cramped;
                    break;
                }
            if (out.stop == GroundStep::Stop::Ledge)
                for (const auto& g : all)
                    if (g.bottom_cm < out.feet_z + agent.height_cm && g.z > out.feet_z + agent.step_cm) {
                        out.stop = GroundStep::Stop::Wall;
                        out.mesh = g.mesh;
                        break;
                    }
            return false;
        }
        out.x = px;
        out.y = py;
        out.feet_z = floor->z;
        out.floor = climbed ? floor : std::nullopt;
        out.fraction = f;
        return true;
    };
    for (int i = 1; i <= probes; ++i) {
        const double f = static_cast<double>(i) / probes;
        const double px = x0 + dx * f, py = y0 + dy * f;
        if (advance(px, py, f)) continue;
        // One midpoint refinement when a coarse (>25 cm) probe misses climb on a steep stair/ledge transition
        // whose actual rise is within step_cm (e.g. Lionhold Lumbermill_Stairs +83.8 cm edge vs +111.2 cm
        // across 50 cm, #573). Never bypasses an obstacle Wall hit.
        if (out.stop != GroundStep::Stop::Wall && step_len > 25.0) {
            const double prev_f = static_cast<double>(i - 1) / probes;
            const double mid_f = 0.5 * (prev_f + f);
            const double mx = x0 + dx * mid_f, my = y0 + dy * mid_f;
            const GroundStep saved = out;
            const bool saved_on_face = on_face;
            if (advance(mx, my, mid_f) && advance(px, py, f)) continue;
            // Keep the midpoint advance if the first half succeeded and stopped on the second half;
            // otherwise restore the original stop reason from the full probe.
            if (out.fraction <= saved.fraction) {
                out = saved;
                on_face = saved_on_face;
            }
        }
        return out;
    }
    out.ok = true;
    out.stop = GroundStep::Stop::None;
    return out;
}

}  // namespace aoc::world
