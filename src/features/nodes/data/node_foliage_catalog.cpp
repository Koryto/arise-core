#include "features/nodes/data/node_foliage_catalog.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <numbers>
#include <stdexcept>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace aoc::world {
namespace {

using nlohmann::json;

int64_t guid_of(const std::string& hex) { return static_cast<int64_t>(std::stoull(hex, nullptr, 0)); }

// design generator's composition: node o prop o instance, where the
// instance is scaled by the prop's scale, rotated by the prop's rotation (a
// unit quaternion, w >= 0 as NodeLayoutCatalog stores x,y,z only -- no prop
// in design/node-layouts.json has w < 0) and moved by its translation; then
// the node's yaw about Z and location (the composition PlotPopulationCatalog
// uses for a plot actor).
std::array<double, 3> world_of(const CityNodeRecord& node, const std::array<double, 9>& prop,
                               const std::array<double, 3>& local) {
    const double qx = prop[0], qy = prop[1], qz = prop[2];
    const double qw = std::sqrt(std::max(0.0, 1.0 - qx * qx - qy * qy - qz * qz));
    const double vx = local[0] * prop[6], vy = local[1] * prop[7], vz = local[2] * prop[8];
    const double tx = 2 * (qy * vz - qz * vy), ty = 2 * (qz * vx - qx * vz), tz = 2 * (qx * vy - qy * vx);
    const double rx = vx + qw * tx + (qy * tz - qz * ty) + prop[3];
    const double ry = vy + qw * ty + (qz * tx - qx * tz) + prop[4];
    const double rz = vz + qw * tz + (qx * ty - qy * tx) + prop[5];
    const double yaw = node.rotation[1] * (std::numbers::pi / 180.0);
    const double c = std::cos(yaw), s = std::sin(yaw);
    return {node.location[0] + c * rx - s * ry, node.location[1] + s * rx + c * ry, node.location[2] + rz};
}

}  // namespace

std::vector<NodeFoliageOffGround> off_ground(const NodeFoliage& plant, double tolerance_cm,
                                             const std::function<std::optional<double>(double, double)>& ground) {
    std::vector<NodeFoliageOffGround> out;
    for (size_t c = 0; c < plant.components.size(); ++c) {
        const auto& positions = plant.components[c].positions;
        for (size_t i = 0; i < positions.size(); ++i) {
            const auto floor = ground(positions[i][0], positions[i][1]);
            if (!floor) continue;
            const double off = positions[i][2] - *floor;
            if (std::abs(off) > tolerance_cm) out.push_back({c, static_cast<uint32_t>(i), off});
        }
    }
    return out;
}

NodeFoliageCatalog NodeFoliageCatalog::load(const std::filesystem::path& design_dir) {
    NodeFoliageCatalog catalog;
    const auto path = design_dir / "node-foliage.json";
    std::ifstream in(path);
    if (!in) {
        spdlog::warn("[NodeFoliage] {} not found; no settlement foliage can be gathered", path.string());
        return catalog;
    }
    json doc;
    in >> doc;
    for (const auto& t : doc.at("foliage_types")) {
        Type type;
        type.dde_record_name = t.at("dde_record_name").get<std::string>();
        type.dde_record_id = std::stoull(t.at("dde_record_id").get<std::string>(), nullptr, 16);
        catalog.types_.push_back(std::move(type));
    }
    for (const auto& [guid, definition] : doc.at("definitions").items()) {
        std::vector<Key> keys;
        for (const auto& k : definition.at("keys")) {
            Key key;
            if (!k.at("ft").is_null()) key.type = k.at("ft").get<size_t>();
            if (key.type && *key.type >= catalog.types_.size())
                throw std::runtime_error("node-foliage.json: " + guid + " names an unknown foliage type");
            for (const auto& p : k.value("instances", json::array()))
                key.instances.push_back({p.at(0).get<double>(), p.at(1).get<double>(), p.at(2).get<double>()});
            keys.push_back(std::move(key));
        }
        Definition parsed;
        parsed.keys = std::move(keys);
        for (const auto& h : definition.value("hull", json::array()))
            parsed.hull.push_back({h.at(0).get<double>(), h.at(1).get<double>()});
        catalog.definitions_[guid_of(guid)] = std::move(parsed);
    }
    return catalog;
}

std::string NodeFoliageCatalog::ifa_name(int64_t node_guid, int level) {
    return "IFA_NodeLayoutReplicator_" + std::to_string(static_cast<uint64_t>(node_guid)) + "_" +
           std::to_string(level);
}

