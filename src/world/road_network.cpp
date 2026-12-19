#include "world/road_network.h"

#include "abilities/effect_record_catalog.h"
#include "world/structure_collision.h"

#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <fstream>
#include <limits>
#include <numbers>
#include <stdexcept>

#include <nlohmann/json.hpp>

namespace aoc::world {
namespace {

using Vec = std::array<double, 3>;
using json = nlohmann::json;

// The index's cell: 100 m. A query looks at the one cell its point is in; every segment is filed in every cell its
// box, grown by the widest road's half-width and the margin, touches.
constexpr double kCellCm = 10000.0;
// About a sample a metre along a spline: retail's crossings fit to under 5 cm at 32 a segment (docs/mounts.md "Roads").
constexpr double kSampleCm = 100.0;
constexpr int kMaxSamples = 512;

// The bridge joins (`join_bridges`, docs/mounts.md "Bridges"): this server's own numbers, fitted to the gaps
// collision_probe showed decked on 2026-12-06 (17-135 m; the gaps over open ground had a floor at 3 of 27 points at most).
constexpr double kLooseEndCm = 300.0;     // no other road or spoke this near: the road ends here
constexpr double kBridgeMaxCm = 15000.0;  // the longest gap joined
constexpr double kBridgeRiseCm = 300.0;   // the two ends' heights at most this far apart
constexpr double kFacingCos = 0.9;        // each road runs on towards the other within 26 degrees
constexpr double kDeckStepCm = 400.0;     // the deck is asked for at least every 4 m
constexpr double kDeckBelowCm = 200.0, kDeckAboveCm = 400.0;  // about the straight line between the ends
constexpr size_t kHeadingSamples = 5;     // the road's last ~5 m give its heading at an end

uint64_t hex_id(const json& value) {
    if (!value.is_string()) return 0;
    const auto text = value.get<std::string>();
    return text.empty() ? 0 : std::stoull(text, nullptr, 16);
}

Vec vec(const json& value, double fallback = 0.0) {
    if (!value.is_array() || value.size() != 3) return {fallback, fallback, fallback};
    return {value[0].get<double>(), value[1].get<double>(), value[2].get<double>()};
}

Vec add(const Vec& a, const Vec& b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
Vec scale(const Vec& a, double s) { return {a[0] * s, a[1] * s, a[2] * s}; }
double length(const Vec& a) { return std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]); }

// FMath::CubicInterp.
Vec cubic(const Vec& p0, const Vec& t0, const Vec& p1, const Vec& t1, double a) {
    const double a2 = a * a, a3 = a2 * a;
    const double h00 = 2 * a3 - 3 * a2 + 1, h10 = a3 - 2 * a2 + a, h11 = a3 - a2, h01 = -2 * a3 + 3 * a2;
    return {h00 * p0[0] + h10 * t0[0] + h11 * t1[0] + h01 * p1[0],
            h00 * p0[1] + h10 * t0[1] + h11 * t1[1] + h01 * p1[1],
            h00 * p0[2] + h10 * t0[2] + h11 * t1[2] + h01 * p1[2]};
}

// A component's FTransform: the rotation (FRotator, degrees) as UE's FRotationMatrix, rows the X, Y and Z axes.
struct Placement {
    Vec location{0, 0, 0}, size{1, 1, 1};
    std::array<Vec, 3> axes{Vec{1, 0, 0}, Vec{0, 1, 0}, Vec{0, 0, 1}};

