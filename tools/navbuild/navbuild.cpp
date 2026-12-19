// navbuild -- the navmesh file for one rectangle of the map (world/nav_mesh.h),
// from what tools/pak --collision wrote for it and the landscape heights.
//
//   aoc_navbuild <collision.bin> <verra-heights.bin> <out nav.bin> [--tile <cells>] [--threads <n>]
//                [--grid <origin x> <origin y>] [--report <out.json>] [--water <water.json>] [--holes <verra-holes.bin>]
//   aoc_navbuild --path <nav> x y z x y z [large] [--json]   |   --floor <nav> x y z [large] [--json]
//   aoc_navbuild --export <nav.bin> <out.json> [large] [water]
//   aoc_navbuild --export-obj <nav.bin> <heights.bin> <out dir>   -- navmesh.obj/-large.obj, water.obj/-large.obj
//                                                                    + world.obj for 3D viewers
//   aoc_navbuild --batch <nav>          -- floor/path/covers questions on stdin, one JSON answer a line
//   aoc_navbuild --bench-paths <nav> [pairs] [seed]   -- what one creature path search costs here
//   aoc_navbuild --tiles <nav> <out.json>   |   --seams <nav> <out.json>   -- the checks (docs/navmesh.md)
//   aoc_navbuild --islands <set dir> <verra-heights.bin> [<region id> ...] [--report <out.json>] [--seeds <file>]
//                -- floors nothing walks to lose their flags (rooftops, tree tops)
//   aoc_navbuild --export-recastdemo <set dir | nav.bin> <region id | x y> <out dir> [large] [--tiles <n>]
//                [--polyref 32|64] [--heights <file>] [--shapes <collision.bin>]   -- RecastDemo's all_tiles_navmesh.bin
//   aoc_navbuild --probe <collision.bin> <verra-heights.bin> <points.txt> [--span <cm>] [--holes <verra-holes.bin>]
//                -- the shapes over and under each point (sorting the navmesh check's misses)
//
// <nav> is a file or a set's folder (index.json and a file per region). The
// rectangle is the collision file's own; with --grid the tiles are the world
// grid's whose low corner lies in it (a region of a set). Both of retail's
// agents are built (world/nav_build.h). Game content cut down: write it
// beside the runtime (terrain/), never into this repository.
#include "world/city_node_catalog.h"
#include "world/creature_ground.h"
#include "world/nav_build.h"
#include "world/nav_course.h"
#include "world/nav_mesh.h"
#include "world/node_platform_sites.h"
#include "world/platform_heights.h"
#include "world/secondary_landscapes.h"
#include "world/structure_collision.h"
#include "world/terrain_heights.h"

#include <DetourCommon.h>
#include <DetourNavMesh.h>
#include <DetourNavMeshQuery.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <tuple>
#include <thread>
#include <vector>

// aoc_navbuild --path <nav.bin> x y z x y z [large] [--json]  /  --floor <nav.bin> x y z [large] [--json]: what the
// server would answer (docs/navmesh.md). Points are feet (the floor), world cm. --json: one line of JSON instead.
static int query(int argc, char** argv) {
    const auto nav = aoc::world::NavMesh::load(argv[2]);
    bool json = false, large = false;
    std::vector<double> v;
    for (int i = 3; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--json")) json = true;
        else if (!std::strcmp(argv[i], "large")) large = true;
        else v.push_back(std::stod(argv[i]));
    }
    if (nav.empty()) {
        if (json) std::printf("{\"ok\": false, \"error\": \"no navmesh\"}\n");
        std::fprintf(stderr, "%s: no navmesh (%s)\n", argv[2], nav.problem().c_str());
        return 1;
    }
    const auto agent = large ? aoc::world::NavMesh::Agent::Large : aoc::world::NavMesh::Agent::Default;
    if (!std::strcmp(argv[1], "--floor") && v.size() == 3) {
        const auto z = nav.floor(v[0], v[1], v[2], agent);
        const auto all = nav.floors(v[0], v[1], v[2], 20000, agent);
        if (json) {
            std::printf("{\"ok\": %s, \"floor\": ", z ? "true" : "false");
            if (z) std::printf("%.1f", *z);
            else std::printf("null");
            std::printf(", \"floors\": [");
            for (size_t i = 0; i < all.size(); ++i) std::printf("%s%.1f", i ? ", " : "", all[i]);
            std::printf("]}\n");
        } else if (z) {
            std::printf("floor %.1f\n", *z);
        } else {
            std::printf("no floor\n");
        }
        return z ? 0 : 1;
    }
    if (!std::strcmp(argv[1], "--path") && v.size() == 6) {
        const aoc::world::NavMesh::Point from{v[0], v[1], v[2]}, to{v[3], v[4], v[5]};
        const auto plan = aoc::world::plan_nav_way(nav, from, to, agent);
        const double straight = std::hypot(v[3] - v[0], v[4] - v[1]);
        double length = 0;
        for (size_t i = 1; i < plan.corners.size(); ++i)
            length += std::hypot(plan.corners[i].x - plan.corners[i - 1].x, plan.corners[i].y - plan.corners[i - 1].y);
        if (json) {
            std::printf("{\"ok\": %s, \"way\": \"%s\", \"corners\": [", plan.corners.empty() ? "false" : "true",
                        aoc::world::nav_way_name(plan.way));
            for (size_t i = 0; i < plan.corners.size(); ++i)
                std::printf("%s[%.0f, %.0f, %.0f]", i ? ", " : "", plan.corners[i].x, plan.corners[i].y, plan.corners[i].z);
            std::printf("], \"length_cm\": %.0f, \"straight_cm\": %.0f}\n", length, straight);
            return plan.corners.empty() ? 1 : 0;
        }
        if (plan.corners.empty()) {
            std::printf("no path (%s)\n", aoc::world::nav_way_name(plan.way));
            return 1;
        }
        for (const auto& corner : plan.corners) std::printf("%.0f %.0f %.0f\n", corner.x, corner.y, corner.z);
        std::printf("corners %zu, length %.0f cm, straight %.0f cm, %s\n", plan.corners.size(), length, straight,
                    aoc::world::nav_way_name(plan.way));
        return 0;
    }
    std::fprintf(stderr, "usage: aoc_navbuild --path <nav.bin> x y z x y z [large] [--json] | --floor <nav.bin> x y z "
                         "[large] [--json]\n");
    return 2;
}

// aoc_navbuild --bench-paths <nav> [pairs] [seed]: what one creature path search costs on this navmesh
// (docs/navmesh.md): pairs of walking polygons' middles at a chase's distance (5-40 m) and a walk
// home's (40-150 m), each searched once. Prints mean / p95 / max microseconds -- what a per-tick path budget or a
// sliced search would be weighed against.
static int bench_paths(int argc, char** argv) {
    const auto nav = aoc::world::NavMesh::load(argv[2]);
    const size_t pairs = argc > 3 ? static_cast<size_t>(std::stoul(argv[3])) : 2000;
    std::mt19937 random(argc > 4 ? static_cast<uint32_t>(std::stoul(argv[4])) : 7u);
    const auto polygons = nav.polygons();
    if (polygons.size() < 2) {
        std::fprintf(stderr, "%s: no walking polygons (%s)\n", argv[2], nav.problem().c_str());
        return 1;
    }
    std::vector<aoc::world::NavMesh::Point> middles;
    for (const auto& poly : polygons) {
        aoc::world::NavMesh::Point m{};
        for (const auto& p : poly) m.x += p.x / poly.size(), m.y += p.y / poly.size(), m.z += p.z / poly.size();
        middles.push_back(m);
    }
    for (const auto& [low, high, name] : {std::tuple{500.0, 4000.0, "chase (5-40 m)"},
                                           std::tuple{4000.0, 15000.0, "walk home (40-150 m)"}}) {
        std::uniform_int_distribution<size_t> pick(0, middles.size() - 1);
        std::vector<double> us;
        size_t found = 0;
        for (size_t tries = 0; us.size() < pairs && tries < pairs * 2000; ++tries) {
            const auto& a = middles[pick(random)];
            const auto& b = middles[pick(random)];
            const double d = std::hypot(a.x - b.x, a.y - b.y);
            if (d < low || d > high) continue;
            const auto t0 = std::chrono::steady_clock::now();
            found += nav.path(a, b).has_value();
            us.push_back(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count());
        }
        std::sort(us.begin(), us.end());
        const double mean = us.empty() ? 0 : std::accumulate(us.begin(), us.end(), 0.0) / us.size();
        std::printf("%s: %zu searches, %zu found a way; %.1f / %.1f / %.1f us (mean / p95 / max)\n", name, us.size(),
                    found, mean, us.empty() ? 0 : us[std::min(us.size() - 1, us.size() * 95 / 100)],
                    us.empty() ? 0 : us.back());
    }
    return 0;
}

// aoc_navbuild --export <nav.bin> <out.json> [large]: every walkable polygon, for the console's Map (docs/navmesh.md).
static int export_polygons(int argc, char** argv) {
    const auto nav = aoc::world::NavMesh::load(argv[2]);
    if (nav.empty()) {
        std::fprintf(stderr, "%s: no navmesh (%s)\n", argv[2], nav.problem().c_str());
        return 1;
    }
    bool large = false, water = false;
    for (int i = 4; i < argc; ++i) {
        if (!std::strcmp(argv[i], "large")) large = true;
        if (!std::strcmp(argv[i], "water")) water = true;
    }
    const auto polygons = nav.polygons(large ? aoc::world::NavMesh::Agent::Large : aoc::world::NavMesh::Agent::Default, water);
    std::FILE* out = std::fopen(argv[3], "wb");
    if (!out) {
        std::fprintf(stderr, "cannot write %s\n", argv[3]);
        return 1;
    }
    double box[4] = {1e300, 1e300, -1e300, -1e300};
    for (const auto& polygon : polygons)
        for (const auto& p : polygon) {
            box[0] = std::min(box[0], p.x), box[1] = std::min(box[1], p.y);
            box[2] = std::max(box[2], p.x), box[3] = std::max(box[3], p.y);
        }
    std::fprintf(out, "{\"format\": \"aoc-navmesh-polygons/1\", \"agent\": \"%s\", \"floor\": \"%s\", \"tiles\": %zu, \"count\": %zu,\n",
                 large ? "large" : "default", water ? "water" : "walk", nav.tiles(), polygons.size());
    std::fprintf(out, " \"bounds\": [%.0f, %.0f, %.0f, %.0f],\n \"polygons\": [", box[0], box[1], box[2], box[3]);
    for (size_t i = 0; i < polygons.size(); ++i) {
        std::fprintf(out, "%s\n  [", i ? "," : "");
        for (size_t k = 0; k < polygons[i].size(); ++k)
            std::fprintf(out, "%s[%.0f,%.0f,%.0f]", k ? "," : "", polygons[i][k].x, polygons[i][k].y, polygons[i][k].z);
        std::fprintf(out, "]");
    }
    std::fprintf(out, "\n]}\n");
    std::fclose(out);
    std::fprintf(stderr, "navbuild: %zu polygons -> %s\n", polygons.size(), argv[3]);
    return 0;
}

// aoc_navbuild --export-obj <nav.bin> <heights.bin> <out dir>: the walkable mesh (navmesh.obj,
// navmesh-large.obj) as OBJ, plus the ground under it (world.obj) from the heights file -- for a
// person to open in Blender/3D Viewer, not for the server. cm -> m, Z-up -> Y-up (OBJ convention).
static void write_obj_polygons(const char* path, const std::vector<std::vector<aoc::world::NavMesh::Point>>& polygons) {
    std::FILE* out = std::fopen(path, "w");
    if (!out) { std::fprintf(stderr, "cannot write %s\n", path); return; }
    std::fprintf(out, "# %zu walkable polygons, metres, Y-up\n", polygons.size());
    size_t base = 1;
    for (const auto& polygon : polygons) {
        for (const auto& p : polygon)
            std::fprintf(out, "v %.3f %.3f %.3f\n", p.x / 100.0, p.z / 100.0, p.y / 100.0);
        // (x, z, y) is a reflection (determinant -1) of Unreal's left-handed Z-up frame, so the
        // vertex order is reversed here to keep each face's normal pointing up for a
        // right-handed OBJ viewer (Blender, 3D Viewer); a plain (x, z, -y) rotation (det +1) kept
        // the frame left-handed and showed the whole map mirrored against the console's Map.
        if (polygon.size() >= 3) {
            std::fprintf(out, "f");
            for (size_t k = polygon.size(); k-- > 0;) std::fprintf(out, " %zu", base + k);
            std::fprintf(out, "\n");
        }
        base += polygon.size();
    }
    std::fclose(out);
}

