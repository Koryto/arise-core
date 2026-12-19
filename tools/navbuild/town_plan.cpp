// town_plan -- emits per-town stage and plot-state mesh placement plans from
// NodeLayoutCatalog::items + cachedb_node_contents.py output (docs/navmesh.md
// "Towns at every stage").
//
//   aoc_town_plan <design dir> <node-contents.json> <out-plan.json> [--nodes a,b] [--no-plots]
#include "features/nodes/data/node_layout_catalog.h"
#include "world/city_node_catalog.h"
#include "world/nav_towns.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kGridOriginX = -2041900.0;
constexpr double kGridOriginY = -1028300.0;
constexpr double kTileWorldCm = 128.0 * 20.0;  // 2560 cm
constexpr double kTownHalfCm = 60000.0;        // +-600 m around node location
constexpr double kPlotHalfCm = 8000.0;         // +-80 m focus around a service plot

// Row-major 3x4 affine matrix: world = M * local + t.
using Mat34 = std::array<double, 12>;

Mat34 trs_matrix(double tx, double ty, double tz, double qx, double qy, double qz, double qw,
                 double sx, double sy, double sz) {
    const double n = std::sqrt(qx * qx + qy * qy + qz * qz + qw * qw);
    if (n > 1e-12) qx /= n, qy /= n, qz /= n, qw /= n;
    else qx = qy = qz = 0.0, qw = 1.0;
    const double xx = qx * qx, yy = qy * qy, zz = qz * qz;
    const double xy = qx * qy, xz = qx * qz, yz = qy * qz;
    const double wx = qw * qx, wy = qw * qy, wz = qw * qz;
    return {
        (1.0 - 2.0 * (yy + zz)) * sx, (2.0 * (xy - wz)) * sy,       (2.0 * (xz + wy)) * sz,       tx,
        (2.0 * (xy + wz)) * sx,       (1.0 - 2.0 * (xx + zz)) * sy, (2.0 * (yz - wx)) * sz,       ty,
        (2.0 * (xz - wy)) * sx,       (2.0 * (yz + wx)) * sy,       (1.0 - 2.0 * (xx + yy)) * sz, tz,
    };
}

Mat34 mul(const Mat34& p, const Mat34& c) {
    Mat34 o{};
    for (int r = 0; r < 3; ++r) {
        for (int k = 0; k < 3; ++k) {
            o[r * 4 + k] = p[r * 4 + 0] * c[0 * 4 + k] + p[r * 4 + 1] * c[1 * 4 + k] + p[r * 4 + 2] * c[2 * 4 + k];
        }
        o[r * 4 + 3] = p[r * 4 + 0] * c[3] + p[r * 4 + 1] * c[7] + p[r * 4 + 2] * c[11] + p[r * 4 + 3];
    }
    return o;
}

Mat34 node_matrix(const aoc::world::CityNodeRecord& node) {
    // CityNodeRecord.rotation is [pitch, yaw, roll] degrees (docs/node-layout-wire.md).
    const double half_yaw = (node.rotation[1] * kPi / 180.0) * 0.5;
    return trs_matrix(node.location[0], node.location[1], node.location[2],
                      0.0, 0.0, std::sin(half_yaw), std::cos(half_yaw), 1.0, 1.0, 1.0);
}

Mat34 item_matrix(const std::array<double, 9>& t) {
    const double qx = t[0], qy = t[1], qz = t[2];
    const double qw = std::sqrt(std::max(0.0, 1.0 - (qx * qx + qy * qy + qz * qz)));
    return trs_matrix(t[3], t[4], t[5], qx, qy, qz, qw, t[6], t[7], t[8]);
}

std::array<double, 4> snap_rect(double x0, double y0, double x1, double y1) {
    const auto sx0 = kGridOriginX + std::floor((x0 - kGridOriginX) / kTileWorldCm) * kTileWorldCm;
    const auto sy0 = kGridOriginY + std::floor((y0 - kGridOriginY) / kTileWorldCm) * kTileWorldCm;
    const auto sx1 = kGridOriginX + std::ceil((x1 - kGridOriginX) / kTileWorldCm) * kTileWorldCm;
    const auto sy1 = kGridOriginY + std::ceil((y1 - kGridOriginY) / kTileWorldCm) * kTileWorldCm;
    return {sx0, sy0, sx1, sy1};
}