    Placement(const Vec& at, const Vec& rotator, const Vec& scale3) : location(at), size(scale3) {
        const double rad = std::numbers::pi / 180.0;
        const double sp = std::sin(rotator[0] * rad), cp = std::cos(rotator[0] * rad);
        const double sy = std::sin(rotator[1] * rad), cy = std::cos(rotator[1] * rad);
        const double sr = std::sin(rotator[2] * rad), cr = std::cos(rotator[2] * rad);
        axes = {Vec{cp * cy, cp * sy, sp},
                Vec{sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, -sr * cp},
                Vec{-(cr * sp * cy + sr * sy), cy * sr - cr * sp * sy, cr * cp}};
    }
    Vec operator()(const Vec& p) const {
        const double x = p[0] * size[0], y = p[1] * size[1], z = p[2] * size[2];
        return {location[0] + x * axes[0][0] + y * axes[1][0] + z * axes[2][0],
                location[1] + x * axes[0][1] + y * axes[1][1] + z * axes[2][1],
                location[2] + x * axes[0][2] + y * axes[1][2] + z * axes[2][2]};
    }
};

// A road's spline as FInterpCurve<FVector>::Eval evaluates it between two points: CIM_Constant holds the first,
// CIM_Linear lerps, every curve mode is CubicInterp on the first's LeaveTangent and the second's ArriveTangent, both
// times the InVal step. Sampled about every `kSampleCm`, the end included, then placed by the component.
std::vector<Vec> sample_spline(const json& points, const Placement& place) {
    std::vector<Vec> out;
    if (!points.is_array() || points.empty()) return out;
    struct Point {
        double in;
        Vec at, arrive, leave;
        std::string mode;
    };
    std::vector<Point> list;
    for (const auto& p : points) {
        if (!p.is_array() || p.size() != 11) throw std::runtime_error("a spline point is not [in, out xyz, arrive xyz, leave xyz, mode]");
        list.push_back({p[0].get<double>(), {p[1].get<double>(), p[2].get<double>(), p[3].get<double>()},
                        {p[4].get<double>(), p[5].get<double>(), p[6].get<double>()},
                        {p[7].get<double>(), p[8].get<double>(), p[9].get<double>()}, p[10].get<std::string>()});
    }
    const double grow = std::max({std::abs(place.size[0]), std::abs(place.size[1]), std::abs(place.size[2]), 1e-9});
    for (size_t i = 0; i + 1 < list.size(); ++i) {
        const auto& a = list[i];
        const auto& b = list[i + 1];
        const double step = b.in - a.in;
        const Vec t0 = scale(a.leave, step), t1 = scale(b.arrive, step);
        const double span = std::max(length(add(b.at, scale(a.at, -1.0))), 0.5 * (length(t0) + length(t1))) * grow;
        const int n = std::clamp(static_cast<int>(std::ceil(span / kSampleCm)), 1, kMaxSamples);
        for (int k = 0; k < n; ++k) {
            const double alpha = static_cast<double>(k) / n;
            Vec p;
            if (!(step > 0) || a.mode == "Constant") p = a.at;
            else if (a.mode == "Linear") p = add(a.at, scale(add(b.at, scale(a.at, -1.0)), alpha));
            else p = cubic(a.at, t0, b.at, t1, alpha);
            out.push_back(place(p));
        }
    }
    out.push_back(place(list.back().at));
    return out;
}

uint8_t classification_bits(const json& names) {
    uint8_t bits = 0;
    for (const auto& name : names) {
        const auto text = name.get<std::string>();
        if (text == "Character") bits |= 1u << static_cast<int>(RoadClassification::Character);
        else if (text == "Mount") bits |= 1u << static_cast<int>(RoadClassification::Mount);
        else if (text == "NPC") bits |= 1u << static_cast<int>(RoadClassification::Npc);
        else if (text == "SiegeVehicle") bits |= 1u << static_cast<int>(RoadClassification::SiegeVehicle);
        else if (text == "Caravan") bits |= 1u << static_cast<int>(RoadClassification::Caravan);
    }
    return bits;
}

json read_json(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error(path.string() + " could not be opened");
    return json::parse(input);
}

// The layout prop's quaternion from its stored x, y, z (NodeLayoutCatalog keeps three; w >= 0, a unit quaternion), as
// PlotPopulationCatalog composes node o prop.
struct Quat {
    double x = 0, y = 0, z = 0, w = 1;
};
Vec rotate(const Quat& q, const Vec& v) {
    const double tx = 2 * (q.y * v[2] - q.z * v[1]);
    const double ty = 2 * (q.z * v[0] - q.x * v[2]);
    const double tz = 2 * (q.x * v[1] - q.y * v[0]);
    return {v[0] + q.w * tx + (q.y * tz - q.z * ty), v[1] + q.w * ty + (q.z * tx - q.x * tz),
            v[2] + q.w * tz + (q.x * ty - q.y * tx)};
}

}  // namespace

// ---- the settings --------------------------------------------------------------------------------------------------