static int export_obj(int argc, char** argv) {
    if (argc < 5) {
        std::fprintf(stderr, "usage: aoc_navbuild --export-obj <nav.bin> <heights.bin> <out dir>\n");
        return 2;
    }
    const auto nav = aoc::world::NavMesh::load(argv[2]);
    if (nav.empty()) {
        std::fprintf(stderr, "%s: no navmesh (%s)\n", argv[2], nav.problem().c_str());
        return 1;
    }
    const std::string dir = argv[4];
    write_obj_polygons((dir + "/navmesh.obj").c_str(), nav.polygons(aoc::world::NavMesh::Agent::Default));
    write_obj_polygons((dir + "/navmesh-large.obj").c_str(), nav.polygons(aoc::world::NavMesh::Agent::Large));
    write_obj_polygons((dir + "/water.obj").c_str(), nav.polygons(aoc::world::NavMesh::Agent::Default, true));
    write_obj_polygons((dir + "/water-large.obj").c_str(), nav.polygons(aoc::world::NavMesh::Agent::Large, true));

    // world.obj: the landscape heights only -- the collision soup Recast chewed (tools/pak --collision,
    // 35M triangles for Verra) is not kept around once a navmesh is built, so this is the ground, not props.
    const auto terrain = aoc::world::TerrainHeights::load(argv[3]);
    if (terrain.empty()) {
        std::fprintf(stderr, "%s holds no landscape (%s); world.obj skipped\n", argv[3], terrain.problem().c_str());
    } else {
        // Bound the grid to the navmesh's own polygons rather than the whole 2 km x 2 km map.
        double minx = 1e300, miny = 1e300, maxx = -1e300, maxy = -1e300;
        for (const auto& polygon : nav.polygons(aoc::world::NavMesh::Agent::Default))
            for (const auto& p : polygon) {
                minx = std::min(minx, p.x), miny = std::min(miny, p.y);
                maxx = std::max(maxx, p.x), maxy = std::max(maxy, p.y);
            }
        if (minx < maxx) {
            const double pad = 2000.0, step = 500.0;   // 5 m grid, 20 m padding, world cm
            minx -= pad, miny -= pad, maxx += pad, maxy += pad;
            const int nx = static_cast<int>((maxx - minx) / step) + 1;
            const int ny = static_cast<int>((maxy - miny) / step) + 1;
            std::FILE* out = std::fopen((dir + "/world.obj").c_str(), "w");
            if (!out) {
                std::fprintf(stderr, "cannot write %s/world.obj\n", dir.c_str());
            } else {
                std::fprintf(out, "# %dx%d landscape grid, 5 m step, metres, Y-up\n", nx, ny);
                std::vector<std::vector<int>> idx(ny, std::vector<int>(nx, 0));
                int next = 1;
                for (int j = 0; j < ny; ++j)
                    for (int i = 0; i < nx; ++i) {
                        const double x = minx + i * step, y = miny + j * step;
                        const auto z = terrain.ground(x, y);
                        if (!z) continue;
                        std::fprintf(out, "v %.3f %.3f %.3f\n", x / 100.0, *z / 100.0, y / 100.0);
                        idx[j][i] = next++;
                    }
                // Reversed winding to match write_obj_polygons's (x, z, y) reflection: keeps the
                // grid's normals pointing up instead of down.
                for (int j = 0; j + 1 < ny; ++j)
                    for (int i = 0; i + 1 < nx; ++i) {
                        const int a = idx[j][i], b = idx[j][i + 1], c = idx[j + 1][i + 1], d = idx[j + 1][i];
                        if (a && b && c) std::fprintf(out, "f %d %d %d\n", c, b, a);
                        if (a && c && d) std::fprintf(out, "f %d %d %d\n", d, c, a);
                    }
                std::fclose(out);
                std::fprintf(stderr, "navbuild: world.obj %dx%d grid over (%.0f,%.0f)-(%.0f,%.0f)\n", nx, ny, minx, miny,
                             maxx, maxy);
            }
        } else {
            std::fprintf(stderr, "navmesh has no polygons; world.obj skipped\n");
        }
    }
    std::fprintf(stderr, "navbuild: obj export -> %s\n", dir.c_str());
    return 0;
}

// aoc_navbuild --batch <nav>: the checks' questions, one a line on stdin, one JSON answer a line on stdout:
//   floor x y z [large]          -> {"floor": z or null, "floors": [...]}
//   path x y z x y z [large]     -> {"way": "walk"|"no way"|"off", "corners": n, "length_cm": .., "straight_cm": ..,
//                                    "end": [x, y, z]}   (plan_nav_way: the server's own question)
//   covers x y [large]           -> {"covers": true|false}
static int batch(int argc, char** argv) {
    (void)argc;
    const auto nav = aoc::world::NavMesh::load(argv[2]);
    if (nav.empty()) {
        std::fprintf(stderr, "%s: no navmesh (%s)\n", argv[2], nav.problem().c_str());
        return 1;
    }
    std::string line;
    while (std::getline(std::cin, line)) {
        std::istringstream in(line);
        std::string verb, word;
        in >> verb;
        std::vector<double> v;
        bool large = false;
        while (in >> word) {
            if (word == "large") large = true;
            else v.push_back(std::strtod(word.c_str(), nullptr));
        }
        const auto agent = large ? aoc::world::NavMesh::Agent::Large : aoc::world::NavMesh::Agent::Default;
        nlohmann::json answer;
        if (verb == "floor" && v.size() == 3) {
            const auto z = nav.floor(v[0], v[1], v[2], agent);
            answer["floor"] = z ? nlohmann::json(*z) : nlohmann::json(nullptr);
            answer["floors"] = nav.floors(v[0], v[1], v[2], 20000, agent);
        } else if (verb == "path" && v.size() == 6) {
            const auto plan = aoc::world::plan_nav_way(nav, {v[0], v[1], v[2]}, {v[3], v[4], v[5]}, agent);
            double length = 0;
            for (size_t i = 1; i < plan.corners.size(); ++i)
                length += std::hypot(plan.corners[i].x - plan.corners[i - 1].x, plan.corners[i].y - plan.corners[i - 1].y);
            answer["way"] = aoc::world::nav_way_name(plan.way);
            answer["corners"] = plan.corners.size();
            answer["length_cm"] = std::round(length);
            answer["straight_cm"] = std::round(std::hypot(v[3] - v[0], v[4] - v[1]));
            if (!plan.corners.empty())
                answer["end"] = {std::round(plan.corners.back().x), std::round(plan.corners.back().y),
                                 std::round(plan.corners.back().z)};
        } else if (verb == "covers" && v.size() == 2) {
            answer["covers"] = nav.covers(v[0], v[1], agent);
        } else {
            answer["error"] = "not a question: " + line;
        }
        std::fputs((answer.dump() + "\n").c_str(), stdout);
    }
    return 0;
}

// The regions of <nav>: a set's own, or one covering everything for a file.
static std::vector<aoc::world::NavMesh::RegionInfo> regions_of(const aoc::world::NavMesh& nav) {
    auto list = nav.region_list();
    if (list.empty()) list.push_back({"file", {-1e12, -1e12, 1e12, 1e12}});
    return list;
}

// aoc_navbuild --tiles <nav> <out.json>: every tile of both agents, region by region, for the coverage report.
static int tiles_report(int argc, char** argv) {
    (void)argc;
    const auto nav = aoc::world::NavMesh::load(argv[2]);
    if (nav.empty()) {
        std::fprintf(stderr, "%s: no navmesh (%s)\n", argv[2], nav.problem().c_str());
        return 1;
    }
    nlohmann::json out = {{"format", "aoc-navmesh-tiles/1"}, {"agents", nlohmann::json::object()}};
    for (const auto agent : {aoc::world::NavMesh::Agent::Default, aoc::world::NavMesh::Agent::Large}) {
        auto& rows = out["agents"][agent == aoc::world::NavMesh::Agent::Large ? "large" : "default"];
        rows = nlohmann::json::array();
        for (const auto& region : regions_of(nav)) {
            const auto& r = region.rect;
            if (region.id != "file") nav.read_area(r[0], r[1], r[2] - 1, r[3] - 1);
            for (const auto& t : nav.tile_list(agent)) {
                // bmin sits a border's width inside the tile's low corner, so its middle decides.
                const double cx = (t.min[0] + t.max[0]) / 2, cy = (t.min[1] + t.max[1]) / 2;
                if (region.id != "file" && (cx < r[0] || cx >= r[2] || cy < r[1] || cy >= r[3])) continue;
                rows.push_back({region.id, t.tx, t.ty, t.polys, t.verts, t.bytes, std::round(t.min[2]), std::round(t.max[2])});
            }
        }
    }
    out["columns"] = {"region", "tx", "ty", "polys", "verts", "bytes", "min_z", "max_z"};
    std::ofstream(argv[3]) << out.dump() << "\n";
    std::fprintf(stderr, "navbuild: tiles -> %s\n", argv[3]);
    return 0;
}

