#include "features/plots/data/plot_population_catalog.h"

#include "features/nodes/data/node_level_names.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <numbers>
#include <stdexcept>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace aoc::world {
namespace {

using nlohmann::json;

int64_t guid_of(const std::string& hex) { return static_cast<int64_t>(std::stoull(hex, nullptr, 0)); }

// A yaw-only quaternion (rotation about Z), and the minimal quaternion x
// translation compose this data chain needs -- ported verbatim from
// `~/.local/share/aoc-re-exports/2026-09-27-mayor-research/re-plot-spawns/
// reproduce.py` (`yawq`/`qmul`/`qrot`/`compose`/`yaw_of`), the script that
// first reproduced this same capture's own census this way
// (docs/plot-actors.md "RE finding A").
struct Quat { double x = 0, y = 0, z = 0, w = 1; };
struct Vec3 { double x = 0, y = 0, z = 0; };
struct Pose { Quat q; Vec3 t; };

Quat yaw_quat(double degrees) {
    const double a = degrees * (std::numbers::pi / 180.0) / 2.0;
    return {0.0, 0.0, std::sin(a), std::cos(a)};
}

// From the first three components of a design-record rotation (this
// catalog's own `SetEntry`/`NodeLayoutCatalog::plot_transform` both store
// only x,y,z), reconstructing w assuming a unit quaternion with w >= 0 --
// the same assumption `reproduce.py`'s own `item_T` makes, checked true on
// every plot placement this batch's fixtures reach.
Quat quat_from_xyz(double x, double y, double z) {
    return {x, y, z, std::sqrt(std::max(0.0, 1.0 - x * x - y * y - z * z))};
}

Quat qmul(const Quat& a, const Quat& b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

Vec3 qrot(const Quat& q, const Vec3& v) {
    const double tx = 2 * (q.y * v.z - q.z * v.y);
    const double ty = 2 * (q.z * v.x - q.x * v.z);
    const double tz = 2 * (q.x * v.y - q.y * v.x);
    return {v.x + q.w * tx + (q.y * tz - q.z * ty), v.y + q.w * ty + (q.z * tx - q.x * tz),
            v.z + q.w * tz + (q.x * ty - q.y * tx)};
}

// A o B: apply B, then A.
Pose compose(const Pose& a, const Pose& b) {
    const auto r = qrot(a.q, b.t);
    return {qmul(a.q, b.q), {r.x + a.t.x, r.y + a.t.y, r.z + a.t.z}};
}

double yaw_of(const Quat& q) {
    return std::atan2(2 * (q.w * q.z + q.x * q.y), 1 - 2 * (q.y * q.y + q.z * q.z)) * (180.0 / std::numbers::pi);
}

// How far a design/plot-population-ground.json row's authored z may sit from the z the catalog composes for its
// spawn and still be used: the table keeps 0.0001 cm (design generator stored_cm), so a row more
// than 1 cm off was written for other design data.
constexpr double kGroundAuthoredSlackCm = 1.0;

PlotActorKind kind_of(const std::string& kind) {
    if (kind == "crafting") return PlotActorKind::Crafting;
    if (kind == "processing") return PlotActorKind::Processing;
    if (kind == "board") return PlotActorKind::Board;
    if (kind == "turn_in_box") return PlotActorKind::TurnInBox;
    if (kind == "scaffold") return PlotActorKind::Scaffold;
    if (kind == "light") return PlotActorKind::Light;
    if (kind == "mailbox") return PlotActorKind::Mailbox;
    return PlotActorKind::Npc;
}

}  // namespace

PlotPopulationCatalog PlotPopulationCatalog::load(const std::filesystem::path& design_dir) {
    PlotPopulationCatalog catalog;
    const auto path = design_dir / "plot-populations.json";
    std::ifstream in(path);
    if (!in) {
        spdlog::warn("[PlotPopulationCatalog] {} not found; no plot spawns its own actors", path.string());
        return catalog;
    }
    json doc;
    in >> doc;

    for (const auto& [building_hex, levels] : doc.at("buildings").items()) {
        std::map<std::string, int64_t> by_level;
        for (const auto& [level, bls_hex] : levels.items()) by_level[level] = guid_of(bls_hex.get<std::string>());
        catalog.buildings_[guid_of(building_hex)] = std::move(by_level);
    }

    for (const auto& [expansion_hex, entries] : doc.at("expansions").items()) {
        std::vector<ExpansionPopSpawn> list;
        for (const auto& entry : entries)
            list.push_back({entry.value("replacement", false), guid_of(entry.at("bls").get<std::string>())});
        catalog.expansions_[guid_of(expansion_hex)] = std::move(list);
    }

    for (const auto& [bls_hex, set_guids] : doc.at("level_spawns").items()) {
        std::vector<int64_t> list;
        for (const auto& guid : set_guids) list.push_back(guid_of(guid.get<std::string>()));
        catalog.level_spawns_[guid_of(bls_hex)] = std::move(list);
    }

    // The boards and drop boxes a node's layout names (design generator). Absent,
    // no layout stands any.
    if (const auto layouts = doc.find("layout_sets"); layouts != doc.end()) {
        for (const auto& [layout_hex, set_guids] : layouts->items()) {
            std::vector<int64_t> list;
            for (const auto& guid : set_guids) list.push_back(guid_of(guid.get<std::string>()));
            catalog.layout_sets_[guid_of(layout_hex)] = std::move(list);
        }
    }

    const auto parse_entry = [](const json& entry) {
        SetEntry e;
        e.key = entry.at("key").get<int64_t>();
        e.instance_id = guid_of(entry.at("instance_id").get<std::string>());
        const auto& loc = entry.at("loc");
        for (size_t i = 0; i < 3; ++i) e.loc[i] = loc.at(i).get<double>();
        e.yaw_deg = entry.at("yaw").get<double>();
        for (const auto& id : entry.value("asset_ids", json::array()))
            e.asset_ids.push_back(guid_of(id.get<std::string>()));
        if (entry.at("class_path").is_string()) e.class_path = entry.at("class_path").get<std::string>();
        e.kind = entry.value("kind", std::string{"unsupported"});
        if (const auto commission = entry.find("commission"); commission != entry.end()) {
            // Hex ids, a missing one is 0 = none (design generator).
            const auto ref = [&](const char* name) { return guid_of(commission->value(name, std::string{"0"})); };
            e.commission = {ref("icd"), ref("pid"), ref("definition"), ref("iad")};
        }
        return e;
    };

    for (const auto& [set_hex, entries] : doc.at("sets").items()) {
        std::vector<SetEntry> list;
        for (const auto& entry : entries) list.push_back(parse_entry(entry));
        catalog.sets_[guid_of(set_hex)] = std::move(list);
    }

    // Static crafting/processing stations placed directly by Verra_World_Master FWorldSpawnRecord
    // entries outside any city node or plot (design generator). Optional so
    // older plot-populations.json files and scratch test fixtures without the array keep loading.
    if (const auto ws = doc.find("world_stations"); ws != doc.end()) {
        for (const auto& entry : *ws) {
            catalog.world_stations_.push_back({guid_of(entry.at("set").get<std::string>()), parse_entry(entry)});
        }
    }

    // Where retail stands a ground-snapped board or drop box: on its node platform's landscape, its root's half-height
    // above it (design generator; docs/plot-actors.md "Node boards: heights"). Read before the gates,
    // whose absence ends the load. Missing or unreadable, every board and drop box keeps its authored height: the
    // heights are an overlay, and a bad one never costs the catalog itself.
    const auto ground_path = design_dir / "plot-population-ground.json";
    if (std::ifstream ground_in(ground_path); !ground_in) {
        spdlog::warn("[PlotPopulationCatalog] {} not found; ground-snapped boards and drop boxes stand at their authored "
                     "height",
                     ground_path.string());
    } else {
        try {
            json ground;
            ground_in >> ground;
            std::map<std::pair<uint8_t, std::string>, Ground> rows;
            for (const auto& row : ground.at("rows")) {
                const auto level = row.at("level").get<int>();
                if (level < 0 || level > 6) throw std::runtime_error("a row's level is not 0-6: " + row.dump());
                const Ground value{row.at("authored_z").get<double>(), row.at("z").get<double>()};
                if (!rows.emplace(std::pair{static_cast<uint8_t>(level), row.at("key").get<std::string>()}, value).second)
                    throw std::runtime_error("two rows of one level and key: " + row.dump());
            }
            catalog.grounds_ = std::move(rows);
            spdlog::info("[PlotPopulationCatalog] {} ground-snapped boards and drop boxes stand on their node platform "
                         "({})",
                         catalog.grounds_.size(), ground_path.filename().string());
        } catch (const std::exception& ex) {
            spdlog::warn("[PlotPopulationCatalog] {} not read ({}); ground-snapped boards and drop boxes stand at their "
                         "authored height",
                         ground_path.string(), ex.what());
        }
    }

    // The sets' and instances' own filters (design generator).
    // Missing, every set stands at every level, as before the file existed.
    const auto gates_path = design_dir / "plot-population-gates.json";
    std::ifstream gates_in(gates_path);
    if (!gates_in) {
        spdlog::warn("[PlotPopulationCatalog] {} not found; no plot population is gated by node level or type",
                     gates_path.string());
        return catalog;
    }
    json gates;
    gates_in >> gates;
    std::map<std::string, Gate> filters;
    for (const auto& [filter_hex, row] : gates.at("filters").items()) {
        Gate gate;
        gate.level_min = row.at("node_level_min").get<uint8_t>();
        gate.level_max = row.at("node_level_max").get<uint8_t>();
        for (const auto& id : row.at("node_ids")) gate.node_ids.push_back(guid_of(id.get<std::string>()));
        for (const auto& name : row.at("node_types")) {
            const auto type = CityNodeCatalog::node_type_by_name(name.get<std::string>());
            if (!type) throw std::runtime_error("plot-population-gates.json: unknown node type " + name.dump());
            gate.node_types.push_back(*type);
        }
        filters[filter_hex] = std::move(gate);
    }
    const auto read_gates = [&](const char* key, std::map<int64_t, Gate>& into) {
        for (const auto& [guid_hex, row] : gates.at(key).items()) {
            const auto filter = row.at("filter").get<std::string>();
            const auto it = filters.find(filter);
            if (it == filters.end())
                throw std::runtime_error("plot-population-gates.json: " + guid_hex + " names unknown filter " + filter);
            into[guid_of(guid_hex)] = it->second;
        }
    };
    read_gates("sets", catalog.set_gates_);
    read_gates("instances", catalog.instance_gates_);
    return catalog;
}

bool PlotPopulationCatalog::holds(const Gate& gate, const CityNodeRecord& node, uint8_t level) {
    if (level < gate.level_min || level > gate.level_max) return false;
    if (!gate.node_ids.empty() &&
        std::find(gate.node_ids.begin(), gate.node_ids.end(), node.guid) == gate.node_ids.end())
        return false;
    // A node whose type this server cannot read holds no typed filter.
    if (!gate.node_types.empty() &&
        (!node.node_type ||
         std::find(gate.node_types.begin(), gate.node_types.end(), *node.node_type) == gate.node_types.end()))
        return false;
    return true;
}

bool PlotPopulationCatalog::gate_open(int64_t set_guid, int64_t instance_id, const CityNodeRecord& node,
                                      uint8_t level) const {
    // An instance's own filter overrides its set's (the SDK's naming:
    // FilteringOverrideId at each level; design generator makes
    // the same assumption for the world's own population).
    if (const auto it = instance_gates_.find(instance_id); it != instance_gates_.end())
        return holds(it->second, node, level);
    if (const auto it = set_gates_.find(set_guid); it != set_gates_.end()) return holds(it->second, node, level);
    return true;
}

bool PlotPopulationCatalog::lend_entry(int64_t to_set, int64_t from_set, int64_t entry_key) {
    const auto to_it = sets_.find(to_set);
    if (to_it == sets_.end()) {
        spdlog::warn("[PlotPopulationCatalog] lend_entry: population set {:#x} is not in the catalog; nothing lent",
                     static_cast<uint64_t>(to_set));
        return false;
    }
    if (!to_it->second.empty()) {
        spdlog::warn("[PlotPopulationCatalog] lend_entry: population set {:#x} already holds {} entries; nothing lent",
                     static_cast<uint64_t>(to_set), to_it->second.size());
        return false;
    }
    const auto from_it = sets_.find(from_set);
    if (from_it == sets_.end()) {
        spdlog::warn("[PlotPopulationCatalog] lend_entry: population set {:#x} is not in the catalog; nothing lent",
                     static_cast<uint64_t>(from_set));
        return false;
    }
    const auto entry = std::find_if(from_it->second.begin(), from_it->second.end(),
                                    [&](const SetEntry& candidate) { return candidate.key == entry_key; });
    if (entry == from_it->second.end()) {
        spdlog::warn("[PlotPopulationCatalog] lend_entry: population set {:#x} has no entry {}; nothing lent",
                     static_cast<uint64_t>(from_set), entry_key);
        return false;
    }
    to_it->second.push_back(*entry);
    return true;
}

void PlotPopulationCatalog::warn_class_once(const std::string& class_path_or_empty) const {
    const std::string label = class_path_or_empty.empty() ? "(multi-asset or unresolved)" : class_path_or_empty;
    if (warned_classes_.insert(label).second)
        spdlog::warn("[PlotPopulationCatalog] skipping unsupported plot-population class {}", label);
}

std::string PlotPopulationCatalog::spawn_key(int64_t node, int64_t plot, int64_t set_guid, int64_t entry_key) {
    char buf[160];
    std::snprintf(buf, sizeof buf, "%llx:%llx:%llx:%llx", static_cast<unsigned long long>(node),
                  static_cast<unsigned long long>(plot), static_cast<unsigned long long>(set_guid),
                  static_cast<unsigned long long>(entry_key));
    return buf;
}

std::string PlotPopulationCatalog::world_spawn_key(int64_t set_guid, int64_t entry_key) {
    char buf[128];
    std::snprintf(buf, sizeof buf, "world:%llx:%llx", static_cast<unsigned long long>(set_guid),
                  static_cast<unsigned long long>(entry_key));
    return buf;
}

std::vector<PlotActorSpawn> PlotPopulationCatalog::spawns(const CityNodeRecord& node, uint8_t level, int64_t plot,
                                                           const NodePlotState& state,
                                                           const aoc::abilities::SkillTreeCatalog& skills,
                                                           const NodeLayoutCatalog& layouts) const {
    std::vector<PlotActorSpawn> out;
    if (state.state != building_state::kOperational) return out;

    // `purchased` holds rank ids, oldest first; the pop spawns are keyed by
    // the ExpansionRecord a rank unlocks (NodePlots::runtime_state_of makes
    // the same hop).
    std::vector<const std::vector<ExpansionPopSpawn>*> purchased;
    for (const int64_t rank_id : state.purchased) {
        const auto* rank = skills.rank_by_id(static_cast<uint64_t>(rank_id));
        if (!rank || !rank->expansion) continue;
        const auto it = expansions_.find(static_cast<int64_t>(rank->expansion));
        if (it != expansions_.end()) purchased.push_back(&it->second);
    }

    // Last purchased expansion with a bReplacement pop spawn wins
    // (docs/plot-actors.md "RE finding A"), else the base building's own.
    int64_t bls = 0;
    for (auto it = purchased.rbegin(); it != purchased.rend() && !bls; ++it)
        for (const auto& entry : **it)
            if (entry.replacement) { bls = entry.bls; break; }
    if (!bls) {
        const auto building_it = buildings_.find(state.building);
        if (building_it == buildings_.end()) return out;
        const auto level_it = building_it->second.find(node_level_name(level));
        if (level_it == building_it->second.end()) return out;
        bls = level_it->second;
    }

    // The chosen BLS's sets, then every non-replacement expansion's on top
    // (docs/plot-actors.md "RE finding A"), each set once: a set listed twice
    // spawns once -- retail's own handling of a duplicate is unverified.
    std::vector<int64_t> set_guids;
    const auto add_sets = [&](int64_t from_bls) {
        const auto it = level_spawns_.find(from_bls);
        if (it == level_spawns_.end()) return;
        for (const int64_t set_guid : it->second)
            if (std::find(set_guids.begin(), set_guids.end(), set_guid) == set_guids.end())
                set_guids.push_back(set_guid);
    };
    add_sets(bls);
    for (const auto* entries : purchased)
        for (const auto& entry : *entries)
            if (!entry.replacement) add_sets(entry.bls);
    if (set_guids.empty()) return out;

    const auto plot_xform = layouts.plot_transform(node, level, plot);
    if (!plot_xform) return out;

    const auto* building_record = layouts.building(state.building);
    const std::vector<int64_t> modifications =
        building_record ? building_record->node_modifications : std::vector<int64_t>{};

    append_set_spawns(out, set_guids, node, level, plot_xform, {node.guid, plot, state.building}, modifications);
    return out;
}

std::vector<PlotActorSpawn> PlotPopulationCatalog::layout_spawns(const CityNodeRecord& node, uint8_t level) const {
    std::vector<PlotActorSpawn> out;
    const auto it = layout_sets_.find(node.layout);
    if (it == layout_sets_.end()) return out;
    append_set_spawns(out, it->second, node, level, std::nullopt, {node.guid, 0, 0}, {});
    return out;
}

std::vector<PlotActorSpawn> PlotPopulationCatalog::world_spawns() const {
    std::vector<PlotActorSpawn> out;
    out.reserve(world_stations_.size());
    for (const auto& ws : world_stations_) {
        const auto& entry = ws.entry;
        if ((entry.kind != "crafting" && entry.kind != "processing") || !entry.class_path) {
            warn_class_once(entry.class_path.value_or(""));
            continue;
        }
        PlotActorSpawn spawn;
        spawn.key = world_spawn_key(ws.set, entry.key);
        spawn.kind = kind_of(entry.kind);
        spawn.class_path = *entry.class_path;
        spawn.x = entry.loc[0];
        spawn.y = entry.loc[1];
        spawn.z = entry.loc[2];
        spawn.yaw_deg = entry.yaw_deg;
        spawn.node_plot = {0, 0, 0};
        spawn.pop_instance_id = entry.instance_id;
        spawn.asset_id = entry.asset_ids.empty() ? 0 : entry.asset_ids.front();
        out.push_back(std::move(spawn));
    }
    return out;
}

void PlotPopulationCatalog::append_set_spawns(std::vector<PlotActorSpawn>& out, const std::vector<int64_t>& set_guids,
                                              const CityNodeRecord& node, uint8_t level,
                                              const std::optional<std::array<double, 9>>& plot_transform,
                                              const NodePlotRef& node_plot,
                                              const std::vector<int64_t>& modifications) const {
    Pose base{yaw_quat(node.rotation[1]), {node.location[0], node.location[1], node.location[2]}};
    if (plot_transform) {
        const Pose plot_pose{quat_from_xyz((*plot_transform)[0], (*plot_transform)[1], (*plot_transform)[2]),
                              {(*plot_transform)[3], (*plot_transform)[4], (*plot_transform)[5]}};
        base = compose(base, plot_pose);
    }

    for (const int64_t set_guid : set_guids) {
        const auto set_it = sets_.find(set_guid);
        if (set_it == sets_.end()) continue;
        for (const auto& entry : set_it->second) {
            if (!gate_open(set_guid, entry.instance_id, node, level)) continue;
            if (entry.kind == "unsupported" || !entry.class_path) {
                warn_class_once(entry.class_path.value_or(""));
                continue;
            }
            const Pose entry_pose{yaw_quat(entry.yaw_deg), {entry.loc[0], entry.loc[1], entry.loc[2]}};
            const Pose world = compose(base, entry_pose);

            PlotActorSpawn spawn;
            spawn.key = spawn_key(node.guid, node_plot.plot, set_guid, entry.key);
            spawn.kind = kind_of(entry.kind);
            spawn.class_path = *entry.class_path;
            spawn.x = world.t.x;
            spawn.y = world.t.y;
            spawn.z = world.t.z;
            // A ground-snapped board or drop box stands on its node platform, as retail's does (grounds_). A row
            // whose authored z is not this one was written for other design data: not used, said once per key.
            if (const auto ground = grounds_.find({level, spawn.key}); ground != grounds_.end()) {
                if (std::abs(ground->second.authored_z - spawn.z) <= kGroundAuthoredSlackCm)
                    spawn.z = ground->second.z;
                else if (warned_grounds_.insert(spawn.key).second)
                    spdlog::warn("[PlotPopulationCatalog] plot-population-ground.json's row for {} at level {} was written "
                                 "for a z of {:.2f}, the design composes {:.2f}; it stands at its authored height",
                                 spawn.key, int{level}, ground->second.authored_z, spawn.z);
            }
            spawn.yaw_deg = yaw_of(world.q);
            spawn.node_plot = node_plot;
            spawn.pop_instance_id = entry.instance_id;
            spawn.asset_id = entry.asset_ids.empty() ? 0 : entry.asset_ids.front();
            spawn.modifications = modifications;
            spawn.commission = entry.commission;
            out.push_back(std::move(spawn));
        }
    }
}

std::vector<PlotActorSpawn> PlotPopulationCatalog::item_spawns(
    const CityNodeRecord& node, uint8_t level, uint8_t culture, uint8_t season,
    const std::map<int64_t, PlotRuntimeState>& plots, const std::map<int64_t, int64_t>& plot_buildings,
    const NodeLayoutCatalog& layouts) const {
    std::vector<PlotActorSpawn> out;
    const auto level_plots = layouts.plots(node, level);
    const Pose node_pose{yaw_quat(node.rotation[1]), {node.location[0], node.location[1], node.location[2]}};

    for (const auto& item : layouts.items(node, level, culture, season, plots)) {
        if (item.owner == node.guid) continue;  // a node prop, not a plot's or an expansion's
        // Plot-owned item: owner is the plot. Expansion item: the plot is named by
        // the secondary id's low 32 bits (node_layout_catalog.cpp, items()).
        int64_t plot = 0;
        for (const int64_t p : level_plots)
            if (p == item.owner || (plot == 0 && static_cast<uint32_t>(p) == static_cast<uint32_t>(item.secondary)))
                plot = p;
        const auto plot_xform = layouts.plot_transform(node, level, plot);
        const auto chosen = layouts.chosen_definition(node, level, culture, season, item.asset_set);
        const auto* actors = chosen ? layouts.definition_actors(chosen->second) : nullptr;
        if (!plot_xform || !actors) continue;

        int64_t building = 0;
        if (const auto it = plot_buildings.find(plot); it != plot_buildings.end()) building = it->second;
        else if (const auto state = plots.find(plot); state == plots.end() || state->second.kind == PlotRuntimeState::Kind::Building)
            building = layouts.default_plot_state(plot).building_or_expansion;

        const Pose plot_pose{quat_from_xyz((*plot_xform)[0], (*plot_xform)[1], (*plot_xform)[2]),
                             {(*plot_xform)[3], (*plot_xform)[4], (*plot_xform)[5]}};
        const Pose node_plot_pose = compose(node_pose, plot_pose);

        for (size_t i = 0; i < actors->size(); ++i) {
            const auto& actor = (*actors)[i];
            if (actor.kind != "scaffold" && actor.kind != "light") continue;
            const auto& t = actor.transform;
            const Pose world = compose(node_plot_pose, {quat_from_xyz(t[0], t[1], t[2]), {t[3], t[4], t[5]}});

            PlotActorSpawn spawn;
            char buf[200];
            std::snprintf(buf, sizeof buf, "nlr:%llx:%llx:%x:%d:%llx:%zu", static_cast<unsigned long long>(node.guid),
                          static_cast<unsigned long long>(item.owner), static_cast<uint32_t>(item.secondary),
                          item.array_index, static_cast<unsigned long long>(chosen->second), i);
            spawn.key = buf;
            spawn.kind = kind_of(actor.kind);
            spawn.class_path = actor.class_path;
            spawn.x = world.t.x;
            spawn.y = world.t.y;
            spawn.z = world.t.z;
            spawn.yaw_deg = yaw_of(world.q);
            spawn.node_plot = {node.guid, plot, building};
            spawn.registration = LayoutRegistration{item.owner,      item.secondary, item.array_index,
                                                    item.asset_set,  chosen->first,  chosen->second,
                                                    actor.class_path};
            spawn.package_id = actor.package_id;
            spawn.cdo_id = actor.cdo_id;
            spawn.torch_default = actor.torch_default;
            out.push_back(std::move(spawn));
        }
    }
    return out;
}

}  // namespace aoc::world