RoadSettings RoadSettings::from_json(const nlohmann::json& d, std::vector<std::string>* warnings) {
    RoadSettings s;
    const auto warn = [&](const std::string& key, const char* kind) {
        if (warnings) warnings->push_back(key + " is not " + kind + "; its default stays");
    };
    if (!d.is_object()) {
        if (warnings) warnings->push_back("the file is not a JSON object; every default stays");
        return s;
    }
    if (const auto it = d.find("enabled"); it != d.end()) {
        if (it->is_boolean()) s.enabled = it->get<bool>();
        else warn("enabled", "true or false");
    }
    const auto number = [&](const char* key, double& into, double low, double high) {
        const auto it = d.find(key);
        if (it == d.end()) return;
        if (it->is_number() && it->get<double>() >= low && it->get<double>() <= high) into = it->get<double>();
        else warn(key, "a number of cm from 0 to 100000");
    };
    number("margin_cm", s.margin_cm, 0.0, 100000.0);
    number("below_cm", s.below_cm, 0.0, 100000.0);
    number("above_cm", s.above_cm, 0.0, 100000.0);
    if (const auto it = d.find("join_bridges"); it != d.end()) {
        if (it->is_boolean()) s.join_bridges = it->get<bool>();
        else warn("join_bridges", "true or false");
    }
    return s;
}

RoadSettings RoadSettings::load(const std::filesystem::path& path, std::vector<std::string>* warnings, bool* missing) {
    std::ifstream input(path);
    if (missing) *missing = !input;
    if (!input) return {};
    return from_json(json::parse(input), warnings);
}

// ---- the records ---------------------------------------------------------------------------------------------------

const RoadBuff* RoadAppearance::buff_for(RoadClassification who) const {
    for (const auto& buff : buffs)
        if (buff.for_class(who)) return &buff;
    return nullptr;
}

uint64_t RoadPreset::appearance_at(uint8_t level) const {
    if (appearances.empty()) return 0;
    return appearances[std::min<size_t>(level, appearances.size() - 1)];
}

// ---- the index -----------------------------------------------------------------------------------------------------

struct RoadNetwork::Index {
    struct Entry {
        uint32_t shape = 0, segment = 0;
    };
    std::vector<RoadShape> shapes;
    std::unordered_map<uint64_t, std::vector<Entry>> cells;
    double min_x = std::numeric_limits<double>::max(), min_y = std::numeric_limits<double>::max();
    double max_x = std::numeric_limits<double>::lowest(), max_y = std::numeric_limits<double>::lowest();

    static int64_t cell_of(double v) { return static_cast<int64_t>(std::floor(v / kCellCm)); }
    static uint64_t key(int64_t ix, int64_t iy) {
        return (static_cast<uint64_t>(static_cast<uint32_t>(ix)) << 32) | static_cast<uint32_t>(iy);
    }

    void build(double pad) {
        cells.clear();
        for (uint32_t s = 0; s < shapes.size(); ++s) {
            const auto& points = shapes[s].points;
            for (uint32_t i = 0; i + 1 < points.size(); ++i) {
                const auto& a = points[i];
                const auto& b = points[i + 1];
                const double x0 = std::min(a[0], b[0]) - pad, x1 = std::max(a[0], b[0]) + pad;
                const double y0 = std::min(a[1], b[1]) - pad, y1 = std::max(a[1], b[1]) + pad;
                min_x = std::min(min_x, x0), max_x = std::max(max_x, x1);
                min_y = std::min(min_y, y0), max_y = std::max(max_y, y1);
                for (int64_t ix = cell_of(x0); ix <= cell_of(x1); ++ix)
                    for (int64_t iy = cell_of(y0); iy <= cell_of(y1); ++iy) cells[key(ix, iy)].push_back({s, i});
            }
        }
    }
};

struct RoadNetwork::Platform {
    std::string level;
    Index index;
};

RoadNetwork::RoadNetwork() = default;
RoadNetwork::RoadNetwork(RoadNetwork&&) noexcept = default;
RoadNetwork& RoadNetwork::operator=(RoadNetwork&&) noexcept = default;
RoadNetwork::~RoadNetwork() = default;

std::map<int64_t, int64_t> RoadNetwork::zoi_nodes(const std::filesystem::path& zois) {
    std::map<int64_t, int64_t> out;
    const auto document = read_json(zois);
    for (const auto& record : document.at("records")) {
        const auto zoi = static_cast<int64_t>(hex_id(record.value("guid", json())));
        const auto node_ref = record.find("city_node_id");
        if (!zoi || node_ref == record.end() || !node_ref->is_object()) continue;
        const auto node = static_cast<int64_t>(hex_id(node_ref->value("guid", json())));
        if (node) out[zoi] = node;
    }
    return out;
}