// aoc_navbuild --seams <nav> <out.json>: every polygon edge on a tile's side, and whether Detour linked it to the
// tile across. Tiles meet across a region's edge the way they meet inside one (both are built on one grid), so the
// unlinked edges on region borders are compared with those on plain tile borders. An unlinked edge is listed with
// what lies across it: no tile, no floor, a floor at another height (more than a step), or a floor at about the
// same height that still did not link.
static int seams(int argc, char** argv) {
    (void)argc;
    using Edge = aoc::world::NavMesh::BorderEdge;
    const auto nav = aoc::world::NavMesh::load(argv[2]);
    if (nav.empty()) {
        std::fprintf(stderr, "%s: no navmesh (%s)\n", argv[2], nav.problem().c_str());
        return 1;
    }
    const auto regions = regions_of(nav);
    auto region_at = [&](double x, double y) -> std::string {
        for (const auto& r : regions)
            if (x >= r.rect[0] && x < r.rect[2] && y >= r.rect[1] && y < r.rect[3]) return r.id;
        return {};
    };
    // Plain tile-border edges are listed up to this many; region-border edges always, every one.
    constexpr size_t kMostListed = 50000;
    const auto specs = aoc::world::retail_nav_agents();
    nlohmann::json out = {{"format", "aoc-navmesh-seams/2"}, {"agents", nlohmann::json::object()},
                          {"lines", nlohmann::json::object()}};
    nlohmann::json problems = nlohmann::json::array();
    size_t listed = 0, unlisted = 0;
    for (const auto agent : {aoc::world::NavMesh::Agent::Default, aoc::world::NavMesh::Agent::Large}) {
        const char* agent_name = agent == aoc::world::NavMesh::Agent::Large ? "large" : "default";
        // The agent's step: Detour links two edges whose ends lie within it (the tile header's walkableClimb).
        const double climb = specs.at(agent == aoc::world::NavMesh::Agent::Large ? 1 : 0).climb_cm;
        std::map<std::string, std::map<std::string, size_t>> counts;   // border kind -> what -> edges
        // Per region border line ("r1_5|r2_5"): its own edges and the plain tile edges within three tiles of it.
        std::map<std::string, std::map<std::string, size_t>> lines;
        for (const auto& region : regions) {
            const auto& r = region.rect;
            // The region and a strip of each neighbour: the tiles across its edges.
            const double box[4] = {r[0] - 3000, r[1] - 3000, r[2] + 3000, r[3] + 3000};
            if (region.id != "file") nav.read_area(box[0], box[1], box[2], box[3]);
            const auto around = nav.border_edges(box[0], box[1], box[2], box[3], agent);
            std::map<std::tuple<int, int, int>, std::vector<const Edge*>> by_side;
            for (const auto& e : around) by_side[{e.tx, e.ty, e.side}].push_back(&e);
            // Its own tiles' edges: the tiles whose low corner lies in it.
            for (const auto& e : nav.border_edges(r[0], r[1], r[2], r[3], agent)) {
                const double mx = (e.a.x + e.b.x) / 2, my = (e.a.y + e.b.y) / 2;
                int nx = e.tx, ny = e.ty;
                if (e.side == 0) ++nx;
                else if (e.side == 4) --nx;
                else if (e.side == 2) ++ny;
                else if (e.side == 6) --ny;
                else continue;
                const bool along_x = e.side == 2 || e.side == 6;   // the border runs along x
                // Which region lies across: a metre over the border.
                const double px = mx + (e.side == 0 ? 100 : e.side == 4 ? -100 : 0);
                const double py = my + (e.side == 2 ? 100 : e.side == 6 ? -100 : 0);
                const std::string across = region.id == "file" ? region.id : region_at(px, py);
                const std::string kind = across == region.id ? "tile border" : across.empty() ? "edge of the set" : "region border";
                auto& c = counts[kind];
                ++c["edges"];
                // The same ground as the region borders: tile borders within three tiles of the region's edge, parallel
                // to it. A region border is judged against these, not against the whole map's (coasts and mountains
                // are not spread evenly over the lines).
                const double off = along_x ? std::min(std::abs(my - r[1]), std::abs(my - r[3]))
                                           : std::min(std::abs(mx - r[0]), std::abs(mx - r[2]));
                std::map<std::string, size_t>* near = nullptr;
                if (kind == "tile border" && region.id != "file" && off <= 3 * 2560.0 + 1) near = &counts["tile border near a region's edge"];
                if (near) ++(*near)["edges"];
                // The line it counts for: the region border itself, or the region edge a near tile edge runs beside.
                std::string line_across = kind == "region border" ? across : std::string{};
                if (near) {
                    if (along_x) line_across = std::abs(my - r[1]) < std::abs(my - r[3]) ? region_at(mx, r[1] - 100) : region_at(mx, r[3] + 100);
                    else line_across = std::abs(mx - r[0]) < std::abs(mx - r[2]) ? region_at(r[0] - 100, my) : region_at(r[2] + 100, my);
                }
                std::map<std::string, size_t>* line = nullptr;
                if (!line_across.empty()) {
                    const std::string key = region.id < line_across ? region.id + "|" + line_across : line_across + "|" + region.id;
                    line = &lines[key];
                    ++(*line)[near ? "near_edges" : "edges"];
                }
                if (e.linked) {
                    ++c["linked"];
                    if (near) ++(*near)["linked"];
                    continue;
                }
                if (line) ++(*line)[near ? "near_unlinked" : "unlinked"];
                std::string what;
                double dz = 0;
                if (!nav.has_tile(nx, ny, agent)) {
                    what = "no tile across";
                } else {
                    // The edges across on the facing side that overlap this one along the border.
                    const int facing = (e.side + 4) % 8;
                    const double lo = along_x ? std::min(e.a.x, e.b.x) : std::min(e.a.y, e.b.y);
                    const double hi = along_x ? std::max(e.a.x, e.b.x) : std::max(e.a.y, e.b.y);
                    auto z_at = [&](const Edge& g, double at) {
                        const double ga = along_x ? g.a.x : g.a.y, gb = along_x ? g.b.x : g.b.y;
                        const double f = std::abs(gb - ga) < 1e-6 ? 0.5 : (at - ga) / (gb - ga);
                        return g.a.z + (g.b.z - g.a.z) * f;
                    };
                    double best = 1e18;
                    if (const auto it = by_side.find({nx, ny, facing}); it != by_side.end())
                        for (const Edge* o : it->second) {
                            const double olo = along_x ? std::min(o->a.x, o->b.x) : std::min(o->a.y, o->b.y);
                            const double ohi = along_x ? std::max(o->a.x, o->b.x) : std::max(o->a.y, o->b.y);
                            const double from = std::max(lo, olo), to = std::min(hi, ohi);
                            if (to - from < 1) continue;
                            const double at = (from + to) / 2;
                            const double d = z_at(e, at) - z_at(*o, at);
                            if (std::abs(d) < std::abs(best)) best = d;
                        }
                    if (best > 1e17) {
                        what = "no floor across";
                    } else {
                        dz = best;
                        what = std::abs(best) > climb ? "floor across at another height" : "floor across, not linked";
                    }
                }
                ++c[what];
                if (near) ++(*near)[what];
                if (kind == "edge of the set") continue;   // nothing was built past it: the coverage report's matter
                if (kind == "tile border" && listed >= kMostListed) {
                    ++unlisted;
                    continue;
                }
                if (kind == "tile border") ++listed;
                problems.push_back({{"agent", agent_name}, {"border", kind}, {"what", what},
                                    {"at", {std::round(mx), std::round(my), std::round((e.a.z + e.b.z) / 2)}},
                                    {"from", {std::round(e.a.x), std::round(e.a.y), std::round(e.a.z)}},
                                    {"to", {std::round(e.b.x), std::round(e.b.y), std::round(e.b.z)}},
                                    {"dz", std::round(dz)}, {"tile", {e.tx, e.ty}}, {"region", region.id},
                                    {"across", across}});
            }
        }
        out["agents"][agent_name] = counts;
        out["lines"][agent_name] = lines;
    }
    const size_t listed_all = problems.size();
    out["problems"] = std::move(problems);
    out["unlisted"] = unlisted;
    std::ofstream(argv[3]) << out.dump(1) << "\n";
    std::fprintf(stderr, "navbuild: seams -> %s (%zu listed, %zu more tile-border edges not listed)\n", argv[3],
                 listed_all, unlisted);
    return 0;
}