struct Inst {
    double tx, ty, tz, qx, qy, qz, qw, sx, sy, sz;
    int is_static_mesh = 0;
    int unlit_black = 0;
};

struct AssetGroup {
    uint32_t path_id = 0;
    std::vector<Inst> instances;
};

}  // namespace

int main(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: aoc_town_plan <design dir> <node-contents.json> <out-plan.json> "
                             "[--nodes a,b] [--no-plots]\n");
        return 2;
    }
    const std::filesystem::path design_dir = argv[1];
    const std::filesystem::path contents_path = argv[2];
    const std::filesystem::path out_path = argv[3];
    std::set<std::string> only_nodes;
    bool include_plots = true;
    for (int i = 4; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--no-plots")) include_plots = false;
        else if (!std::strcmp(argv[i], "--nodes") && i + 1 < argc) {
            std::string s = argv[++i];
            for (size_t a = 0; a < s.size();) {
                const auto b = s.find(',', a);
                auto tok = s.substr(a, b == std::string::npos ? b : b - a);
                if (!tok.empty()) only_nodes.insert(std::move(tok));
                if (b == std::string::npos) break;
                a = b + 1;
            }
        }
    }

    const auto cities = aoc::world::CityNodeCatalog::load(design_dir / "city-nodes.json");
    const auto layouts = aoc::world::NodeLayoutCatalog::load(design_dir);

    std::ifstream cin(contents_path);
    const auto cdoc = nlohmann::json::parse(cin, nullptr, false);
    if (cdoc.is_discarded() || cdoc.value("format", std::string()) != "aoc-node-contents/1") {
        std::fprintf(stderr, "%s: not an aoc-node-contents/1 file\n", contents_path.string().c_str());
        return 1;
    }

    std::vector<std::string> path_table;
    std::map<std::string, uint32_t> path_to_id;
    auto intern = [&](const std::string& p) -> uint32_t {
        if (const auto it = path_to_id.find(p); it != path_to_id.end()) return it->second;
        const auto id = static_cast<uint32_t>(path_table.size());
        path_table.push_back(p);
        path_to_id.emplace(p, id);
        return id;
    };

    std::map<int64_t, std::vector<AssetGroup>> defs;
    for (const auto& [guid_str, def] : cdoc.at("definitions").items()) {
        const int64_t guid = static_cast<int64_t>(std::stoull(guid_str));
        auto& groups = defs[guid];
        for (const auto& a : def.at("assets")) {
            AssetGroup g;
            g.path_id = intern(a.at("path").get<std::string>());
            for (const auto& row : a.at("instances")) {
                Inst inst{};
                inst.tx = row.at(0).get<double>();
                inst.ty = row.at(1).get<double>();
                inst.tz = row.at(2).get<double>();
                inst.qx = row.at(3).get<double>();
                inst.qy = row.at(4).get<double>();
                inst.qz = row.at(5).get<double>();
                inst.qw = row.at(6).get<double>();
                inst.sx = row.at(7).get<double>();
                inst.sy = row.at(8).get<double>();
                inst.sz = row.at(9).get<double>();
                inst.is_static_mesh = row.at(10).get<int>();
                inst.unlit_black = row.at(11).get<int>();
                g.instances.push_back(inst);
            }
            if (!g.instances.empty()) groups.push_back(std::move(g));
        }
    }

    auto emit_placements = [&](const aoc::world::CityNodeRecord& node, uint8_t level,
                               const std::vector<aoc::protocol::emit::NodeLayoutItem>& items,
                               const std::function<bool(const aoc::protocol::emit::NodeLayoutItem&)>& keep,
                               const std::array<double, 4>* clip_rect) -> nlohmann::json {
        const Mat34 nm = node_matrix(node);
        nlohmann::json out = nlohmann::json::array();
        for (const auto& item : items) {
            if (!keep(item)) continue;
            const auto chosen = layouts.chosen_definition(node, level, /*culture=*/0, /*season=*/0, item.asset_set);
            if (!chosen) continue;
            const auto dit = defs.find(chosen->second);
            if (dit == defs.end()) continue;
            const Mat34 base = mul(nm, item_matrix(item.transform));
            for (const auto& g : dit->second) {
                for (const auto& inst : g.instances) {
                    const Mat34 w = mul(base, trs_matrix(inst.tx, inst.ty, inst.tz, inst.qx, inst.qy, inst.qz, inst.qw,
                                                         inst.sx, inst.sy, inst.sz));
                    if (clip_rect &&
                        (w[3] < (*clip_rect)[0] - 5000.0 || w[3] > (*clip_rect)[2] + 5000.0 ||
                         w[7] < (*clip_rect)[1] - 5000.0 || w[7] > (*clip_rect)[3] + 5000.0))
                        continue;
                    // Compact array: [path_id, is_static_mesh, unlit_black, m0..m11]
                    nlohmann::json rec = nlohmann::json::array();
                    rec.push_back(g.path_id);
                    rec.push_back(inst.is_static_mesh);
                    rec.push_back(inst.unlit_black);
                    for (double v : w) rec.push_back(std::round(v * 10000.0) / 10000.0);
                    out.push_back(std::move(rec));
                }
            }
        }
        return out;
    };

    std::filesystem::create_directories(out_path.parent_path());
    const auto chunks_path = std::filesystem::path(out_path.string() + ".chunks.ndjson");
    std::ofstream chunks_out(chunks_path);
    if (!chunks_out) {
        std::fprintf(stderr, "cannot open %s for writing\n", chunks_path.string().c_str());
        return 1;
    }

    nlohmann::json towns = nlohmann::json::array();
    size_t total_chunks = 0;
    size_t total_placements = 0;
    auto write_chunk = [&](const std::string& job_id, const std::array<double, 4>& r, nlohmann::json&& placements) {
        total_placements += placements.size();
        ++total_chunks;
        nlohmann::json cj = {
            {"job_id", job_id},
            {"rect", {r[0], r[1], r[2], r[3]}},
            {"placements", std::move(placements)},
        };
        chunks_out << cj.dump() << '\n';
    };
    for (const auto key : cities.keys_on_map("Verra_World_Master")) {
        const auto* node = cities.record(key);
        if (!node || !node->settlement()) continue;
        if (!only_nodes.empty() && !only_nodes.count(node->name) && !only_nodes.count(node->node_name)) continue;

        const auto rect = snap_rect(node->location[0] - kTownHalfCm, node->location[1] - kTownHalfCm,
                                    node->location[0] + kTownHalfCm, node->location[1] + kTownHalfCm);
        nlohmann::json tdoc = {
            {"node_guid", std::to_string(node->guid)},
            {"name", node->name},
            {"display_name", node->node_name},
            {"location", {node->location[0], node->location[1], node->location[2]}},
            {"rect", {rect[0], rect[1], rect[2], rect[3]}},
            {"stages", nlohmann::json::object()},
            {"plot_jobs", nlohmann::json::array()},
        };

        std::map<std::pair<int64_t, std::string>, bool> seen_plot_keys;
        size_t plot_chunk_seq = 0;
        for (uint8_t lvl = 0; lvl <= 6; ++lvl) {
            const auto items = layouts.items(*node, lvl, 0, 0);
            const auto pkeys = aoc::world::nav_town_plot_keys(node->guid, items);

            // Node-owned props for this stage (walls, gates, roads, stairs, towers).
            const std::string node_job_id = node->name + "/stage_" + std::to_string(lvl) + "_node";
            write_chunk(node_job_id, rect, emit_placements(
                *node, lvl, items, [&](const auto& it) { return it.owner == node->guid; }, &rect));

            // Default plot building chunks for this stage (each plot emitted with ONLY its own meshes).
            nlohmann::json plots_json = nlohmann::json::object();
            nlohmann::json default_plot_chunks = nlohmann::json::array();
            for (const auto& [pg, pk] : pkeys) {
                plots_json[std::to_string(pg)] = pk;
                seen_plot_keys[{pg, pk}] = true;
                std::array<double, 4> prect = rect;
                std::array<double, 2> center = {node->location[0], node->location[1]};
                if (const auto ptr = layouts.plot_transform(*node, lvl, pg)) {
                    const Mat34 pm = mul(node_matrix(*node), item_matrix(*ptr));
                    center = {pm[3], pm[7]};
                    prect = snap_rect(pm[3] - kPlotHalfCm, pm[7] - kPlotHalfCm,
                                      pm[3] + kPlotHalfCm, pm[7] + kPlotHalfCm);
                }
                const std::string pjob = node->name + "/s" + std::to_string(lvl) + "_def_" + std::to_string(pg);
                write_chunk(pjob, prect, emit_placements(
                    *node, lvl, items, [&](const auto& it) { return it.owner == pg; }, &prect));
                default_plot_chunks.push_back({
                    {"plot_guid", std::to_string(pg)},
                    {"plot_key", pk},
                    {"coll_job", pjob},
                    {"center", {center[0], center[1]}},
                    {"rect", {prect[0], prect[1], prect[2], prect[3]}},
                });
            }

            tdoc["stages"][std::to_string(lvl)] = {
                {"job_id", node->name + "/stage_" + std::to_string(lvl)},
                {"node_job", node_job_id},
                {"rect", {rect[0], rect[1], rect[2], rect[3]}},
                {"plots", plots_json},
                {"default_plot_chunks", std::move(default_plot_chunks)},
            };

            if (!include_plots) continue;
            for (const int64_t plot_guid : layouts.plots(*node, lvl)) {
                const auto* pinfo = layouts.plot(plot_guid);
                if (!pinfo) continue;
                const auto ptr = layouts.plot_transform(*node, lvl, plot_guid);
                if (!ptr) continue;
                const Mat34 pm = mul(node_matrix(*node), item_matrix(*ptr));
                const auto prect = snap_rect(pm[3] - kPlotHalfCm, pm[7] - kPlotHalfCm,
                                             pm[3] + kPlotHalfCm, pm[7] + kPlotHalfCm);
                std::vector<int64_t> candidates = pinfo->buildings;
                if (pinfo->empty_building) candidates.push_back(*pinfo->empty_building);
                for (const int64_t bguid : candidates) {
                    for (uint8_t st = 1; st <= 7; ++st) {
                        std::map<int64_t, aoc::world::PlotRuntimeState> override_map;
                        override_map[plot_guid] = {aoc::world::PlotRuntimeState::Kind::Building, bguid, st};
                        const auto pitems = layouts.items(*node, lvl, 0, 0, override_map);
                        const auto pk_map = aoc::world::nav_town_plot_keys(node->guid, pitems);
                        const auto found = pk_map.find(plot_guid);
                        const std::string pkey = found == pk_map.end() ? std::string() : found->second;
                        if (pkey.empty() || seen_plot_keys.count({plot_guid, pkey})) continue;
                        seen_plot_keys[{plot_guid, pkey}] = true;
                        const std::string alt_job =
                            node->name + "/plot_" + std::to_string(plot_guid) + "_" + std::to_string(plot_chunk_seq++);
                        write_chunk(alt_job, prect, emit_placements(
                            *node, lvl, pitems, [&](const auto& it) { return it.owner == plot_guid; }, &prect));
                        tdoc["plot_jobs"].push_back({
                            {"job_id", alt_job},
                            {"coll_job", alt_job},
                            {"stage", lvl},
                            {"plot_guid", std::to_string(plot_guid)},
                            {"plot_key", pkey},
                            {"center", {pm[3], pm[7]}},
                            {"rect", {prect[0], prect[1], prect[2], prect[3]}},
                        });
                    }
                }
            }
        }
        std::fprintf(stderr, "town_plan: %s: 7 stages, %zu plot state jobs\n",
                     node->name.c_str(), tdoc["plot_jobs"].size());
        towns.push_back(std::move(tdoc));
    }
    chunks_out.flush();

    nlohmann::json doc = {
        {"format", "aoc-town-plan/2"},
        {"paths", path_table},
        {"chunks_file", chunks_path.filename().string()},
        {"towns", std::move(towns)},
    };
    std::ofstream out(out_path);
    out << doc.dump() << "\n";
    std::fprintf(stderr, "town_plan: %zu towns, %zu coll chunks, %zu total placements, %zu unique asset paths -> %s\n",
                 doc["towns"].size(), total_chunks, total_placements, path_table.size(), out_path.string().c_str());
    return 0;
}