RoadNetwork RoadNetwork::load(const std::filesystem::path& roads_path, const std::filesystem::path& presets_path,
                              const std::map<int64_t, int64_t>& zoi_nodes, const RoadSettings& settings) {
    RoadNetwork out;
    out.settings_ = settings;
    out.world_ = std::make_unique<Index>();

    const auto presets = read_json(presets_path);
    double widest = 0;
    for (const auto& row : presets.at("appearances")) {
        RoadAppearance appearance;
        appearance.id = hex_id(row.at("id"));
        appearance.name = row.value("name", std::string{});
        appearance.width_cm = row.value("width", 0.0);
        for (const auto& buff : row.value("buffs", json::array())) {
            RoadBuff entry;
            entry.effect = hex_id(buff.at("effect"));
            entry.effect_name = buff.value("effect_name", json()).is_string() ? buff["effect_name"].get<std::string>()
                                                                              : std::string{};
            entry.classifications = classification_bits(buff.value("classifications", json::array()));
            entry.require_org_affiliation = buff.value("require_org_affiliation", false);
            entry.require_all_alignments = buff.value("require_all_alignments", false);
            if (entry.effect) appearance.buffs.push_back(entry);
        }
        widest = std::max(widest, appearance.width_cm);
        out.appearances_[appearance.id] = std::move(appearance);
    }
    for (const auto& row : presets.at("presets")) {
        RoadPreset preset;
        preset.id = hex_id(row.at("id"));
        preset.name = row.value("name", std::string{});
        for (const auto& a : row.at("appearances")) preset.appearances.push_back(hex_id(a));
        out.presets_[preset.id] = std::move(preset);
    }
    // Held in a local: the range below would otherwise iterate a temporary that is already gone.
    const auto platform_levels = presets.value("platform_levels", json::object());
    for (const auto& [definition, row] : platform_levels.items())
        out.platform_levels_[static_cast<int64_t>(std::stoull(definition, nullptr, 16))] = row.at("level").get<std::string>();
    out.pad_cm_ = widest / 2.0 + settings.margin_cm + 1.0;

    const auto roads = read_json(roads_path);
    const auto drop = [&](const char* why) { ++out.dropped_[why]; };
    // A world shape's node: its OwnerZOI's (design/zois.json); none, and retail turns the road off.
    const auto owner = [&](const json& row) -> int64_t {
        const auto zoi = static_cast<int64_t>(hex_id(row.value("zoi", json())));
        if (!zoi) {
            drop("no OwnerZOI");
            return 0;
        }
        const auto found = zoi_nodes.find(zoi);
        if (found == zoi_nodes.end()) {
            drop("ZOI without a node");
            return 0;
        }
        return found->second;
    };
    // The shapes of one frame (the world's, or a platform level's own), node 0 for a level's until it is placed.
    const auto read_frame = [&](const json& frame, bool world, const std::string& level, std::vector<RoadShape>& into) {
        for (const auto& row : frame.value("roads", json::array())) {
            RoadShape shape;
            shape.label = row.value("label", std::string{});
            shape.preset = hex_id(row.at("preset"));
            shape.level = level;
            if (world && !(shape.node = owner(row))) continue;
            if (!out.presets_.contains(shape.preset)) {
                drop("unknown preset");
                continue;
            }
            shape.points = sample_spline(row.at("points"), Placement(vec(row.value("location", json())),
                                                                     vec(row.value("rotation", json())),
                                                                     vec(row.value("scale", json()), 1.0)));
            if (shape.points.size() < 2) continue;
            into.push_back(std::move(shape));
        }
        for (const auto& row : frame.value("intersections", json::array())) {
            int64_t node = 0;
            if (world && !(node = owner(row))) continue;
            const Placement place(vec(row.value("location", json())), vec(row.value("rotation", json())), {1, 1, 1});
            const auto centre = place({0, 0, 0});
            int index = 0;
            for (const auto& connection : row.value("connections", json::array())) {
                RoadShape shape;
                shape.label = row.value("label", std::string{}) + " #" + std::to_string(index++);
                shape.preset = hex_id(connection.value("preset", json()));
                shape.node = node;
                shape.intersection = true;
                shape.level = level;
                if (!out.presets_.contains(shape.preset)) {
                    drop("unknown preset");
                    continue;
                }
                // A straight spoke, centre to the connection's SplinePoint as stored: INFERRED stand-in for retail's
                // IntersectionSpline (road_network.h); the point's tangents in roads.json are not read.
                shape.points = {centre, vec(connection.at("position"))};
                into.push_back(std::move(shape));
            }
        }
    };
    read_frame(roads.at("world"), true, {}, out.world_->shapes);
    out.world_->build(out.pad_cm_);
    for (const auto& platform : roads.value("platforms", json::array())) {
        const auto level = platform.at("level").get<std::string>();
        read_frame(platform, false, level, out.level_shapes_[level]);
    }
    return out;
}