// aoc_navbuild --islands <set dir> <verra-heights.bin> [<region id> ...] [--report <out.json>] [--seeds <file>]
// [--holes <verra-holes.bin>]: the
// floors nothing walks to (rooftops, tree tops, the tops of props and rocks) get no flags, so
// every walker's question passes them by. A floor counts as reached when a way leads to it
// from a polygon lying on the landscape (a corner within 2 m of it), from one with no landscape under it, or from the
// floor under a place a body was seen standing (--seeds: one "x y z" a line, feet, world cm; the floor within 3 m
// under it to 1 m over it): an upper floor behind a closed door, or a node's platform 50 m over the landscape, is
// where creatures stand, not an island. A floor under the landscape is kept too (a cave behind a hole the heights
// file closes over) -- with --holes only under a hole (a cave mouth, a node's bowl), and from there it reaches the
// rest of its cave like any seed: the tops of rocks and mountains sunk into the ground, which Recast walks because
// the landscape's sheet leaves head room over them, were 28% of the Default polygons (nav-report\world-check.md,
// 2026-10-08). Each region is judged with its eight neighbours read, so a way across a region's edge counts.
// Only the polygons' flags change in the files.
static int islands(int argc, char** argv) {
    namespace fs = std::filesystem;
    const fs::path dir = argv[2];
    const auto terrain = aoc::world::TerrainHeights::load(argv[3]);
    if (terrain.empty()) {
        std::fprintf(stderr, "%s holds no landscape (%s)\n", argv[3], terrain.problem().c_str());
        return 1;
    }
    std::vector<std::string> only;
    std::string report_path;
    std::vector<std::array<double, 3>> seeds;
    aoc::world::TerrainHoles holes;
    aoc::world::SecondaryLandscapes secondary;
    std::optional<aoc::world::NodePlatforms> platforms;
    for (int i = 4; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--report") && i + 1 < argc) report_path = argv[++i];
        else if (!std::strcmp(argv[i], "--holes") && i + 1 < argc) {
            holes = aoc::world::TerrainHoles::load(argv[++i]);
            if (holes.empty()) {
                std::fprintf(stderr, "%s\n", holes.problem().c_str());
                return 1;
            }
        }
        else if (!std::strcmp(argv[i], "--secondary-landscapes") && i + 1 < argc) {
            secondary = aoc::world::SecondaryLandscapes::load(argv[++i]);
            if (secondary.empty()) {
                std::fprintf(stderr, "%s\n", secondary.problem().c_str());
                return 1;
            }
        }
        else if (!std::strcmp(argv[i], "--platforms") && i + 3 < argc) {
            auto ph = aoc::world::PlatformHeights::load(argv[i + 1]);
            if (ph.empty()) {
                std::fprintf(stderr, "%s: %s\n", argv[i + 1], ph.problem().c_str());
                return 1;
            }
            const auto catalog = aoc::world::CityNodeCatalog::load(argv[i + 2]);
            std::string problem;
            auto np = aoc::world::load_node_platforms(catalog, argv[i + 3], problem);
            if (!problem.empty()) {
                std::fprintf(stderr, "%s: %s\n", argv[i + 3], problem.c_str());
                return 1;
            }
            np.use_heights(std::move(ph));
            platforms.emplace(std::move(np));
            i += 3;
        }
        else if (!std::strcmp(argv[i], "--seeds") && i + 1 < argc) {
            std::ifstream in(argv[++i]);
            for (std::array<double, 3> p{}; in >> p[0] >> p[1] >> p[2];) seeds.push_back(p);
        } else only.push_back(argv[i]);
    }
    std::ifstream index_file(dir / "index.json");
    const auto index = nlohmann::json::parse(index_file, nullptr, false);
    if (index.is_discarded() || !index.contains("regions")) {
        std::fprintf(stderr, "%s: no index.json\n", dir.string().c_str());
        return 1;
    }
    struct Region {
        std::string id;
        fs::path file;
        double rect[4];
        std::vector<uint8_t> bytes;                  // the file, held while the region is read
        std::vector<dtTileRef> refs[2];
        std::vector<size_t> poly_offsets[2];         // per tile: where its dtPoly array starts in `bytes`
        std::vector<std::pair<size_t, unsigned short>> pending;   // (where in the file, flags) to write
    };
    std::vector<Region> regions;
    for (const auto& r : index["regions"]) {
        const auto rect = r.value("rect", std::vector<double>{});
        if (rect.size() != 4) continue;
        Region region{r.value("id", std::string()), dir / r.value("file", std::string()), {rect[0], rect[1], rect[2], rect[3]}, {}, {}, {}};
        regions.push_back(std::move(region));
    }
    // Row by row (y, then x): the next region needs six of the nine read for this one.
    std::sort(regions.begin(), regions.end(), [](const Region& a, const Region& b) {
        return std::tie(a.rect[1], a.rect[0]) < std::tie(b.rect[1], b.rect[0]);
    });
    auto touches = [](const Region& a, const Region& b) {
        return a.rect[0] <= b.rect[2] + 1 && b.rect[0] <= a.rect[2] + 1 && a.rect[1] <= b.rect[3] + 1 && b.rect[1] <= a.rect[3] + 1;
    };
    constexpr size_t kAgentHeader = 16 + 12 + 12 + 4 + 4 + 4 + 4 + 4;   // world/nav_mesh.cpp, AgentHeader as written
    // One navmesh per agent for the regions held; its grid from the first file.
    std::unique_ptr<dtNavMesh, void (*)(dtNavMesh*)> navs[2] = {{nullptr, dtFreeNavMesh}, {nullptr, dtFreeNavMesh}};
    int agents = 0;
    auto read = [&](Region& r) -> bool {
        std::ifstream in(r.file, std::ios::binary);
        r.bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        uint32_t version = 0, count_agents = 0;
        if (r.bytes.size() < 16 || std::memcmp(r.bytes.data(), aoc::world::NavMesh::kMagic, 8) != 0) return false;
        std::memcpy(&version, r.bytes.data() + 8, 4);
        std::memcpy(&count_agents, r.bytes.data() + 12, 4);
        if (version != aoc::world::NavMesh::kVersion || count_agents == 0 || count_agents > 2) return false;
        size_t at = 16;
        for (uint32_t a = 0; a < count_agents; ++a) {
            if (at + kAgentHeader > r.bytes.size()) return false;
            dtNavMeshParams params{};
            std::memcpy(params.orig, r.bytes.data() + at + 28, 12);
            std::memcpy(&params.tileWidth, r.bytes.data() + at + 40, 4);
            std::memcpy(&params.tileHeight, r.bytes.data() + at + 44, 4);
            uint32_t count = 0;
            std::memcpy(&count, r.bytes.data() + at + 56, 4);
            at += kAgentHeader;
            if (!navs[a]) {
                params.maxTiles = 1 << 17;
                params.maxPolys = 1 << DT_POLY_BITS;
                navs[a].reset(dtAllocNavMesh());
                if (!navs[a] || dtStatusFailed(navs[a]->init(&params))) return false;
                agents = std::max(agents, static_cast<int>(a) + 1);
            }
            for (uint32_t t = 0; t < count; ++t) {
                uint32_t size = 0;
                if (at + 4 > r.bytes.size()) return false;
                std::memcpy(&size, r.bytes.data() + at, 4);
                at += 4;
                if (at + size > r.bytes.size()) return false;
                dtTileRef ref = 0;
                // Detour reads the tile where it lies in `bytes` (not its to free); it writes its links there.
                if (dtStatusSucceed(navs[a]->addTile(r.bytes.data() + at, static_cast<int>(size), 0, 0, &ref))) {
                    dtMeshHeader h;
                    std::memcpy(&h, r.bytes.data() + at, sizeof h);
                    r.refs[a].push_back(ref);
                    r.poly_offsets[a].push_back(at + dtAlign4(sizeof(dtMeshHeader)) + dtAlign4(sizeof(float) * 3 * h.vertCount));
                }
                at += size;
            }
        }
        return true;
    };
    auto let_go = [&](Region& r) {
        for (int a = 0; a < agents; ++a) {
            for (const auto ref : r.refs[a]) navs[a]->removeTile(ref, nullptr, nullptr);
            r.refs[a].clear();
            r.poly_offsets[a].clear();
        }
        std::vector<uint8_t>().swap(r.bytes);
    };
    nlohmann::json report = nlohmann::json::array();
    size_t total_dropped = 0, total_polys = 0;
    for (auto& center : regions) {
        if (!only.empty() && std::find(only.begin(), only.end(), center.id) == only.end()) continue;
        const auto started = std::chrono::steady_clock::now();
        for (auto& r : regions)
            if (!r.bytes.empty() && !touches(r, center)) let_go(r);
        bool ok = true;
        for (auto& r : regions)
            if (r.bytes.empty() && touches(r, center) && !read(r)) {
                if (&r == &center) ok = false;
                std::fprintf(stderr, "navbuild: islands: %s not read\n", r.id.c_str());
                let_go(r);
            }
        if (!ok) continue;
        nlohmann::json row = {{"region", center.id}};
        size_t region_dropped = 0, region_polys = 0;
        double dropped_m2 = 0;
        for (int a = 0; a < agents; ++a) {
            const dtNavMesh& nav = *navs[a];
            // Seeds: polygons on the landscape (or with none under them), and with --holes those under a hole; under
            // it elsewhere: kept as they are without --holes, an island with it.
            std::vector<std::vector<uint8_t>> mark(static_cast<size_t>(nav.getMaxTiles()));   // 1 reached, 2 under
            std::vector<dtPolyRef> todo;
            for (int t = 0; t < nav.getMaxTiles(); ++t) {
                const dtMeshTile* tile = nav.getTile(t);
                if (!tile || !tile->header) continue;
                mark[t].assign(static_cast<size_t>(tile->header->polyCount), 0);
                const dtPolyRef base = nav.getPolyRefBase(tile);
                for (int p = 0; p < tile->header->polyCount; ++p) {
                    const dtPoly& poly = tile->polys[p];
                    if (poly.getType() != DT_POLYTYPE_GROUND) continue;
                    bool on = false, under = false, under_hole = false;
                    for (int v = 0; v < poly.vertCount && !on; ++v) {
                        const float* q = &tile->verts[poly.verts[v] * 3];
                        const auto ground = terrain.ground(q[0], q[2]);
                        const bool is_hole = holes.hole(q[0], q[2]);
                        if (!ground || (!is_hole && std::abs(q[1] - *ground) <= 200.0)) on = true;
                        else if (platforms) {
                            if (const auto pz = platforms->landscape(q[0], q[2]);
                                pz && std::abs(q[1] - *pz) <= 200.0 && (is_hole || q[1] >= *ground - 200.0))
                                on = true;
                        }
                        if (!on && ground && q[1] < *ground - 200.0) {
                            under = true;
                            under_hole = under_hole || is_hole;
                            if (!under_hole && !secondary.empty()) {
                                for (const auto& s : secondary.samples(q[0], q[2]))
                                    if (std::abs(q[1] - s.z) <= 200.0) { on = true; break; }
                            }
                        }
                    }
                    if (on || under_hole) {
                        mark[t][p] = 1;
                        todo.push_back(base | static_cast<dtPolyRef>(p));
                    } else if (under && holes.empty()) {
                        mark[t][p] = 2;
                    }
                }
            }
            // The floor under each place a body stood: the polygon its (x, y) lies in, highest within 3 m under the
            // feet to 1 m over them. Its tile is found by the grid, its height from the detail mesh.
            dtNavMeshQuery query;
            const bool can_ask = dtStatusSucceed(query.init(&nav, 64));
            for (const auto& seed : seeds) {
                if (!can_ask) break;
                const float at[3] = {static_cast<float>(seed[0]), static_cast<float>(seed[2]), static_cast<float>(seed[1])};
                int tx = 0, ty = 0;
                nav.calcTileLoc(at, &tx, &ty);
                const dtMeshTile* here[32];
                const int n = nav.getTilesAt(tx, ty, here, 32);
                dtPolyRef best = 0;
                float best_z = -1e30f;
                for (int k = 0; k < n; ++k) {
                    const dtMeshTile* tile = here[k];
                    const dtPolyRef base = nav.getPolyRefBase(tile);
                    for (int p = 0; p < tile->header->polyCount; ++p) {
                        const dtPoly& poly = tile->polys[p];
                        if (poly.getType() != DT_POLYTYPE_GROUND) continue;
                        float corners[DT_VERTS_PER_POLYGON * 3];
                        for (int v = 0; v < poly.vertCount; ++v) dtVcopy(&corners[v * 3], &tile->verts[poly.verts[v] * 3]);
                        if (!dtPointInPolygon(at, corners, poly.vertCount)) continue;
                        float z = 0;
                        if (dtStatusFailed(query.getPolyHeight(base | static_cast<dtPolyRef>(p), at, &z))) continue;
                        if (z < at[1] - 300.0f || z > at[1] + 100.0f || z <= best_z) continue;
                        best = base | static_cast<dtPolyRef>(p);
                        best_z = z;
                    }
                }
                if (!best) continue;
                unsigned int salt = 0, it = 0, ip = 0;
                nav.decodePolyId(best, salt, it, ip);
                if (it < mark.size() && ip < mark[it].size() && mark[it][ip] != 1) {
                    mark[it][ip] = 1;
                    todo.push_back(best);
                }
            }
            // Every polygon a link leads to from a reached one (links run both ways between walkable floors).
            while (!todo.empty()) {
                const dtPolyRef ref = todo.back();
                todo.pop_back();
                const dtMeshTile* tile = nullptr;
                const dtPoly* poly = nullptr;
                if (dtStatusFailed(nav.getTileAndPolyByRef(ref, &tile, &poly))) continue;
                for (unsigned int l = poly->firstLink; l != DT_NULL_LINK; l = tile->links[l].next) {
                    const dtPolyRef next = tile->links[l].ref;
                    unsigned int salt = 0, it = 0, ip = 0;
                    nav.decodePolyId(next, salt, it, ip);
                    if (it >= mark.size() || ip >= mark[it].size() || mark[it][ip] == 1) continue;
                    mark[it][ip] = 1;
                    todo.push_back(next);
                }
            }
            // The center's own tiles: a floor reached or under the landscape keeps its kind (walk, or water by its
            // area), an island gets no flags.
            for (size_t k = 0; k < center.refs[a].size(); ++k) {
                const dtMeshTile* tile = nav.getTileByRef(center.refs[a][k]);
                if (!tile || !tile->header) continue;
                const int t = static_cast<int>(tile - nav.getTile(0));
                for (int p = 0; p < tile->header->polyCount; ++p) {
                    const dtPoly& poly = tile->polys[p];
                    if (poly.getType() != DT_POLYTYPE_GROUND) continue;
                    const unsigned short flags = mark[t][p] ? aoc::world::nav_area_flags(poly.getArea()) : 0;
                    ++region_polys;
                    if (!flags) {
                        ++region_dropped;
                        double area = 0;
                        for (int v = 2; v < poly.vertCount; ++v) {
                            const float* p0 = &tile->verts[poly.verts[0] * 3];
                            const float* p1 = &tile->verts[poly.verts[v - 1] * 3];
                            const float* p2 = &tile->verts[poly.verts[v] * 3];
                            area += std::abs((p1[0] - p0[0]) * (p2[2] - p0[2]) - (p2[0] - p0[0]) * (p1[2] - p0[2])) / 2;
                        }
                        if (a == 0) dropped_m2 += area / 10000.0;
                    }
                    const size_t at = center.poly_offsets[a][k] + static_cast<size_t>(p) * sizeof(dtPoly) + offsetof(dtPoly, flags);
                    center.pending.emplace_back(at, flags);
                }
            }
            // The region's biggest islands (the Default agent's): its dropped polygons in linked pieces, for the review of
            // which are real places -- a tower top, a wall walk, a cliff path -- to keep and link
            // (2026-10-08). Box, heights and middle in the game's frame (x, y, z up), the landscape under the middle, and a
            // seed: the middle of its biggest polygon, a point on its floor for --seeds (a middle can miss an L-shape).
            if (a == 0) {
                std::vector<char> own(mark.size(), 0);
                for (const auto ref : center.refs[a])
                    if (const dtMeshTile* tile = nav.getTileByRef(ref); tile && tile->header) own[tile - nav.getTile(0)] = 1;
                std::vector<std::vector<char>> seen(mark.size());
                for (size_t t = 0; t < mark.size(); ++t) seen[t].assign(mark[t].size(), 0);
                struct Island {
                    double m2 = 0, x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30, z0 = 1e30, z1 = -1e30, cx = 0, cy = 0, cz = 0;
                    double seed_m2 = 0, seed[3] = {};   // the middle of its biggest polygon: a point on its floor
                    size_t polys = 0;
                };
                std::vector<Island> found;
                for (size_t t0 = 0; t0 < mark.size(); ++t0) {
                    if (!own[t0]) continue;
                    const dtMeshTile* tile0 = nav.getTile(static_cast<int>(t0));
                    for (int p0 = 0; p0 < tile0->header->polyCount; ++p0) {
                        if (mark[t0][p0] || seen[t0][p0] || tile0->polys[p0].getType() != DT_POLYTYPE_GROUND) continue;
                        Island is;
                        std::vector<std::pair<size_t, int>> todo{{t0, p0}};
                        seen[t0][p0] = 1;
                        while (!todo.empty()) {
                            const auto [t, p] = todo.back();
                            todo.pop_back();
                            const dtMeshTile* tile = nav.getTile(static_cast<int>(t));
                            const dtPoly& poly = tile->polys[p];
                            double m2 = 0, sx = 0, sy = 0, sz = 0;
                            for (int v = 0; v < poly.vertCount; ++v) {
                                const float* q = &tile->verts[poly.verts[v] * 3];
                                is.x0 = std::min(is.x0, double(q[0])), is.x1 = std::max(is.x1, double(q[0]));
                                is.y0 = std::min(is.y0, double(q[2])), is.y1 = std::max(is.y1, double(q[2]));
                                is.z0 = std::min(is.z0, double(q[1])), is.z1 = std::max(is.z1, double(q[1]));
                                sx += q[0], sy += q[2], sz += q[1];
                                if (v >= 2) {
                                    const float* p0v = &tile->verts[poly.verts[0] * 3];
                                    const float* p1v = &tile->verts[poly.verts[v - 1] * 3];
                                    m2 += std::abs((p1v[0] - p0v[0]) * (q[2] - p0v[2]) - (q[0] - p0v[0]) * (p1v[2] - p0v[2])) / 2 / 10000.0;
                                }
                            }
                            is.m2 += m2, ++is.polys;
                            if (m2 > is.seed_m2)
                                is.seed_m2 = m2, is.seed[0] = sx / poly.vertCount, is.seed[1] = sy / poly.vertCount,
                                is.seed[2] = sz / poly.vertCount;
                            is.cx += sx / poly.vertCount * m2, is.cy += sy / poly.vertCount * m2, is.cz += sz / poly.vertCount * m2;
                            for (unsigned int l = poly.firstLink; l != DT_NULL_LINK; l = tile->links[l].next) {
                                unsigned int salt = 0, it = 0, ip = 0;
                                nav.decodePolyId(tile->links[l].ref, salt, it, ip);
                                if (it >= mark.size() || !own[it] || ip >= mark[it].size() || mark[it][ip] || seen[it][ip]) continue;
                                seen[it][ip] = 1;
                                todo.emplace_back(it, static_cast<int>(ip));
                            }
                        }
                        if (is.m2 > 0) is.cx /= is.m2, is.cy /= is.m2, is.cz /= is.m2;
                        found.push_back(is);
                    }
                }
                std::sort(found.begin(), found.end(), [](const Island& l, const Island& r) { return l.m2 > r.m2; });
                auto biggest = nlohmann::json::array();
                for (size_t i = 0; i < found.size() && i < 25; ++i) {
                    const auto& is = found[i];
                    const auto ground = terrain.ground(is.cx, is.cy);
                    biggest.push_back({{"m2", std::round(is.m2)}, {"polys", is.polys},
                                       {"box", {std::round(is.x0), std::round(is.y0), std::round(is.x1), std::round(is.y1)}},
                                       {"z", {std::round(is.z0), std::round(is.z1)}},
                                       {"at", {std::round(is.cx), std::round(is.cy), std::round(is.cz)}},
                                       {"seed", {std::round(is.seed[0]), std::round(is.seed[1]), std::round(is.seed[2])}},
                                       {"ground", ground ? nlohmann::json(std::round(*ground)) : nlohmann::json(nullptr)}});
                }
                row["islands"] = biggest;
                row["island_pieces"] = found.size();
            }
        }
        // The file again from disk (Detour has written its links into `bytes`), the flags put in, then over the old one.
        std::ifstream in(center.file, std::ios::binary);
        std::vector<uint8_t> clean((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        in.close();
        for (const auto& [at, flags] : center.pending) std::memcpy(clean.data() + at, &flags, sizeof flags);
        center.pending.clear();
        const auto tmp = fs::path(center.file).concat(".islands.tmp");
        std::ofstream(tmp, std::ios::binary).write(reinterpret_cast<const char*>(clean.data()), static_cast<std::streamsize>(clean.size()));
        std::error_code error;
        fs::rename(tmp, center.file, error);
        if (error) {
            std::fprintf(stderr, "navbuild: islands: %s not written: %s\n", center.id.c_str(), error.message().c_str());
            continue;
        }
        total_dropped += region_dropped;
        total_polys += region_polys;
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        row["polys"] = region_polys;
        row["dropped"] = region_dropped;
        row["dropped_m2_default"] = std::round(dropped_m2);
        row["seconds"] = std::round(seconds);
        std::fprintf(stderr, "navbuild: islands: %s: %zu of %zu polygons are islands (%.0f m2 of the Default floor), %.0f s\n",
                     center.id.c_str(), region_dropped, region_polys, dropped_m2, seconds);
        report.push_back(row);
    }
    if (!report_path.empty())
        std::ofstream(report_path) << nlohmann::json{{"regions", report}, {"polys", total_polys}, {"dropped", total_dropped}}.dump(1) << "\n";
    return 0;
}

// aoc_navbuild --export-recastdemo <set dir | nav.bin> <region id | x y> <out dir> [large] [--tiles <n>]
//   [--polyref 32|64] [--heights <verra-heights.bin>] [--shapes <collision.bin>]
// The server's own tiles for RecastDemo's Tile Mesh sample: <out dir>/all_tiles_navmesh.bin, the file its Load button
// reads (RecastDemo/Source/Sample.cpp loadAll: "MSET", version 1, the tile count, dtNavMeshParams, then each tile as its
// tile ref, its size and its bytes), and <out dir>/Meshes/verra-<name>.obj, the ground under it for its Input Mesh
// list. A square of <n> x <n> tiles (64: 1.56 km for the Default agent) round the region's middle or the point.
// RecastDemo is built with 32-bit polygon references unless RECASTNAVIGATION_DT_POLYREF64 is on: for those each tile's
// links are narrowed (16 bytes a link here, 12 there; addTile fills them in itself), and tile bits plus polygon bits
// must stay within 22 (a dense tile holds under 1024 polygons, so 4096 tiles). Colours: a floor something walks to is
// ground (light blue), water is water (blue), a floor the islands pass dropped is "jump" (yellow). The OBJ is in the tiles' own frame (x, z up,
// y; cm), wound for RecastDemo's y-up, so the two line up: the landscape on its 2 m grid (--heights; the node platforms
// are not in the heights file) and, with --shapes, a tools/pak --collision file's triangles in the square.
static int export_recastdemo(int argc, char** argv) {
    namespace fs = std::filesystem;
    if (argc < 5) {
        std::fprintf(stderr, "usage: aoc_navbuild --export-recastdemo <set dir | nav.bin> <region id | x y> <out dir> [large] "
                             "[--tiles <n>] [--polyref 32|64] [--heights <file>] [--shapes <collision.bin>]\n");
        return 2;
    }
    const fs::path source = argv[2];
    int at = 3;
    std::string name;
    double cx = 0, cy = 0;
    struct File { fs::path path; double rect[4]; };
    std::vector<File> files;
    if (fs::is_directory(source)) {
        std::ifstream index_file(source / "index.json");
        const auto index = nlohmann::json::parse(index_file, nullptr, false);
        if (index.is_discarded() || !index.contains("regions")) {
            std::fprintf(stderr, "%s: no index.json\n", source.string().c_str());
            return 1;
        }
        const std::string id = argv[at];
        for (const auto& r : index["regions"]) {
            const auto rect = r.value("rect", std::vector<double>{});
            if (rect.size() != 4) continue;
            files.push_back({source / r.value("file", std::string()), {rect[0], rect[1], rect[2], rect[3]}});
            if (r.value("id", std::string()) == id) cx = (rect[0] + rect[2]) / 2, cy = (rect[1] + rect[3]) / 2, name = id;
        }
        if (!name.empty()) ++at;
    } else {
        files.push_back({source, {-1e300, -1e300, 1e300, 1e300}});
    }
    if (name.empty()) {
        if (at + 1 >= argc || !std::isdigit(static_cast<unsigned char>(argv[at][argv[at][0] == '-' ? 1 : 0]))) {
            std::fprintf(stderr, "give a region id of the set or a point x y\n");
            return 2;
        }
        cx = std::stod(argv[at]), cy = std::stod(argv[at + 1]);
        at += 2;
        name = std::to_string(std::llround(cx / 100)) + "_" + std::to_string(std::llround(cy / 100));
    }
    if (at >= argc) {
        std::fprintf(stderr, "give an out dir\n");
        return 2;
    }
    const fs::path out_dir = argv[at++];
    int agent = 0, side = 64, polyref = 32;
    std::string heights_path, shapes_path;
    for (int i = at; i < argc; ++i) {
        if (!std::strcmp(argv[i], "large")) agent = 1;
        else if (!std::strcmp(argv[i], "--tiles") && i + 1 < argc) side = std::max(1, std::stoi(argv[++i]));
        else if (!std::strcmp(argv[i], "--polyref") && i + 1 < argc) polyref = std::stoi(argv[++i]);
        else if (!std::strcmp(argv[i], "--heights") && i + 1 < argc) heights_path = argv[++i];
        else if (!std::strcmp(argv[i], "--shapes") && i + 1 < argc) shapes_path = argv[++i];
    }
    if (polyref != 32 && polyref != 64) {
        std::fprintf(stderr, "--polyref is 32 or 64\n");
        return 2;
    }

    // Each tile of the agent in a file, as (version, its params, its bytes): world/nav_mesh.cpp's layout.
    constexpr size_t kAgentHeader = 16 + 12 + 12 + 4 + 4 + 4 + 4 + 4;   // AgentHeader as written
    constexpr size_t kNarrowLink = 12;                                  // sizeof(dtLink) with 32-bit references
    struct Params { float orig[3]; float tile_w, tile_h; };
    auto each_tile = [&](const fs::path& path, const std::function<void(uint32_t, const Params&, const unsigned char*, uint32_t)>& use) {
        std::ifstream in(path, std::ios::binary);
        std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        uint32_t version = 0, count_agents = 0;
        if (bytes.size() < 16 || std::memcmp(bytes.data(), aoc::world::NavMesh::kMagic, 8) != 0) return;
        std::memcpy(&version, bytes.data() + 8, 4);
        std::memcpy(&count_agents, bytes.data() + 12, 4);
        if (version != 1 && version != 2) return;
        size_t pos = 16;
        for (uint32_t a = 0; a < count_agents && pos + kAgentHeader <= bytes.size(); ++a) {
            Params params{};
            uint32_t count = 0;
            std::memcpy(params.orig, bytes.data() + pos + 28, 12);
            std::memcpy(&params.tile_w, bytes.data() + pos + 40, 4);
            std::memcpy(&params.tile_h, bytes.data() + pos + 44, 4);
            std::memcpy(&count, bytes.data() + pos + 56, 4);
            pos += kAgentHeader;
            for (uint32_t t = 0; t < count && pos + 4 <= bytes.size(); ++t) {
                uint32_t size = 0;
                std::memcpy(&size, bytes.data() + pos, 4);
                pos += 4;
                if (pos + size > bytes.size()) return;
                if (static_cast<int>(a) == agent && size >= sizeof(dtMeshHeader)) use(version, params, bytes.data() + pos, size);
                pos += size;
            }
        }
    };
    // The square, from the params of the file holding its middle.
    std::optional<Params> grid;
    for (const auto& f : files) {
        if (grid || cx < f.rect[0] || cx >= f.rect[2] || cy < f.rect[1] || cy >= f.rect[3]) continue;
        each_tile(f.path, [&](uint32_t, const Params& p, const unsigned char*, uint32_t) { if (!grid) grid = p; });
    }
    if (!grid) {
        std::fprintf(stderr, "no %s tiles round (%.0f, %.0f)\n", agent ? "Large" : "Default", cx, cy);
        return 1;
    }
    const int tx0 = static_cast<int>(std::floor((cx - grid->orig[0]) / grid->tile_w)) - side / 2;
    const int ty0 = static_cast<int>(std::floor((cy - grid->orig[2]) / grid->tile_h)) - side / 2;
    const double x0 = grid->orig[0] + tx0 * static_cast<double>(grid->tile_w), y0 = grid->orig[2] + ty0 * static_cast<double>(grid->tile_h);
    const double x1 = x0 + side * static_cast<double>(grid->tile_w), y1 = y0 + side * static_cast<double>(grid->tile_h);
    std::vector<std::vector<unsigned char>> tiles;
    for (const auto& f : files) {
        if (f.rect[2] < x0 - 1 || f.rect[0] > x1 + 1 || f.rect[3] < y0 - 1 || f.rect[1] > y1 + 1) continue;
        each_tile(f.path, [&](uint32_t version, const Params&, const unsigned char* data, uint32_t size) {
            dtMeshHeader h;
            std::memcpy(&h, data, sizeof h);
            if (h.x < tx0 || h.x >= tx0 + side || h.y < ty0 || h.y >= ty0 + side) return;
            const size_t head = dtAlign4(sizeof(dtMeshHeader)) + dtAlign4(sizeof(float) * 3 * h.vertCount) +
                                dtAlign4(sizeof(dtPoly) * h.polyCount);
            const size_t old_links = dtAlign4((version == 1 ? kNarrowLink : sizeof(dtLink)) * h.maxLinkCount);
            const size_t new_links = dtAlign4((polyref == 32 ? kNarrowLink : sizeof(dtLink)) * h.maxLinkCount);
            if (head + old_links > size) return;
            std::vector<unsigned char> tile(head + new_links + (size - head - old_links), 0);
            std::memcpy(tile.data(), data, head);
            std::memcpy(tile.data() + head + new_links, data + head + old_links, size - head - old_links);
            // Islands (no flags) in yellow, water in RecastDemo's water blue, every other floor as ground.
            auto* polys = reinterpret_cast<dtPoly*>(tile.data() + dtAlign4(sizeof(dtMeshHeader)) +
                                                    dtAlign4(sizeof(float) * 3 * h.vertCount));
            for (int p = 0; p < h.polyCount; ++p)
                if (polys[p].getType() == DT_POLYTYPE_GROUND)
                    polys[p].setArea(!polys[p].flags ? 5 : polys[p].flags & aoc::world::NavMesh::kFlagWater ? 1 : 0);
            tiles.push_back(std::move(tile));
        });
    }
    if (tiles.empty()) {
        std::fprintf(stderr, "no tiles in (%.0f, %.0f)-(%.0f, %.0f)\n", x0, y0, x1, y1);
        return 1;
    }
    int most_polys = 1;
    for (const auto& t : tiles) {
        dtMeshHeader h;
        std::memcpy(&h, t.data(), sizeof h);
        most_polys = std::max(most_polys, h.polyCount);
    }
    const unsigned int max_tiles = dtNextPow2(static_cast<unsigned int>(tiles.size()));
    const unsigned int max_polys = dtNextPow2(static_cast<unsigned int>(most_polys));
    const unsigned int tile_bits = dtIlog2(max_tiles), poly_bits = dtIlog2(max_polys);
    if (polyref == 32 && tile_bits + poly_bits > 22) {
        std::fprintf(stderr, "%zu tiles of up to %d polygons need %u bits; a 32-bit RecastDemo has 22: give fewer --tiles "
                             "(or build RecastDemo with RECASTNAVIGATION_DT_POLYREF64=ON and pass --polyref 64)\n",
                     tiles.size(), most_polys, tile_bits + poly_bits);
        return 1;
    }
    std::error_code error;
    fs::create_directories(out_dir / "Meshes", error);
    const fs::path bin_path = out_dir / "all_tiles_navmesh.bin";
    std::ofstream out(bin_path, std::ios::binary);
    const int32_t magic = 'M' << 24 | 'S' << 16 | 'E' << 8 | 'T', set_version = 1, count = static_cast<int32_t>(tiles.size());
    out.write(reinterpret_cast<const char*>(&magic), 4);
    out.write(reinterpret_cast<const char*>(&set_version), 4);
    out.write(reinterpret_cast<const char*>(&count), 4);
    dtNavMeshParams params{};
    dtVcopy(params.orig, grid->orig);
    params.tileWidth = grid->tile_w, params.tileHeight = grid->tile_h;
    params.maxTiles = static_cast<int>(max_tiles), params.maxPolys = static_cast<int>(max_polys);
    out.write(reinterpret_cast<const char*>(&params), sizeof params);
    for (size_t i = 0; i < tiles.size(); ++i) {
        const int32_t size = static_cast<int32_t>(tiles[i].size());
        if (polyref == 32) {
            const uint32_t ref = (1u << (poly_bits + tile_bits)) | (static_cast<uint32_t>(i) << poly_bits);   // salt 1
            out.write(reinterpret_cast<const char*>(&ref), 4);
            out.write(reinterpret_cast<const char*>(&size), 4);
        } else {
            const uint64_t ref = (uint64_t{1} << 48) | (static_cast<uint64_t>(i) << 20);   // DT_POLYREF64: 16/28/20 bits
            const int32_t pad = 0;
            out.write(reinterpret_cast<const char*>(&ref), 8);
            out.write(reinterpret_cast<const char*>(&size), 4);
            out.write(reinterpret_cast<const char*>(&pad), 4);
        }
        out.write(reinterpret_cast<const char*>(tiles[i].data()), size);
    }
    out.close();

    // The ground: (x, z, y) in cm, each face wound for y-up (swapping y and z turns the game's winding round).
    const fs::path obj_path = out_dir / "Meshes" / ("verra-" + name + ".obj");
    std::FILE* obj = std::fopen(obj_path.string().c_str(), "w");
    if (!obj) {
        std::fprintf(stderr, "cannot write %s\n", obj_path.string().c_str());
        return 1;
    }
    std::fprintf(obj, "# aoc_navbuild --export-recastdemo %s: (%.0f, %.0f)-(%.0f, %.0f), cm, y up\n", name.c_str(), x0, y0, x1, y1);
    size_t next = 1, faces = 0;
    if (!heights_path.empty()) {
        const auto terrain = aoc::world::TerrainHeights::load(heights_path);
        if (terrain.empty()) {
            std::fprintf(stderr, "%s holds no landscape (%s); no ground in the OBJ\n", heights_path.c_str(), terrain.problem().c_str());
        } else {
            const double step = 200.0;
            const int nx = static_cast<int>((x1 - x0) / step) + 1, ny = static_cast<int>((y1 - y0) / step) + 1;
            std::vector<size_t> idx(static_cast<size_t>(nx) * ny, 0);
            for (int j = 0; j < ny; ++j)
                for (int i = 0; i < nx; ++i) {
                    const double x = x0 + i * step, y = y0 + j * step;
                    if (const auto z = terrain.ground(x, y)) {
                        std::fprintf(obj, "v %.1f %.1f %.1f\n", x, *z, y);
                        idx[static_cast<size_t>(j) * nx + i] = next++;
                    }
                }
            for (int j = 0; j + 1 < ny; ++j)
                for (int i = 0; i + 1 < nx; ++i) {
                    const size_t a = idx[static_cast<size_t>(j) * nx + i], b = idx[static_cast<size_t>(j) * nx + i + 1];
                    const size_t c = idx[static_cast<size_t>(j + 1) * nx + i + 1], d = idx[static_cast<size_t>(j + 1) * nx + i];
                    if (a && b && c) std::fprintf(obj, "f %zu %zu %zu\n", a, c, b), ++faces;
                    if (a && c && d) std::fprintf(obj, "f %zu %zu %zu\n", a, d, c), ++faces;
                }
        }
    }
    if (!shapes_path.empty()) {
        std::ifstream sin(shapes_path, std::ios::binary);
        std::vector<char> raw((std::istreambuf_iterator<char>(sin)), std::istreambuf_iterator<char>());
        uint32_t version = 0, nverts = 0, ntris = 0;
        if (raw.size() >= 52 && std::memcmp(raw.data(), "AOCCOLL1", 8) == 0) {
            std::memcpy(&version, raw.data() + 8, 4);
            std::memcpy(&nverts, raw.data() + 44, 4);
            std::memcpy(&ntris, raw.data() + 48, 4);
        }
        if (version < 2 || raw.size() < 52 + size_t{nverts} * 12 + size_t{ntris} * 12) {
            std::fprintf(stderr, "%s: not a version 2 tools/pak --collision file; no shapes in the OBJ\n", shapes_path.c_str());
        } else {
            std::vector<float> v(size_t{nverts} * 3);
            std::vector<uint32_t> t(size_t{ntris} * 3);
            std::memcpy(v.data(), raw.data() + 52, v.size() * 4);
            std::memcpy(t.data(), raw.data() + 52 + size_t{nverts} * 12, t.size() * 4);
            std::vector<size_t> idx(nverts, 0);
            for (uint32_t k = 0; k < ntris; ++k) {
                const uint32_t c[3] = {t[k * 3], t[k * 3 + 1], t[k * 3 + 2]};
                bool inside = false;
                for (const auto q : c)
                    inside = inside || (v[q * 3] >= x0 && v[q * 3] <= x1 && v[q * 3 + 1] >= y0 && v[q * 3 + 1] <= y1);
                if (!inside) continue;
                for (const auto q : c)
                    if (!idx[q]) {
                        std::fprintf(obj, "v %.1f %.1f %.1f\n", v[q * 3], v[q * 3 + 2], v[q * 3 + 1]);
                        idx[q] = next++;
                    }
                std::fprintf(obj, "f %zu %zu %zu\n", idx[c[0]], idx[c[2]], idx[c[1]]);
                ++faces;
            }
        }
    }
    std::fclose(obj);
    std::fprintf(stderr, "navbuild: recastdemo %s: %zu %s tiles (%d x %d, up to %d polygons a tile, %d-bit references) -> %s; "
                         "%zu faces -> %s\n", name.c_str(), tiles.size(), agent ? "Large" : "Default", side, side, most_polys,
                 polyref, bin_path.string().c_str(), faces, obj_path.string().c_str());
    return 0;
}

// A tools/pak --collision file: its triangles (world cm), its rectangle and, with `sources`, the shape each triangle
// came from (version 2: a source index a triangle, named in <file>.json's "sources").
struct CollisionFile {
    aoc::world::NavSoup soup;
    double rect[4] = {};
    std::vector<uint32_t> source;
    std::vector<std::string> names;
};

static bool read_collision_v2(const char* path, CollisionFile& out, bool sources, const double* rect_override,
                              double pad_cm) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) {
        std::fprintf(stderr, "cannot open %s\n", path);
        return false;
    }
    const auto file_size = static_cast<uint64_t>(in.tellg());
    in.seekg(0);
    auto rd = [&](auto& v) -> bool {
        in.read(reinterpret_cast<char*>(&v), sizeof(v));
        return static_cast<bool>(in);
    };
    char magic[8] = {};
    uint32_t version = 0, mesh_count = 0, tile_count = 0, hdr_flags = 0;
    double tile_size = 0;
    double region[4] = {};
    uint64_t mesh_table = 0, tile_table = 0, names_at = 0, names_bytes = 0;
    in.read(magic, 8);
    if (!rd(version) || !rd(mesh_count) || !rd(tile_count) || !rd(hdr_flags) || !rd(tile_size)) return false;
    for (double& v : region)
        if (!rd(v)) return false;
    if (!rd(mesh_table) || !rd(tile_table) || !rd(names_at) || !rd(names_bytes) ||
        std::memcmp(magic, "AOCCOLL2", 8) != 0 || version != 1) {
        std::fprintf(stderr, "%s is not an AOCCOLL2 v1 collision file\n", path);
        return false;
    }
    if (rect_override) {
        for (int i = 0; i < 4; ++i) out.rect[i] = rect_override[i];
    } else if ((hdr_flags & 1u) != 0) {
        for (int i = 0; i < 4; ++i) out.rect[i] = region[i];
    } else {
        std::fprintf(stderr, "%s covers the full map: pass --rect <x0> <y0> <x1> <y1>\n", path);
        return false;
    }

    struct MeshInfo {
        uint64_t offset = 0;
        uint32_t verts = 0, tris = 0, flags = 0;
        float lo[3] = {}, hi[3] = {};
    };
    struct TileInfo {
        int32_t tx = 0, ty = 0;
        uint64_t offset = 0;
        uint32_t count = 0;
        float lo[3] = {}, hi[3] = {};
    };
    std::vector<MeshInfo> meshes(mesh_count);
    in.seekg(static_cast<std::streamoff>(mesh_table));
    for (auto& m : meshes) {
        uint32_t reserved = 0;
        if (!rd(m.offset) || !rd(m.verts) || !rd(m.tris)) return false;
        for (float& v : m.lo)
            if (!rd(v)) return false;
        for (float& v : m.hi)
            if (!rd(v)) return false;
        if (!rd(m.flags) || !rd(reserved)) return false;
    }
    std::vector<TileInfo> tiles(tile_count);
    in.seekg(static_cast<std::streamoff>(tile_table));
    for (auto& t : tiles) {
        uint32_t reserved = 0;
        if (!rd(t.tx) || !rd(t.ty) || !rd(t.offset) || !rd(t.count) || !rd(reserved)) return false;
        for (float& v : t.lo)
            if (!rd(v)) return false;
        for (float& v : t.hi)
            if (!rd(v)) return false;
    }
    if (sources && names_bytes > 0 && names_at + names_bytes <= file_size) {
        std::string names(static_cast<size_t>(names_bytes), '\0');
        in.seekg(static_cast<std::streamoff>(names_at));
        in.read(names.data(), static_cast<std::streamsize>(names_bytes));
        out.names.reserve(mesh_count);
        for (uint64_t at = 0; at + 2 <= names_bytes && out.names.size() < mesh_count;) {
            uint16_t len = 0;
            std::memcpy(&len, names.data() + at, 2);
            if (at + 2 + len > names_bytes) break;
            out.names.emplace_back(names.data() + at + 2, len);
            at += 2 + len;
        }
    }

    const double bx0 = out.rect[0] - pad_cm, by0 = out.rect[1] - pad_cm;
    const double bx1 = out.rect[2] + pad_cm, by1 = out.rect[3] + pad_cm;

    struct DecodedMesh {
        bool loaded = false;
        std::vector<float> v;
        std::vector<uint32_t> idx;
    };
    std::vector<DecodedMesh> cache(mesh_count);
    auto decode_mesh = [&](uint32_t id) -> const DecodedMesh* {
        if (id >= mesh_count) return nullptr;
        auto& dm = cache[id];
        if (dm.loaded) return &dm;
        dm.loaded = true;
        const auto& info = meshes[id];
        const bool wide = (info.flags & 1u) != 0;
        std::vector<uint16_t> q(size_t{info.verts} * 3);
        in.clear();
        in.seekg(static_cast<std::streamoff>(info.offset));
        in.read(reinterpret_cast<char*>(q.data()), static_cast<std::streamsize>(q.size() * sizeof(uint16_t)));
        dm.idx.resize(size_t{info.tris} * 3);
        if (wide) {
            in.read(reinterpret_cast<char*>(dm.idx.data()),
                    static_cast<std::streamsize>(dm.idx.size() * sizeof(uint32_t)));
        } else {
            std::vector<uint16_t> narrow(dm.idx.size());
            in.read(reinterpret_cast<char*>(narrow.data()),
                    static_cast<std::streamsize>(narrow.size() * sizeof(uint16_t)));
            std::copy(narrow.begin(), narrow.end(), dm.idx.begin());
        }
        if (!in) {
            dm.v.clear();
            dm.idx.clear();
            return &dm;
        }
        dm.v.resize(q.size());
        for (size_t i = 0; i < q.size(); ++i) {
            const int a = static_cast<int>(i % 3);
            dm.v[i] = static_cast<float>(info.lo[a] + q[i] * ((double(info.hi[a]) - info.lo[a]) / 65535.0));
        }
        return &dm;
    };

    for (const auto& tile : tiles) {
        const double ox = tile.tx * tile_size, oy = tile.ty * tile_size;
        if (ox + tile.hi[0] < bx0 || ox + tile.lo[0] > bx1 || oy + tile.hi[1] < by0 || oy + tile.lo[1] > by1)
            continue;
        struct RawPlacement {
            uint32_t mesh = 0, flags = 0;
            float m[12] = {};
        };
        std::vector<RawPlacement> pls(tile.count);
        in.clear();
        in.seekg(static_cast<std::streamoff>(tile.offset));
        for (uint32_t i = 0; i < tile.count; ++i) {
            if (!rd(pls[i].mesh) || !rd(pls[i].flags)) return false;
            for (float& f : pls[i].m)
                if (!rd(f)) return false;
        }
        for (const auto& p : pls) {
            if ((p.flags & aoc::world::StructureCollision::kNavRelevant) == 0 ||
                (p.flags & aoc::world::StructureCollision::kNullArea) != 0 || p.mesh >= mesh_count)
                continue;
            const auto& mi = meshes[p.mesh];
            // Quick world-XY bounds check for this placement before unpacking triangles.
            double wlo[2] = {1e300, 1e300}, whi[2] = {-1e300, -1e300};
            for (int c = 0; c < 8; ++c) {
                const double lx = (c & 1) ? mi.hi[0] : mi.lo[0];
                const double ly = (c & 2) ? mi.hi[1] : mi.lo[1];
                const double lz = (c & 4) ? mi.hi[2] : mi.lo[2];
                const double wx = ox + p.m[0] * lx + p.m[1] * ly + p.m[2] * lz + p.m[3];
                const double wy = oy + p.m[4] * lx + p.m[5] * ly + p.m[6] * lz + p.m[7];
                wlo[0] = std::min(wlo[0], wx);
                wlo[1] = std::min(wlo[1], wy);
                whi[0] = std::max(whi[0], wx);
                whi[1] = std::max(whi[1], wy);
            }
            if (whi[0] < bx0 || wlo[0] > bx1 || whi[1] < by0 || wlo[1] > by1) continue;
            const auto* dm = decode_mesh(p.mesh);
            if (!dm || dm->v.empty() || dm->idx.empty()) continue;
            const double det =
                double(p.m[0]) * (double(p.m[5]) * p.m[10] - double(p.m[6]) * p.m[9]) -
                double(p.m[1]) * (double(p.m[4]) * p.m[10] - double(p.m[6]) * p.m[8]) +
                double(p.m[2]) * (double(p.m[4]) * p.m[9] - double(p.m[5]) * p.m[8]);
            const bool flip = det < 0.0;
            const auto base = static_cast<uint32_t>(out.soup.verts.size() / 3);
            const size_t nv = dm->v.size() / 3;
            for (size_t vi = 0; vi < nv; ++vi) {
                const double lx = dm->v[vi * 3], ly = dm->v[vi * 3 + 1], lz = dm->v[vi * 3 + 2];
                out.soup.verts.push_back(static_cast<float>(ox + p.m[0] * lx + p.m[1] * ly + p.m[2] * lz + p.m[3]));
                out.soup.verts.push_back(static_cast<float>(oy + p.m[4] * lx + p.m[5] * ly + p.m[6] * lz + p.m[7]));
                out.soup.verts.push_back(static_cast<float>(p.m[8] * lx + p.m[9] * ly + p.m[10] * lz + p.m[11]));
            }
            const size_t nt = dm->idx.size() / 3;
            for (size_t ti = 0; ti < nt; ++ti) {
                const uint32_t i0 = base + dm->idx[ti * 3];
                const uint32_t i1 = base + dm->idx[ti * 3 + (flip ? 2 : 1)];
                const uint32_t i2 = base + dm->idx[ti * 3 + (flip ? 1 : 2)];
                out.soup.tris.push_back(i0);
                out.soup.tris.push_back(i1);
                out.soup.tris.push_back(i2);
                if (sources) out.source.push_back(p.mesh);
            }
        }
    }
    return true;
}