NodeFoliage NodeFoliageCatalog::plant(const CityNodeRecord& node, uint8_t level, uint8_t culture, uint8_t season,
                                      const NodeLayoutCatalog& layouts) const {
    NodeFoliage out;
    out.yaw_deg = node.rotation[1];
    int32_t number = 0;
    // A FoliageType two definitions both plant is one component: the client's IFA keeps one per FoliageType and
    // appends the later definition's instances to it, taking no new number (live, 2026-11-29: Squall's End and
    // Azmaran, the only towns whose definitions share a type, had 945s for #1 idx 53 and #2 idx 610, past the 35 and
    // 21 instances a component per key held; docs/gathering-wire.md "One component per FoliageType").
    std::map<size_t, size_t> component_of_type;  // foliage_types index -> index into out.components
    // `items` lists the node's own props first, in declaration order, each
    // already filtered to a set with a valid definition at this level; plot
    // buildings follow and carry no foliage.
    std::vector<std::array<double, 2>> all_xy;  // hull vertices, world
    for (const auto& item : layouts.items(node, level, culture, season)) {
        if (item.owner != node.guid) continue;
        const auto chosen = layouts.chosen_definition(node, level, culture, season, item.asset_set);
        if (!chosen) continue;
        const auto it = definitions_.find(chosen->second);
        if (it == definitions_.end()) {
            // A definition the producer could not decode: its keys, if it has foliage ones, are missing and every
            // later component number is off.
            if (warned_.insert(chosen->second).second)
                spdlog::warn("[NodeFoliage] definition {:#x} chosen by {} is not in node-foliage.json; component "
                             "numbers after it may be wrong",
                             static_cast<uint64_t>(chosen->second), node.label());
            continue;
        }
        for (const auto& h : it->second.hull) {
            const auto w = world_of(node, item.transform, {h[0], h[1], 0.0});
            all_xy.push_back({w[0], w[1]});
        }
        for (const auto& key : it->second.keys) {
            if (key.type)
                if (const auto seen = component_of_type.find(*key.type); seen != component_of_type.end()) {
                    auto& positions = out.components[seen->second].positions;
                    for (const auto& local : key.instances) positions.push_back(world_of(node, item.transform, local));
                    continue;
                }
            // A key with no gatherable type still takes a number (the Winstead capture's gaps); its type is not exported,
            // so whether two such keys of one type would share a number is not known.
            const int32_t this_number = number++;
            if (!key.type) continue;
            component_of_type.emplace(*key.type, out.components.size());
            NodeFoliageComponent comp;
            comp.number = this_number;
            comp.dde_record_name = types_[*key.type].dde_record_name;
            comp.dde_record_id = types_[*key.type].dde_record_id;
            for (const auto& local : key.instances) comp.positions.push_back(world_of(node, item.transform, local));
            out.components.push_back(std::move(comp));
        }
    }
    bool any = false;
    std::array<double, 3> lo{}, hi{};
    for (const auto& comp : out.components)
        for (const auto& p : comp.positions) {
            for (size_t a = 0; a < 3; ++a) {
                lo[a] = any ? std::min(lo[a], p[a]) : p[a];
                hi[a] = any ? std::max(hi[a], p[a]) : p[a];
            }
            any = true;
        }
    if (!any) return out;
    out.z_cm = (lo[2] + hi[2]) / 2;
    if (all_xy.empty()) {  // a catalog without hulls: the gatherable instances' own box
        out.x_cm = (lo[0] + hi[0]) / 2;
        out.y_cm = (lo[1] + hi[1]) / 2;
    } else {
        double xlo = all_xy[0][0], xhi = xlo, ylo = all_xy[0][1], yhi = ylo;
        for (const auto& p : all_xy) {
            xlo = std::min(xlo, p[0]); xhi = std::max(xhi, p[0]);
            ylo = std::min(ylo, p[1]); yhi = std::max(yhi, p[1]);
        }
        out.x_cm = (xlo + xhi) / 2;
        out.y_cm = (ylo + yhi) / 2;
    }
    for (const auto& comp : out.components)
        for (const auto& p : comp.positions)
            out.half_extent_cm = std::max({out.half_extent_cm, std::abs(p[0] - out.x_cm), std::abs(p[1] - out.y_cm)});
    return out;
}

}  // namespace aoc::world