bool RoadNetwork::place_platform(int64_t node, const std::string& level, const std::array<double, 3>& node_location,
                                 double node_yaw_deg, const std::array<double, 9>& prop) {
    placed_.erase(node);
    const auto shapes = level_shapes_.find(level);
    if (shapes == level_shapes_.end()) return false;
    const double half = node_yaw_deg * (std::numbers::pi / 180.0) / 2.0;
    const Quat yaw{0, 0, std::sin(half), std::cos(half)};
    const Quat turn{prop[0], prop[1], prop[2],
                    std::sqrt(std::max(0.0, 1.0 - prop[0] * prop[0] - prop[1] * prop[1] - prop[2] * prop[2]))};
    const Vec shift{prop[3], prop[4], prop[5]}, size{prop[6], prop[7], prop[8]};
    const auto to_world = [&](const Vec& p) {
        const auto in_prop = add(shift, rotate(turn, {p[0] * size[0], p[1] * size[1], p[2] * size[2]}));
        return add(node_location, rotate(yaw, in_prop));
    };
    auto platform = std::make_unique<Platform>();
    platform->level = level;
    for (const auto& shape : shapes->second) {
        auto placed = shape;
        placed.node = node;
        for (auto& p : placed.points) p = to_world(p);
        platform->index.shapes.push_back(std::move(placed));
    }
    platform->index.build(pad_cm_);
    placed_[node] = std::move(platform);
    return true;
}

void RoadNetwork::remove_platform(int64_t node) { placed_.erase(node); }

std::vector<std::string> RoadNetwork::join_bridges(const DeckAt& deck_at) {
    std::vector<std::string> joined;
    if (!world_ || !deck_at) return joined;
    const auto& shapes = world_->shapes;
    // Every loose end of a world road, with the way the road runs out of it.
    struct End {
        uint32_t shape = 0;
        Vec at{};
        double dx = 0, dy = 0;
    };
    std::vector<End> ends;
    for (uint32_t s = 0; s < shapes.size(); ++s) {
        const auto& points = shapes[s].points;
        if (shapes[s].intersection || points.size() < 2) continue;
        const size_t back = std::min(kHeadingSamples, points.size() - 1);
        for (const bool last : {false, true}) {
            const Vec& at = last ? points.back() : points.front();
            const Vec& inner = last ? points[points.size() - 1 - back] : points[back];
            const double dx = at[0] - inner[0], dy = at[1] - inner[1], run = std::hypot(dx, dy);
            if (!(run > 0)) continue;
            std::vector<RoadHit> near;
            consider(*world_, at[0], at[1], at[2], nullptr, RoadClassification::Mount, kLooseEndCm, false, near);
            if (std::any_of(near.begin(), near.end(), [&](const RoadHit& hit) { return hit.shape != &shapes[s]; })) continue;
            ends.push_back({s, at, dx / run, dy / run});
        }
    }
    const auto decked = [&](const End& a, const End& b, double gap) {
        const int steps = std::max(2, static_cast<int>(std::ceil(gap / kDeckStepCm)));
        for (int k = 1; k < steps; ++k) {
            const double t = static_cast<double>(k) / steps;
            const double z = a.at[2] + (b.at[2] - a.at[2]) * t;
            if (!deck_at(a.at[0] + (b.at[0] - a.at[0]) * t, a.at[1] + (b.at[1] - a.at[1]) * t, z - kDeckBelowCm,
                         z + kDeckAboveCm))
                return false;
        }
        return true;
    };
    // Each end's nearest partner the rule takes.
    std::vector<int> partner(ends.size(), -1);
    for (size_t i = 0; i < ends.size(); ++i) {
        double best = kBridgeMaxCm;
        for (size_t j = 0; j < ends.size(); ++j) {
            const auto& a = ends[i];
            const auto& b = ends[j];
            if (a.shape == b.shape) continue;
            const double gx = b.at[0] - a.at[0], gy = b.at[1] - a.at[1], gap = std::hypot(gx, gy);
            if (gap <= kLooseEndCm || gap > best || std::abs(b.at[2] - a.at[2]) > kBridgeRiseCm) continue;
            if ((a.dx * gx + a.dy * gy) / gap < kFacingCos || -(b.dx * gx + b.dy * gy) / gap < kFacingCos) continue;
            if (!decked(a, b, gap)) continue;
            best = gap;
            partner[i] = static_cast<int>(j);
        }
    }
    std::vector<RoadShape> halves;
    for (size_t i = 0; i < ends.size(); ++i) {
        const int j = partner[i];
        if (j < 0 || static_cast<size_t>(j) < i || partner[j] != static_cast<int>(i)) continue;
        const auto& a = ends[i];
        const auto& b = ends[j];
        const Vec mid = scale(add(a.at, b.at), 0.5);
        for (const auto* end : {&a, &b}) {
            const auto& road = shapes[end->shape];
            RoadShape half;
            half.label = road.label + " (bridge)";
            half.preset = road.preset;
            half.node = road.node;
            half.points = {end->at, mid};
            halves.push_back(std::move(half));
        }
        joined.push_back(shapes[a.shape].label + " ~ " + shapes[b.shape].label + ", " +
                         std::to_string(static_cast<int>(std::lround(std::hypot(b.at[0] - a.at[0], b.at[1] - a.at[1]) / 100.0))) +
                         " m at (" + std::to_string(std::lround(mid[0])) + ", " + std::to_string(std::lround(mid[1])) + ")");
    }
    if (halves.empty()) return joined;
    for (auto& half : halves) world_->shapes.push_back(std::move(half));
    world_->build(pad_cm_);
    return joined;
}