static bool read_collision(const char* path, CollisionFile& out, bool sources, const double* rect_override = nullptr,
                           double pad_cm = 2000.0) {
    {
        std::ifstream peek(path, std::ios::binary);
        char magic[8] = {};
        if (peek.read(magic, 8) && std::memcmp(magic, "AOCCOLL2", 8) == 0)
            return read_collision_v2(path, out, sources, rect_override, pad_cm);
    }
    std::ifstream in(path, std::ios::binary);
    std::vector<char> raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (raw.size() < 52 || std::memcmp(raw.data(), "AOCCOLL1", 8) != 0) {
        std::fprintf(stderr, "%s is not a tools/pak --collision file\n", path);
        return false;
    }
    uint32_t version = 0, nverts = 0, ntris = 0;
    std::memcpy(&version, raw.data() + 8, 4);
    std::memcpy(out.rect, raw.data() + 12, sizeof(out.rect));
    std::memcpy(&nverts, raw.data() + 44, 4);
    std::memcpy(&ntris, raw.data() + 48, 4);
    if (raw.size() < 52 + size_t{nverts} * 12 + size_t{ntris} * 12) {
        std::fprintf(stderr, "%s is cut short\n", path);
        return false;
    }
    auto& soup = out.soup;
    soup.verts.resize(size_t{nverts} * 3);
    std::memcpy(soup.verts.data(), raw.data() + 52, soup.verts.size() * 4);
    // Version 2 keeps world cm; version 1 kept x, y from the rectangle's corner.
    for (size_t i = 0; version < 2 && i < soup.verts.size(); i += 3) {
        soup.verts[i] = static_cast<float>(soup.verts[i] + out.rect[0]);
        soup.verts[i + 1] = static_cast<float>(soup.verts[i + 1] + out.rect[1]);
    }
    soup.tris.resize(size_t{ntris} * 3);
    const size_t tris_at = 52 + size_t{nverts} * 12;
    std::memcpy(soup.tris.data(), raw.data() + tris_at, soup.tris.size() * 4);
    if (sources && version >= 2 && raw.size() >= tris_at + size_t{ntris} * 16) {
        out.source.resize(ntris);
        std::memcpy(out.source.data(), raw.data() + tris_at + size_t{ntris} * 12, size_t{ntris} * 4);
        std::ifstream summary(std::string(path) + ".json");
        const auto doc = nlohmann::json::parse(summary, nullptr, false);
        if (!doc.is_discarded() && doc.contains("sources")) out.names = doc["sources"].get<std::vector<std::string>>();
    }
    return true;
}