const std::string* RoadNetwork::platform_of(int64_t node) const {
    const auto found = placed_.find(node);
    return found == placed_.end() ? nullptr : &found->second->level;
}

const std::string* RoadNetwork::platform_level(int64_t definition) const {
    const auto found = platform_levels_.find(definition);
    return found == platform_levels_.end() ? nullptr : &found->second;
}

bool RoadNetwork::has_level(const std::string& level) const { return level_shapes_.contains(level); }

const RoadPreset* RoadNetwork::preset(uint64_t id) const {
    const auto found = presets_.find(id);
    return found == presets_.end() ? nullptr : &found->second;
}

const RoadAppearance* RoadNetwork::appearance(uint64_t id) const {
    const auto found = appearances_.find(id);
    return found == appearances_.end() ? nullptr : &found->second;
}

size_t RoadNetwork::world_shapes() const { return world_ ? world_->shapes.size() : 0; }

size_t RoadNetwork::placed_shapes() const {
    size_t n = 0;
    for (const auto& [node, platform] : placed_) n += platform->index.shapes.size();
    return n;
}

size_t RoadNetwork::platforms_placed() const { return placed_.size(); }
size_t RoadNetwork::levels() const { return level_shapes_.size(); }

// ---- the query -----------------------------------------------------------------------------------------------------

RoadHit RoadNetwork::judge(const RoadShape& shape, double distance, double road_z, const LevelOf& level_of,
                           RoadClassification who) const {
    RoadHit hit;
    hit.shape = &shape;
    hit.distance_cm = distance;
    hit.road_z = road_z;
    hit.node_level = level_of ? level_of(shape.node) : 0;
    hit.preset = preset(shape.preset);
    if (hit.preset) hit.appearance = appearance(hit.preset->appearance_at(hit.node_level));
    if (hit.appearance) {
        hit.threshold_cm = hit.appearance->width_cm / 2.0 + settings_.margin_cm;
        hit.buff = hit.appearance->buff_for(who);
    }
    return hit;
}