// aoc_navbuild --probe <collision.bin> <verra-heights.bin> <points.txt> [--span <cm>]: what stands under and over each
// point ("x y z" a line, world cm) in the shapes, for sorting the places the navmesh misses
// (2026-10-08). One JSON line a point: {"x", "y", "z", "ground": the landscape's height or null, "surfaces": [[z, up,
// shape], ...]}: every shape triangle the vertical line through (x, y) crosses within `span` (default 30 m) of z,
// lowest first; `up` is its normal's z (1 a floor facing up, -1 a ceiling), the shape its mesh's name.
static int probe(int argc, char** argv) {
    CollisionFile coll;
    if (!read_collision(argv[2], coll, true)) return 1;
    const auto terrain = aoc::world::TerrainHeights::load(argv[3]);
    double span = 3000;
    aoc::world::TerrainHoles holes;
    for (int i = 5; i + 1 < argc; ++i)
        if (!std::strcmp(argv[i], "--span")) span = std::stod(argv[++i]);
        else if (!std::strcmp(argv[i], "--holes")) holes = aoc::world::TerrainHoles::load(argv[++i]);
    std::vector<std::array<double, 3>> points;
    {
        std::ifstream in(argv[4]);
        for (std::array<double, 3> p{}; in >> p[0] >> p[1] >> p[2];) points.push_back(p);
    }
    constexpr double kCell = 100;
    std::map<std::pair<int64_t, int64_t>, std::vector<size_t>> cells;
    auto key = [&](double x, double y) {
        return std::pair{static_cast<int64_t>(std::floor(x / kCell)), static_cast<int64_t>(std::floor(y / kCell))};
    };
    for (size_t i = 0; i < points.size(); ++i) cells[key(points[i][0], points[i][1])].push_back(i);
    std::vector<std::vector<std::tuple<double, double, uint32_t>>> hits(points.size());
    const auto& v = coll.soup.verts;
    const auto& t = coll.soup.tris;
    for (size_t k = 0; k + 2 < t.size(); k += 3) {
        const float *a = &v[t[k] * 3], *b = &v[t[k + 1] * 3], *c = &v[t[k + 2] * 3];
        const auto lo = key(std::min({a[0], b[0], c[0]}), std::min({a[1], b[1], c[1]}));
        const auto hi = key(std::max({a[0], b[0], c[0]}), std::max({a[1], b[1], c[1]}));
        // A triangle over many cells: only the cells holding a point are asked.
        const bool wide = (hi.first - lo.first + 1) * (hi.second - lo.second + 1) > static_cast<int64_t>(cells.size());
        auto test = [&](size_t i) {
            const double x = points[i][0], y = points[i][1];
            const double d = (b[1] - c[1]) * (a[0] - c[0]) + (c[0] - b[0]) * (a[1] - c[1]);
            if (std::abs(d) < 1e-9) return;
            const double u = ((b[1] - c[1]) * (x - c[0]) + (c[0] - b[0]) * (y - c[1])) / d;
            const double w = ((c[1] - a[1]) * (x - c[0]) + (a[0] - c[0]) * (y - c[1])) / d;
            if (u < 0 || w < 0 || u + w > 1) return;
            const double z = u * a[2] + w * b[2] + (1 - u - w) * c[2];
            if (std::abs(z - points[i][2]) > span) return;
            const double ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
            const double vx = c[0] - a[0], vy = c[1] - a[1], vz = c[2] - a[2];
            const double nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
            const double len = std::sqrt(nx * nx + ny * ny + nz * nz);
            hits[i].emplace_back(z, len > 0 ? nz / len : 0, k / 3 < coll.source.size() ? coll.source[k / 3] : UINT32_MAX);
        };
        if (wide) {
            for (const auto& [cell, ids] : cells)
                if (cell.first >= lo.first && cell.first <= hi.first && cell.second >= lo.second && cell.second <= hi.second)
                    for (const size_t i : ids) test(i);
            continue;
        }
        for (int64_t cx = lo.first; cx <= hi.first; ++cx)
            for (int64_t cy = lo.second; cy <= hi.second; ++cy)
                if (const auto it = cells.find({cx, cy}); it != cells.end())
                    for (const size_t i : it->second) test(i);
    }
    for (size_t i = 0; i < points.size(); ++i) {
        std::sort(hits[i].begin(), hits[i].end());
        auto surfaces = nlohmann::json::array();
        for (const auto& [z, up, src] : hits[i])
            surfaces.push_back({std::round(z * 10) / 10, std::round(up * 100) / 100,
                                src < coll.names.size() ? coll.names[src] : std::string("?")});
        // No landscape where it is cut away.
        const auto ground = terrain.empty() || holes.hole(points[i][0], points[i][1])
                                ? std::nullopt
                                : terrain.ground(points[i][0], points[i][1]);
        const nlohmann::json row = {{"x", points[i][0]}, {"y", points[i][1]}, {"z", points[i][2]},
                                    {"ground", ground ? nlohmann::json(std::round(*ground * 10) / 10) : nlohmann::json(nullptr)},
                                    {"surfaces", surfaces}};
        std::fputs((row.dump() + "\n").c_str(), stdout);
    }
    return 0;
}

int main(int argc, char** argv) {
    if (argc >= 3 && (!std::strcmp(argv[1], "--path") || !std::strcmp(argv[1], "--floor"))) return query(argc, argv);
    if (argc >= 4 && !std::strcmp(argv[1], "--export")) return export_polygons(argc, argv);
    if (argc >= 5 && !std::strcmp(argv[1], "--export-obj")) return export_obj(argc, argv);
    if (argc >= 3 && !std::strcmp(argv[1], "--batch")) return batch(argc, argv);
    if (argc >= 3 && !std::strcmp(argv[1], "--bench-paths")) return bench_paths(argc, argv);
    if (argc >= 4 && !std::strcmp(argv[1], "--tiles")) return tiles_report(argc, argv);
    if (argc >= 4 && !std::strcmp(argv[1], "--seams")) return seams(argc, argv);
    if (argc >= 4 && !std::strcmp(argv[1], "--islands")) return islands(argc, argv);
    if (argc >= 5 && !std::strcmp(argv[1], "--export-recastdemo")) return export_recastdemo(argc, argv);
    if (argc >= 5 && !std::strcmp(argv[1], "--probe")) return probe(argc, argv);
    if (argc < 4) {
        std::fprintf(stderr, "usage: aoc_navbuild <collision.bin> <verra-heights.bin> <out nav.bin> [--tile <cells>] "
                             "[--threads <n>] [--grid <origin x> <origin y>] [--rect <x0> <y0> <x1> <y1>] "
                             "[--report <out.json>] [--water <water.json>] [--holes <verra-holes.bin>] "
                             "[--secondary-landscapes <verra-secondary-landscapes.bin>] "
                             "[--platforms <node-platform-heights.bin> <city-nodes.json> <node-platforms.json>]\n");
        return 2;
    }
    int tile_cells = 128;
    int threads = static_cast<int>(std::thread::hardware_concurrency());
    std::optional<aoc::world::NavGrid> grid;
    std::optional<std::array<double, 4>> rect_override;
    std::string report_path, water_path, holes_path, secondary_path, links_path;
    std::string plat_heights_path, plat_nodes_path, plat_layouts_path;
    std::vector<std::string> extra_collisions;
    for (int i = 4; i + 1 < argc; ++i) {
        if (!std::strcmp(argv[i], "--tile")) {
            tile_cells = std::stoi(argv[++i]);
        } else if (!std::strcmp(argv[i], "--threads")) {
            threads = std::stoi(argv[++i]);
        } else if (!std::strcmp(argv[i], "--report")) {
            report_path = argv[++i];
        } else if (!std::strcmp(argv[i], "--water")) {
            water_path = argv[++i];
        } else if (!std::strcmp(argv[i], "--holes")) {
            holes_path = argv[++i];
        } else if (!std::strcmp(argv[i], "--secondary-landscapes")) {
            secondary_path = argv[++i];
        } else if (!std::strcmp(argv[i], "--extra-collision")) {
            extra_collisions.push_back(argv[++i]);
        } else if (!std::strcmp(argv[i], "--links")) {
            links_path = argv[++i];
        } else if (!std::strcmp(argv[i], "--platforms") && i + 3 < argc) {
            plat_heights_path = argv[i + 1];
            plat_nodes_path = argv[i + 2];
            plat_layouts_path = argv[i + 3];
            i += 3;
        } else if (!std::strcmp(argv[i], "--grid") && i + 2 < argc) {
            grid = aoc::world::NavGrid{std::stod(argv[i + 1]), std::stod(argv[i + 2])};
            i += 2;
        } else if (!std::strcmp(argv[i], "--rect") && i + 4 < argc) {
            rect_override = std::array<double, 4>{std::stod(argv[i + 1]), std::stod(argv[i + 2]),
                                                  std::stod(argv[i + 3]), std::stod(argv[i + 4])};
            i += 4;
        }
    }
    const auto started = std::chrono::steady_clock::now();
    CollisionFile coll;
    if (!read_collision(argv[1], coll, false, rect_override ? rect_override->data() : nullptr)) return 1;
    for (const auto& extra : extra_collisions) {
        if (!read_collision(extra.c_str(), coll, false, coll.rect)) return 1;
    }
    aoc::world::NavSoup& soup = coll.soup;
    const double* rect = coll.rect;

    const auto terrain = aoc::world::TerrainHeights::load(argv[2]);
    if (terrain.empty()) {
        std::fprintf(stderr, "%s holds no landscape (%s)\n", argv[2], terrain.problem().c_str());
        return 1;
    }
    const size_t shapes = soup.tris.size() / 3;
    // A region's tiles reach a border's width past its edge (tools/pak keeps shapes 20 m past it): the landscape too.
    const double margin = grid ? 2000.0 : 0.0;
    aoc::world::TerrainHoles holes;
    if (!holes_path.empty()) {
        holes = aoc::world::TerrainHoles::load(holes_path);
        if (!holes.problem().empty()) {
            std::fprintf(stderr, "%s\n", holes.problem().c_str());
            return 1;
        }
        std::fprintf(stderr, "navbuild: %zu landscape components with holes\n", holes.components());
    }
    aoc::world::append_terrain(soup, terrain, rect[0] - margin, rect[1] - margin, rect[2] + margin, rect[3] + margin,
                               200.0, &holes);
    if (!secondary_path.empty()) {
        const auto secondary = aoc::world::SecondaryLandscapes::load(secondary_path);
        if (!secondary.problem().empty()) {
            std::fprintf(stderr, "%s\n", secondary.problem().c_str());
            return 1;
        }
        aoc::world::append_secondary_landscapes(soup, secondary, rect[0] - margin, rect[1] - margin, rect[2] + margin,
                                                rect[3] + margin);
    }
    if (!plat_heights_path.empty()) {
        auto ph = aoc::world::PlatformHeights::load(plat_heights_path);
        if (ph.empty()) {
            std::fprintf(stderr, "%s: %s\n", plat_heights_path.c_str(), ph.problem().c_str());
            return 1;
        }
        const auto catalog = aoc::world::CityNodeCatalog::load(plat_nodes_path);
        std::string problem;
        auto platforms = aoc::world::load_node_platforms(catalog, plat_layouts_path, problem);
        if (!problem.empty()) {
            std::fprintf(stderr, "%s: %s\n", plat_layouts_path.c_str(), problem.c_str());
            return 1;
        }
        platforms.use_heights(std::move(ph));
        const size_t before = soup.tris.size() / 3;
        aoc::world::append_platform_heights(soup, platforms, rect[0] - margin, rect[1] - margin, rect[2] + margin,
                                            rect[3] + margin, 200.0);
        if (soup.tris.size() / 3 > before)
            std::fprintf(stderr, "navbuild: +%zu node-platform triangles\n", soup.tris.size() / 3 - before);
    }
    std::fprintf(stderr, "navbuild: %zu shape triangles + %zu landscape triangles over (%.0f, %.0f)-(%.0f, %.0f)\n", shapes,
                 soup.tris.size() / 3 - shapes, rect[0], rect[1], rect[2], rect[3]);

    // The water (tools/pak --water): the volumes whose footprint reaches the rectangle and its border.
    std::vector<aoc::world::NavWaterVolume> water;
    if (!water_path.empty()) {
        std::ifstream water_file(water_path);
        const auto doc = nlohmann::json::parse(water_file, nullptr, false);
        if (doc.is_discarded() || doc.value("format", std::string()) != "aoc-water/1") {
            std::fprintf(stderr, "%s is not a tools/pak --water file\n", water_path.c_str());
            return 1;
        }
        for (const auto& v : doc["volumes"]) {
            aoc::world::NavWaterVolume w;
            const auto kind = v.value("kind", std::string());
            w.kind = kind == "sea" ? aoc::world::NavWaterVolume::Kind::Sea
                     : kind == "anti" ? aoc::world::NavWaterVolume::Kind::Anti
                                      : aoc::world::NavWaterVolume::Kind::Swim;
            double reach[2] = {};
            for (int i = 0; i < 3; ++i) {
                w.center[i] = v["center"][i].get<double>();
                w.extent[i] = v["extent"][i].get<double>();
                for (int k = 0; k < 3; ++k) w.axes[i][k] = v["axes"][i][k].get<double>();
                reach[0] += std::abs(w.axes[i][0]) * w.extent[i], reach[1] += std::abs(w.axes[i][1]) * w.extent[i];
            }
            constexpr double kPast = 2000.0;   // a tile's border reaches past the rectangle
            if (w.center[0] + reach[0] < rect[0] - kPast || w.center[0] - reach[0] > rect[2] + kPast ||
                w.center[1] + reach[1] < rect[1] - kPast || w.center[1] - reach[1] > rect[3] + kPast)
                continue;
            water.push_back(w);
        }
        std::fprintf(stderr, "navbuild: %zu water volumes reach the rectangle\n", water.size());
    }

    std::vector<aoc::world::NavOffMeshLink> links;
    if (!links_path.empty()) {
        std::ifstream lf(links_path);
        const auto doc = nlohmann::json::parse(lf, nullptr, false);
        if (doc.is_discarded() || !doc.is_array()) {
            std::fprintf(stderr, "%s is not a links JSON array\n", links_path.c_str());
            return 1;
        }
        for (const auto& e : doc) {
            aoc::world::NavOffMeshLink l;
            for (int k = 0; k < 3; ++k) {
                l.start[k] = e.at("start").at(k).get<float>();
                l.end[k] = e.at("end").at(k).get<float>();
            }
            l.radius_cm = e.value("radius", 50.f);
            l.bidirectional = e.value("bidir", true);
            l.user_id = e.value("id", uint32_t{0});
            links.push_back(l);
        }
        std::fprintf(stderr, "navbuild: %zu off-mesh links from %s\n", links.size(), links_path.c_str());
    }

    aoc::world::NavBuildReport report;
    const auto bytes = aoc::world::build_nav_mesh(soup, rect[0], rect[1], rect[2], rect[3], aoc::world::retail_nav_agents(),
                                                  tile_cells, threads, report, grid ? &*grid : nullptr, water, links);
    std::fputs(report.log.c_str(), stderr);
    auto share = [](const std::vector<size_t>& hist, double q) {
        const size_t total = std::accumulate(hist.begin(), hist.end(), size_t{0});
        size_t seen = 0;
        for (size_t k = 0; k < hist.size(); ++k)
            if ((seen += hist[k]) > q * static_cast<double>(total)) return static_cast<int>(k);
        return -1;
    };
    std::fprintf(stderr, "navbuild: floor against the shapes (Default): p50 %d cm, p90 %d, p99 %d (Recast's own: %d, %d, %d); "
                         "%zu corners settled, %zu left\n",
                 share(report.height_error_cm, .5), share(report.height_error_cm, .9), share(report.height_error_cm, .99),
                 share(report.recast_height_error_cm, .5), share(report.recast_height_error_cm, .9),
                 share(report.recast_height_error_cm, .99), report.corners_settled, report.corners_left);
    for (const auto& p : report.problems)
        std::fprintf(stderr, "navbuild: %s tile (%d, %d) left out: %s\n", p.agent.c_str(), p.tx, p.ty, p.why.c_str());
    std::ofstream(argv[3], std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()),
                                                  static_cast<std::streamsize>(bytes.size()));
    // Read back the way the server reads it.
    const auto check = aoc::world::NavMesh::load(argv[3]);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    std::fprintf(stderr, "navbuild: %zu bytes, %zu tiles read back%s%s, %.0f s -> %s\n", bytes.size(), check.tiles(),
                 check.problem().empty() ? "" : ": ", check.problem().c_str(), seconds, argv[3]);
    if (!report_path.empty()) {
        nlohmann::json problems = nlohmann::json::array();
        for (const auto& p : report.problems) problems.push_back({{"agent", p.agent}, {"tx", p.tx}, {"ty", p.ty}, {"why", p.why}});
        nlohmann::json out = {{"format", "aoc-navbuild-report/1"},
                              {"rect", {rect[0], rect[1], rect[2], rect[3]}},
                              {"tile_cells", tile_cells},
                              {"threads", threads},
                              {"shape_triangles", shapes},
                              {"landscape_triangles", soup.tris.size() / 3 - shapes},
                              {"tiles", report.tiles},
                              {"empty_tiles", report.empty_tiles},
                              {"failed_tiles", report.failed_tiles},
                              {"polys", report.polys},
                              {"water_polys", report.water_polys},
                              {"water_volumes", water.size()},
                              {"corners_settled", report.corners_settled},
                              {"corners_left", report.corners_left},
                              {"height_error_cm", report.height_error_cm},
                              {"recast_height_error_cm", report.recast_height_error_cm},
                              {"bytes", bytes.size()},
                              {"tiles_read_back", check.tiles()},
                              {"seconds", std::round(seconds)},
                              {"log", report.log},
                              {"problems", problems}};
        if (grid) out["grid"] = {grid->origin_x, grid->origin_y};
        std::ofstream(report_path) << out.dump(1) << "\n";
    }
    // No tile at all is an answer when none failed: a rectangle of deep sea, no floor to walk. The file is still
    // written, so a set's region there covers its rectangle and a walker asked to go out to sea finds no way.
    if (check.empty() && report.tiles == 0 && report.failed_tiles == 0) {
        std::fprintf(stderr, "navbuild: no floor anywhere in the rectangle (open sea): an empty navmesh\n");
        return 0;
    }
    return check.empty() ? 1 : 0;
}