void RoadNetwork::consider(const Index& index, double x, double y, double z, const LevelOf& level_of,
                           RoadClassification who, double within_cm, bool rule, std::vector<RoadHit>& out) const {
    if (index.shapes.empty() || x < index.min_x - within_cm || x > index.max_x + within_cm ||
        y < index.min_y - within_cm || y > index.max_y + within_cm)
        return;
    // The nearest point of each shape among the segments filed where (x, y) is.
    struct Near {
        double distance = std::numeric_limits<double>::max(), z = 0;
    };
    std::unordered_map<uint32_t, Near> nearest;
    const int64_t reach = rule ? 0 : static_cast<int64_t>(std::ceil(within_cm / kCellCm));
    const int64_t cx = Index::cell_of(x), cy = Index::cell_of(y);
    for (int64_t ix = cx - reach; ix <= cx + reach; ++ix)
        for (int64_t iy = cy - reach; iy <= cy + reach; ++iy) {
            const auto cell = index.cells.find(Index::key(ix, iy));
            if (cell == index.cells.end()) continue;
            for (const auto& entry : cell->second) {
                const auto& points = index.shapes[entry.shape].points;
                const auto& a = points[entry.segment];
                const auto& b = points.size() > entry.segment + 1 ? points[entry.segment + 1] : a;
                const double dx = b[0] - a[0], dy = b[1] - a[1];
                const double length2 = dx * dx + dy * dy;
                const double t = length2 > 0 ? std::clamp(((x - a[0]) * dx + (y - a[1]) * dy) / length2, 0.0, 1.0) : 0.0;
                const double d = std::hypot(x - (a[0] + t * dx), y - (a[1] + t * dy));
                auto& best = nearest[entry.shape];
                if (d < best.distance) best = {d, a[2] + t * (b[2] - a[2])};
            }
        }
    for (const auto& [shape, near] : nearest) {
        auto hit = judge(index.shapes[shape], near.distance, near.z, level_of, who);
        if (rule) {
            if (!hit.buff || !hit.within() || z < near.z - settings_.below_cm || z > near.z + settings_.above_cm) continue;
        } else if (near.distance > within_cm) {
            continue;
        }
        out.push_back(hit);
    }
}

std::vector<RoadHit> RoadNetwork::hits(double x, double y, double z, const LevelOf& level_of,
                                       RoadClassification who) const {
    std::vector<RoadHit> out;
    if (world_) consider(*world_, x, y, z, level_of, who, pad_cm_, true, out);
    for (const auto& [node, platform] : placed_) consider(platform->index, x, y, z, level_of, who, pad_cm_, true, out);
    std::sort(out.begin(), out.end(), [](const RoadHit& a, const RoadHit& b) { return a.distance_cm < b.distance_cm; });
    return out;
}

std::optional<RoadHit> RoadNetwork::nearest(double x, double y, double z, double within_cm, const LevelOf& level_of,
                                            RoadClassification who) const {
    std::vector<RoadHit> out;
    if (world_) consider(*world_, x, y, z, level_of, who, within_cm, false, out);
    for (const auto& [node, platform] : placed_) consider(platform->index, x, y, z, level_of, who, within_cm, false, out);
    if (out.empty()) return std::nullopt;
    return *std::min_element(out.begin(), out.end(),
                             [](const RoadHit& a, const RoadHit& b) { return a.distance_cm < b.distance_cm; });
}

RoadNetwork::DeckAt deck_on(const StructureCollision& structures) {
    return [&structures](double x, double y, double low, double high) {
        constexpr float kWalkableNormalZ = 0.719f;
        for (const auto& solid : structures.column(x, y))
            if (solid.top >= low && solid.top <= high && solid.top_normal_z >= kWalkableNormalZ) return true;
        return false;
    };
}

const RoadHit* best_road(const std::vector<RoadHit>& hits, const std::function<double(uint64_t effect)>& bonus_of) {
    const RoadHit* best = nullptr;
    double best_bonus = 0;
    for (const auto& hit : hits) {
        if (!hit.buff) continue;
        const double bonus = bonus_of ? bonus_of(hit.buff->effect) : 0.0;
        if (!best || bonus > best_bonus || (bonus == best_bonus && hit.distance_cm < best->distance_cm)) {
            best = &hit;
            best_bonus = bonus;
        }
    }
    return best;
}

double stat_bonus(const abilities::EffectRecordCatalog& records, uint64_t effect, std::string_view stat) {
    const auto* record = records.find_by_id(effect);
    if (!record) return 0.0;
    double total = 0.0;
    for (const auto& name : record->stat_mods) {
        const auto* magnitude = records.magnitude(name);
        if (!magnitude || magnitude->stat != stat) continue;
        const auto& text = magnitude->amount();
        char* end = nullptr;
        const double value = std::strtod(text.c_str(), &end);
        if (end != text.c_str() && *end == '\0' && std::isfinite(value)) total += value;
    }
    return total;
}

double move_speed_bonus(const abilities::EffectRecordCatalog& records, uint64_t effect) {
    return stat_bonus(records, effect, "MoveSpeedMult");
}

}  // namespace aoc::world
