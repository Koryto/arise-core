// A navmesh built from a soup (world/nav_build.h) and walked (world/nav_mesh.h):
// a 40 m floor with a 30 m wall across it and a 3 m platform in a corner.
// A path from one side of the wall to the other goes round its open end; the
// same two points without the wall are one straight line; the floor under a
// point is the platform's top on it and the floor's beside it; the floors join
// round the wall but not onto the platform.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "tests/platform_heights_file.h"
#include "world/creature_ground.h"
#include "world/nav_build.h"
#include "world/nav_course.h"
#include "world/nav_mesh.h"
#include "world/terrain_heights.h"
#include <DetourCommon.h>
#include <DetourAlloc.h>
#include <DetourNavMesh.h>
#include <DetourNavMeshBuilder.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <chrono>
#include <cstring>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

using aoc::world::NavMesh;
using aoc::world::NavSoup;

namespace {

// A box's twelve triangles, each turned to face away from the box's middle
// (what tools/pak --collision writes).
void box(NavSoup& soup, float x0, float y0, float z0, float x1, float y1, float z1) {
    const auto base = static_cast<uint32_t>(soup.verts.size() / 3);
    for (int i = 0; i < 8; ++i)
        soup.verts.insert(soup.verts.end(), {(i & 1) ? x1 : x0, (i & 2) ? y1 : y0, (i & 4) ? z1 : z0});
    const int faces[6][4] = {{0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}};
    const float mx = (x0 + x1) / 2, my = (y0 + y1) / 2, mz = (z0 + z1) / 2;
    for (const auto& f : faces)
        for (const auto& t : {std::array<int, 3>{f[0], f[1], f[2]}, std::array<int, 3>{f[0], f[2], f[3]}}) {
            const float* a = &soup.verts[(base + t[0]) * 3];
            const float* b = &soup.verts[(base + t[1]) * 3];
            const float* c = &soup.verts[(base + t[2]) * 3];
            const float ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
            const float vx = c[0] - a[0], vy = c[1] - a[1], vz = c[2] - a[2];
            const float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
            const float out = nx * ((a[0] + b[0] + c[0]) / 3 - mx) + ny * ((a[1] + b[1] + c[1]) / 3 - my) +
                              nz * ((a[2] + b[2] + c[2]) / 3 - mz);
            if (out >= 0) soup.tris.insert(soup.tris.end(), {base + t[0], base + t[1], base + t[2]});
            else soup.tris.insert(soup.tris.end(), {base + t[0], base + t[2], base + t[1]});
        }
}

NavMesh build(bool wall) {
    NavSoup soup;
    box(soup, 0, 0, -50, 4000, 4000, 0);                // the floor, its top at 0
    if (wall) box(soup, 1900, 0, 0, 2100, 3000, 400);   // open from y 3000 to 4000
    box(soup, 3200, 3200, 0, 3800, 3800, 300);          // a platform: no ramp, too high to step on
    aoc::world::NavBuildReport report;
    const auto bytes = aoc::world::build_nav_mesh(soup, 0, 0, 4000, 4000, aoc::world::retail_nav_agents(), 64, 4, report);
    std::cout << report.log;
    assert(report.failed_tiles == 0);
    return NavMesh::from_bytes(bytes);
}

double length(const std::vector<NavMesh::Point>& path) {
    double sum = 0;
    for (size_t i = 1; i < path.size(); ++i) sum += std::hypot(path[i].x - path[i - 1].x, path[i].y - path[i - 1].y);
    return sum;
}

struct DetailView {
    dtMeshHeader header{};
    size_t links = 0, details = 0, tris = 0;
    dtPoly* polys = nullptr;
    dtPolyDetail* meshes = nullptr;
    unsigned char* triangles = nullptr;
};

DetailView detail_view(std::vector<uint8_t>& tile) {
    DetailView out;
    assert(tile.size() >= sizeof(out.header));
    std::memcpy(&out.header, tile.data(), sizeof(out.header));
    const auto& h = out.header;
    const size_t polygons = dtAlign4(sizeof(dtMeshHeader)) + dtAlign4(sizeof(float) * 3 * h.vertCount);
    out.links = polygons + dtAlign4(sizeof(dtPoly) * h.polyCount);
    out.details = out.links + dtAlign4(sizeof(dtLink) * h.maxLinkCount);
    out.tris = out.details + dtAlign4(sizeof(dtPolyDetail) * h.detailMeshCount) +
               dtAlign4(sizeof(float) * 3 * h.detailVertCount);
    assert(out.tris + dtAlign4(h.detailTriCount * 4) <= tile.size());
    out.polys = reinterpret_cast<dtPoly*>(tile.data() + polygons);
    out.meshes = reinterpret_cast<dtPolyDetail*>(tile.data() + out.details);
    out.triangles = tile.data() + out.tris;
    return out;
}

template<class T>
void append(std::vector<uint8_t>& bytes, const T& value) {
    const auto* first = reinterpret_cast<const uint8_t*>(&value);
    bytes.insert(bytes.end(), first, first + sizeof(T));
}

void offmesh_detail_validation() {
    // One triangle plus a real offmesh connection. The latter adds a second
    // polygon but no second detail mesh (dtCreateNavMeshData's own format).
    const unsigned short vertices[] = {0, 0, 0, 0, 0, 20, 20, 0, 0};
    const unsigned short polygons[] = {0, 1, 2, 0xffff, 0xffff, 0xffff};
    const unsigned short flags[] = {NavMesh::kFlagWalk};
    const unsigned char areas[] = {0}, directions[] = {1};
    const float endpoints[] = {50, 0, 50, 100, 0, 100}, radii[] = {20};
    dtNavMeshCreateParams params{};
    params.verts = vertices;
    params.vertCount = 3;
    params.polys = polygons;
    params.polyFlags = flags;
    params.polyAreas = areas;
    params.polyCount = 1;
    params.nvp = 3;
    params.offMeshConVerts = endpoints;
    params.offMeshConRad = radii;
    params.offMeshConFlags = flags;
    params.offMeshConAreas = areas;
    params.offMeshConDir = directions;
    params.offMeshConCount = 1;
    params.walkableHeight = 144;
    params.walkableRadius = 35;
    params.walkableClimb = 100;
    params.bmax[0] = params.bmax[2] = 400;
    params.bmax[1] = 200;
    params.cs = params.ch = 20;
    unsigned char* data = nullptr;
    int size = 0;
    assert(dtCreateNavMeshData(&params, &data, &size));
    std::vector<uint8_t> tile(data, data + size);
    dtFree(data);
    auto view = detail_view(tile);
    assert(view.header.offMeshConCount == 1 && view.header.detailMeshCount == 1 && view.header.polyCount == 2);
    assert(aoc::world::repair_nav_detail_boundaries(tile.data(), tile.size()));
    const size_t connections = view.tris + dtAlign4(view.header.detailTriCount * 4) +
                               dtAlign4(sizeof(dtBVNode) * view.header.bvNodeCount);
    for (int fault = 0; fault < 4; ++fault) {
        auto invalid = tile;
        auto* connection = reinterpret_cast<dtOffMeshConnection*>(invalid.data() + connections);
        if (fault == 0) connection->poly = static_cast<unsigned short>(view.header.polyCount);
        else if (fault == 1) connection->poly = 0;   // an existing ground polygon is not the connection's polygon
        else if (fault == 2) connection->rad = -1;
        else connection->pos[0] = std::numeric_limits<float>::infinity();
        const auto before = invalid;
        assert(!aoc::world::repair_nav_detail_boundaries(invalid.data(), invalid.size()) && invalid == before);
    }
}

void detail_boundary_regression() {
    offmesh_detail_validation();
    // One agent's encoded header (nav_build.cpp writes each field): name,
    // radius/height/climb, grid origin/width/height, table sizes, tile count.
    constexpr size_t agent_bytes = 16 + 3 * sizeof(float) + 5 * sizeof(float) + 2 * sizeof(int32_t) + sizeof(uint32_t);
    constexpr size_t header_bytes = 8 + 2 * sizeof(uint32_t) + agent_bytes;
    constexpr unsigned char boundary_bits = DT_DETAIL_EDGE_BOUNDARY | (DT_DETAIL_EDGE_BOUNDARY << 2) |
                                            (DT_DETAIL_EDGE_BOUNDARY << 4);
    for (const double shift : {0.0, 300000.0}) {
        NavSoup soup;
        box(soup, static_cast<float>(shift), static_cast<float>(shift), -50,
            static_cast<float>(shift + 4000), static_cast<float>(shift + 4000), 0);
        box(soup, static_cast<float>(shift + 1900), static_cast<float>(shift), 0,
            static_cast<float>(shift + 2100), static_cast<float>(shift + 3000), 400);
        auto agents = aoc::world::retail_nav_agents();
        agents.resize(1);
        aoc::world::NavBuildReport report;
        const auto built = aoc::world::build_nav_mesh(soup, shift, shift, shift + 4000, shift + 4000,
                                                     agents, 64, 1, report);
        assert(report.failed_tiles == 0 && report.tiles > 0 && built.size() >= header_bytes);
        uint32_t tile_count = 0;
        std::memcpy(&tile_count, built.data() + header_bytes - sizeof tile_count, sizeof tile_count);
        assert(tile_count == report.tiles);
        std::vector<uint8_t> damaged(built.begin(), built.begin() + header_bytes);
        std::vector<uint8_t> compact = damaged;
        const uint32_t old_version = 1;
        std::memcpy(compact.data() + 8, &old_version, sizeof old_version);
        size_t at = header_bytes, removed = 0;
        for (uint32_t i = 0; i < tile_count; ++i) {
            uint32_t size = 0;
            assert(at + sizeof size <= built.size());
            std::memcpy(&size, built.data() + at, sizeof size);
            at += sizeof size;
            assert(size <= built.size() - at);
            std::vector<uint8_t> tile(built.begin() + at, built.begin() + at + size);
            at += size;
            const auto original = tile;
            auto view = detail_view(tile);
            // The builder must already leave every ground polygon marked,
            // including this world shifted 3 km away from the origin.
            for (int pi = 0; pi < view.header.detailMeshCount; ++pi) {
                const auto& detail = view.meshes[pi];
                bool marked = false;
                for (unsigned t = 0; t < detail.triCount; ++t) {
                    auto& flags = view.triangles[(detail.triBase + t) * 4 + 3];
                    marked = marked || (flags & boundary_bits) != 0;
                    if (flags & boundary_bits) ++removed;
                    flags &= static_cast<unsigned char>(~boundary_bits);
                }
                assert(marked);
            }
            const auto broken = tile;
            assert(aoc::world::repair_nav_detail_boundaries(tile.data(), tile.size()));
            for (int t = 0; t < view.header.detailTriCount; ++t) {
                const auto offset = view.tris + static_cast<size_t>(t) * 4 + 3;
                assert((original[offset] & boundary_bits & ~tile[offset]) == 0);
            }
            const auto repaired = tile;
            assert(aoc::world::repair_nav_detail_boundaries(tile.data(), tile.size()) && tile == repaired);

            if (i == 0) {
                // Invalid counts/indices must be refused before touching any
                // detail flags, including the old-link widening path below.
                for (int fault = 0; fault < 7; ++fault) {
                    auto invalid = broken;
                    auto bad = detail_view(invalid);
                    if (fault == 0) {
                        auto header = bad.header;
                        header.maxLinkCount = std::numeric_limits<int>::max();
                        std::memcpy(invalid.data(), &header, sizeof header);
                    } else if (fault == 1) bad.meshes[0].triBase = std::numeric_limits<unsigned>::max();
                    else if (fault == 2) bad.polys[0].verts[0] = std::numeric_limits<unsigned short>::max();
                    else if (fault == 3) bad.meshes[0].triCount = 0;
                    else if (fault == 4) bad.triangles[0] = std::numeric_limits<unsigned char>::max();
                    else if (fault == 5) {
                        auto header = bad.header;
                        header.detailVertCount = -1;
                        std::memcpy(invalid.data(), &header, sizeof header);
                    } else invalid.pop_back();
                    const auto before = invalid;
                    assert(!aoc::world::repair_nav_detail_boundaries(invalid.data(), invalid.size()) && invalid == before);
                }
                std::vector<uint8_t> unaligned(broken.size() + 1);
                std::copy(broken.begin(), broken.end(), unaligned.begin() + 1);
                const auto before = unaligned;
                assert(!aoc::world::repair_nav_detail_boundaries(unaligned.data() + 1, broken.size()) && unaligned == before);
                // A zero link count with its array actually removed still
                // has a consistent byte layout, but addTile writes the last
                // link unconditionally (DetourNavMesh.cpp:1004).
                std::vector<uint8_t> no_links(broken.begin(), broken.begin() + view.links);
                no_links.insert(no_links.end(), broken.begin() + view.details, broken.end());
                auto header = view.header;
                header.maxLinkCount = 0;
                std::memcpy(no_links.data(), &header, sizeof header);
                const auto no_links_before = no_links;
                assert(!aoc::world::repair_nav_detail_boundaries(no_links.data(), no_links.size()) && no_links == no_links_before);
            }
            // Keep every boundary damaged in the files: both loader forms
            // must repair their own copies, not rely on the direct call above.
            append(damaged, size);
            damaged.insert(damaged.end(), broken.begin(), broken.end());
            std::vector<uint8_t> old(broken.begin(), broken.begin() + view.links);
            old.resize(old.size() + 12 * static_cast<size_t>(view.header.maxLinkCount), 0);
            old.insert(old.end(), broken.begin() + view.details, broken.end());
            append(compact, static_cast<uint32_t>(old.size()));
            compact.insert(compact.end(), old.begin(), old.end());
        }
        assert(removed > 0 && at == built.size());
        const auto ask = [&](const NavMesh& nav) {
            assert(nav.problem().empty() && !nav.empty());
            const auto floor = nav.floor(shift + 1000, shift + 1000, 90);
            assert(floor && std::abs(*floor) < 30);   // includes Detour getPolyHeight
            const auto path = nav.path({shift + 1000, shift + 1000, 90}, {shift + 3000, shift + 1000, 90});
            assert(path && path->size() >= 3 && length(*path) > 2000);
            // Queries inside the wall's footprint force closest-point edge
            // handling instead of only asking about triangle interiors.
            for (double x = 1800; x <= 2200; x += 20) {
                const auto edge_floor = nav.floor(shift + x, shift + 1000, 90);
                if (edge_floor) assert(std::isfinite(*edge_floor));
            }
        };
        for (const auto* bytes : {&damaged, &compact}) {
            auto invalid = *bytes;
            dtMeshHeader malformed;
            std::memcpy(&malformed, invalid.data() + header_bytes + sizeof(uint32_t), sizeof malformed);
            malformed.maxLinkCount = -1;
            std::memcpy(invalid.data() + header_bytes + sizeof(uint32_t), &malformed, sizeof malformed);
            const auto refused = NavMesh::from_bytes(invalid);
            assert(refused.empty() && !refused.problem().empty());
            ask(NavMesh::from_bytes(*bytes));
            const auto dir = std::filesystem::temp_directory_path() /
                ("aoc-nav-detail-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
            std::filesystem::create_directory(dir);
            {
                std::ofstream out(dir / "region.bin", std::ios::binary);
                out.write(reinterpret_cast<const char*>(bytes->data()), static_cast<std::streamsize>(bytes->size()));
            }
            std::ofstream(dir / "index.json") << "{\"format\":\"aoc-nav-set/1\",\"regions\":[{\"id\":\"detail\",\"file\":\"region.bin\",\"rect\":["
                << shift << ',' << shift << ',' << shift + 4000 << ',' << shift + 4000 << "],\"tiles\":" << tile_count << "}]}";
            auto streamed = NavMesh::load(dir, 1);
            streamed.begin_touch_batch();
            streamed.touch_held(shift, shift, shift + 3999, shift + 3999);
            streamed.end_touch_batch();
            for (const auto& file : streamed.unread(shift, shift, shift + 3999, shift + 3999))
                streamed.hand_in(NavMesh::read_region(file));
            for (int tick = 0; tick < 100 && streamed.regions_loaded() < streamed.regions(); ++tick) streamed.hold_ahead(1024);
            assert(streamed.regions_loaded() == streamed.regions());
            ask(streamed);
            std::filesystem::remove(dir / "region.bin");
            std::filesystem::remove(dir / "index.json");
            std::filesystem::remove(dir);
        }
    }
    assert(!aoc::world::repair_nav_detail_boundaries(nullptr, 0));
}

}  // namespace

int main() {
    detail_boundary_regression();
    const NavMesh::Point from{1000, 1000, 90}, to{3000, 1000, 90};
    {
        const auto open = build(false);
        assert(open.problem().empty() && !open.empty());
        const auto path = open.path(from, to);
        assert(path && path->size() == 2);
        assert(std::abs(length(*path) - 2000) < 30);
    }
    const auto nav = build(true);
    assert(nav.problem().empty() && !nav.empty());
    {
        const auto path = nav.path(from, to);
        assert(path && path->size() >= 3);
        // Round the wall's open end, a body's radius clear of it.
        double furthest = 0;
        for (const auto& p : *path) furthest = std::max(furthest, p.y);
        assert(furthest > 3000 + 30);
        assert(std::abs(path->back().x - to.x) < 30 && std::abs(path->back().y - to.y) < 30);
        // Every corner on the floor, not on the wall.
        for (const auto& p : *path) assert(std::abs(p.z) < 30 && !(p.x > 1900 && p.x < 2100 && p.y < 3000));
        const auto large = nav.path(from, to, NavMesh::Agent::Large);
        assert(large && length(*large) > 2000);
    }
    {
        const auto top = nav.floor(3500, 3500, 390);
        assert(top && std::abs(*top - 300) < 30);
        const auto ground = nav.floor(500, 500, 90);
        assert(ground && std::abs(*ground) < 30);
        assert(!nav.floor(9000, 9000, 90));   // off the navmesh
        assert(!nav.path(from, {9000, 9000, 90}));
    }
    {
        // Joined link by link (the town checks' question, tools/navbuild/town_plan.cpp): round the wall, yes; onto the
        // platform, no (a way there ends on the floor beside it); off the navmesh, no answer; nor with too few
        // polygons allowed to find one.
        assert(nav.reaches(from, to) == std::optional<bool>(true));
        const NavMesh::Point platform{3500, 3500, 390};
        assert(nav.reaches(from, platform) == std::optional<bool>(false));
        const auto short_way = nav.path(from, platform);
        assert(short_way && std::abs(short_way->back().z) < 30);
        assert(!nav.reaches(from, {9000, 9000, 90}));
        assert(!nav.reaches(from, to, NavMesh::Agent::Default, 1));
    }
    {
        // A set: two regions built apart on one grid (docs/navmesh.md, "Regions"), a wall across the edge between
        // them. The way from one to the other goes round the wall's open end, and every polygon edge on the
        // regions' shared edge is linked across it, as edges between two tiles of one region are.
        NavSoup soup;
        box(soup, 0, 0, -50, 7680, 4000, 0);            // six 12.8 m tiles of the Default agent across
        box(soup, 3740, 0, 0, 3940, 3000, 400);         // across the regions' edge at 3840, open from y 3000
        const auto agents = aoc::world::retail_nav_agents();
        const aoc::world::NavGrid grid{0, 0};
        const auto dir = std::filesystem::temp_directory_path() / "aoc-test-nav-set";
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
        size_t region_tiles = 0;
        std::array<size_t, 2> file_tiles{};
        size_t file_number = 0;
        for (const auto& [name, x0, x1] : {std::tuple{"r0_0", 0.0, 3840.0}, std::tuple{"r1_0", 3840.0, 7680.0}}) {
            aoc::world::NavBuildReport report;
            const auto bytes = aoc::world::build_nav_mesh(soup, x0, 0, x1, 4000, agents, 64, 2, report, &grid);
            assert(report.failed_tiles == 0 && report.tiles > 0);
            region_tiles += report.tiles;
            file_tiles[file_number++] = report.tiles;
            std::ofstream(dir / (std::string(name) + ".bin"), std::ios::binary)
                .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        }
        std::ofstream(dir / "index.json") << R"({"format": "aoc-nav-set/1", "regions": [)"
                                          << R"({"id": "r0_0", "file": "r0_0.bin", "rect": [0, 0, 3840, 4000], "tiles": )"
                                          << file_tiles[0] << R"(},)"
                                          << R"({"id": "r1_0", "file": "r1_0.bin", "rect": [3840, 0, 7680, 4000], "tiles": )"
                                          << file_tiles[1] << R"(}]})";
        const auto set = NavMesh::load(dir);
        assert(set.problem().empty() && !set.empty() && set.regions() == 2 && set.regions_loaded() == 0);
        assert(set.covers(1000, 1000) && set.regions_loaded() == 1);   // read when first asked about
        const auto path = set.path({1000, 1000, 90}, {6000, 1000, 90});
        assert(path && set.regions_loaded() == 2 && set.tiles() == region_tiles);
        double furthest = 0;
        for (const auto& p : *path) furthest = std::max(furthest, p.y);
        assert(furthest > 3000 + 30);
        assert(std::abs(path->back().x - 6000) < 30 && std::abs(path->back().y - 1000) < 30);
        size_t on_edge = 0;
        for (const auto& e : set.border_edges(0, 0, 3840, 4000))
            if (e.side == 0 && std::abs(e.a.x - 3840) < 1 && std::abs(e.b.x - 3840) < 1) ++on_edge, assert(e.linked);
        assert(on_edge > 0);
        // Split the same source files into one-tile chunks. Their shared edges still link, including the
        // source-region boundary, and a route around the wall can use chunks outside its endpoints' row.
        const auto streamed = NavMesh::load(dir, 1);
        assert(streamed.regions() > set.regions());
        streamed.begin_touch_batch();
        streamed.touch_held(0, 0, 7679, 3999);
        streamed.end_touch_batch();
        for (const auto& file : streamed.unread(0, 0, 7679, 3999))
            streamed.hand_in(NavMesh::read_region(file));
        for (int tick = 0; streamed.read_ahead() && tick < 1024; ++tick) assert(streamed.hold_ahead(128));
        assert(streamed.read_ahead() == 0);
        assert(streamed.read_area(0, 0, 7679, 3999));
        assert(streamed.tiles() == region_tiles);
        const auto streamed_path = streamed.path({1000, 1000, 90}, {6000, 1000, 90});
        assert(streamed_path && streamed_path->size() >= 3);
        double streamed_furthest = 0;
        for (const auto& p : *streamed_path) streamed_furthest = std::max(streamed_furthest, p.y);
        assert(streamed_furthest > 3000 + 30);
        assert(std::abs(streamed_path->back().x - 6000) < 30 && std::abs(streamed_path->back().y - 1000) < 30);
        const auto large_path = streamed.path({1000, 1000, 90}, {6000, 1000, 90}, NavMesh::Agent::Large);
        assert(large_path && !streamed.tile_list(NavMesh::Agent::Large).empty());
        double large_furthest = 0;
        for (const auto& p : *large_path) large_furthest = std::max(large_furthest, p.y);
        assert(large_furthest > 3000 + agents[1].radius_cm / 2);
        assert(std::abs(large_path->back().x - 6000) < 30 && std::abs(large_path->back().y - 1000) < 30);
        size_t streamed_edge = 0;
        for (const auto& e : streamed.border_edges(0, 0, 3840, 4000))
            if (e.side == 0 && std::abs(e.a.x - 3840) < 1 && std::abs(e.b.x - 3840) < 1)
                ++streamed_edge, assert(e.linked);
        assert(streamed_edge == on_edge);
        std::filesystem::remove_all(dir);
    }
    {
        // A set's own name and client version (docs/navmesh-rollout-plan.md phase 2, "version stamp"): round-trip
        // through index.json, read without being asked for by `path`/`covers`.
        NavSoup soup;
        box(soup, 0, 0, -50, 3840, 4000, 0);
        const std::vector<aoc::world::NavAgentSpec> agents{aoc::world::retail_nav_agents()[0]};
        const aoc::world::NavGrid grid{0, 0};
        const auto dir = std::filesystem::temp_directory_path() / "aoc-test-nav-stamp";
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
        aoc::world::NavBuildReport report;
        const auto bytes = aoc::world::build_nav_mesh(soup, 0, 0, 3840, 4000, agents, 64, 2, report, &grid);
        assert(report.failed_tiles == 0);
        std::ofstream(dir / "r0_0.bin", std::ios::binary)
            .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        std::ofstream(dir / "index.json")
            << R"({"format": "aoc-nav-set/1", "pack_name": "verra-nav-2026-10-15", )"
            << R"("client_version": "AOC-CL-438018", "regions": [)"
            << R"({"id": "r0_0", "file": "r0_0.bin", "rect": [0, 0, 3840, 4000], "tiles": 1}]})";
        {
            const auto set = NavMesh::load(dir);
            assert(set.problem().empty() && !set.empty());
            assert(set.pack_name() == "verra-nav-2026-10-15");
            assert(set.pack_client_version() == "AOC-CL-438018");
        }
        // A pack with no `format`, or a different one, is skipped whole -- not read as if it were ours (phase 2,
        // "wrong version: skip the whole pack and say so"), even though the one region file it names is there and
        // readable on its own.
        std::ofstream(dir / "index.json")
            << R"({"format": "aoc-nav-set/2", "regions": [)"
            << R"({"id": "r0_0", "file": "r0_0.bin", "rect": [0, 0, 3840, 4000], "tiles": 1}]})";
        {
            const auto wrong = NavMesh::load(dir);
            assert(wrong.empty() && wrong.problem().find("aoc-nav-set/2") != std::string::npos);
        }
        std::ofstream(dir / "index.json")
            << R"({"regions": [)"
            << R"({"id": "r0_0", "file": "r0_0.bin", "rect": [0, 0, 3840, 4000], "tiles": 1}]})";
        {
            const auto unstamped = NavMesh::load(dir);
            assert(unstamped.empty() && unstamped.problem().find("unstamped") != std::string::npos);
        }
        std::filesystem::remove_all(dir);
    }
    {
        // A byte budget (world/nav_mesh.h `set_region_byte_budget`): three equal
        // regions on one grid, a budget with room for two of them. The third pushes it over, and the one asked
        // about longest ago goes -- unless `touch_held` (what a standing walker's own tick refreshes, net/
        // game_server/npc_navmesh.inl `tick_nav_read_ahead`) kept it fresh without a new path, floor or raycast
        // question.
        NavSoup soup;
        box(soup, 0, 0, -50, 11520, 4000, 0);   // one flat floor, cut into three 3840 cm-wide regions
        const std::vector<aoc::world::NavAgentSpec> agents{aoc::world::retail_nav_agents()[0]};
        const aoc::world::NavGrid grid{0, 0};
        const auto dir = std::filesystem::temp_directory_path() / "aoc-test-nav-budget";
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
        std::string index = R"({"format": "aoc-nav-set/1", "regions": [)";
        for (int i = 0; i < 3; ++i) {
            aoc::world::NavBuildReport report;
            const auto bytes = aoc::world::build_nav_mesh(soup, i * 3840.0, 0, i * 3840.0 + 3840, 4000, agents, 64, 2,
                                                          report, &grid);
            assert(report.failed_tiles == 0 && report.tiles > 0);
            const std::string name = "r" + std::to_string(i) + "_0";
            std::ofstream(dir / (name + ".bin"), std::ios::binary)
                .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            if (i) index += ",";
            index += R"({"id": ")" + name + R"(", "file": ")" + name + R"(.bin", "rect": [)" +
                     std::to_string(i * 3840) + ", 0, " + std::to_string(i * 3840 + 3840) +
                     ", 4000], \"tiles\": " + std::to_string(report.tiles) + "}";
        }
        index += "]}";
        std::ofstream(dir / "index.json") << index;

        size_t one_region_bytes = 0;
        {
            auto set = NavMesh::load(dir);
            assert(set.problem().empty() && set.regions() == 3 && set.bytes_held() == 0);
            assert(set.covers(1000, 1000) && set.region_held("r0_0"));
            one_region_bytes = set.bytes_held();
            assert(one_region_bytes > 0);
            set.set_region_byte_budget(one_region_bytes * 5 / 2);   // room for two, not three
            assert(set.covers(4800, 1000) && set.region_held("r1_0") && set.region_held("r0_0"));
            assert(set.bytes_held() <= one_region_bytes * 5 / 2);
            // The third region pushes it over budget: the one asked about longest ago (r0_0) goes.
            assert(set.covers(8600, 1000) && set.region_held("r2_0"));
            assert(!set.region_held("r0_0") && set.region_held("r1_0"));
            assert(set.bytes_held() <= one_region_bytes * 5 / 2);
            assert(!set.region_held("no-such-region"));   // a name nothing built: never held
        }
        {
            // The same budget, but r0_0 is touched fresh before r1_0 is asked about again: now r1_0 is the one
            // asked about longest ago, and it goes instead.
            auto set = NavMesh::load(dir);
            set.set_region_byte_budget(one_region_bytes * 5 / 2);
            assert(set.covers(1000, 1000) && set.region_held("r0_0"));
            assert(set.covers(4800, 1000) && set.region_held("r1_0"));
            set.touch_held(1000, 1000, 1000, 1000);   // r0_0's own point: pinned fresh, nothing new read
            assert(set.region_held("r0_0") && set.bytes_held() <= one_region_bytes * 2);
            assert(set.covers(8600, 1000) && set.region_held("r2_0"));
            assert(set.region_held("r0_0") && !set.region_held("r1_0"));
        }
        {
            // Several clients asked about within the same once-a-second batch (net/game_server/npc_navmesh.inl
            // `tick_nav_read_ahead`'s `for (clients_)` loop): touch_held's own per-call clock bump used to make
            // whichever region a batch touched first look older than one touched a moment later in the same
            // pass, so loading a region for a third client could evict a region a client earlier in the loop was
            // still standing in. `begin_touch_batch` marks every touch_held in the same batch as equally
            // protected from the byte budget, regardless of call order within it.
            auto set = NavMesh::load(dir);
            set.set_region_byte_budget(one_region_bytes * 5 / 2);   // room for two of three
            assert(set.covers(1000, 1000) && set.region_held("r0_0"));
            assert(set.covers(4800, 1000) && set.region_held("r1_0"));
            set.begin_touch_batch();
            set.touch_held(1000, 1000, 1000, 1000);   // r0_0, touched first in the batch
            set.touch_held(4800, 1000, 4800, 1000);   // r1_0, touched second: same batch, not "older" for it
            set.end_touch_batch();
            // A third region cannot evict either player's floor. It stays unavailable until room opens up.
            const auto reads = set.counters().region_reads;
            assert(!set.covers(8600, 1000) && !set.region_held("r2_0"));
            assert(set.region_held("r0_0") && set.region_held("r1_0"));
            assert(set.counters().region_reads == reads);
            assert(set.bytes_held() <= one_region_bytes * 5 / 2);
        }
        {
            // `let_go_idle`: a region no touch has asked about for that many batches goes while the budget still
            // has room (the default holds all three), what tick_nav_read_ahead does once a second. One a player
            // stands on stays, and one held but never touched is left to the budget.
            auto set = NavMesh::load(dir);
            assert(set.covers(1000, 1000) && set.covers(4800, 1000) && set.covers(8600, 1000));
            set.begin_touch_batch();
            set.touch_held(1000, 1000, 1000, 1000);
            set.touch_held(4800, 1000, 4800, 1000);
            set.end_touch_batch();
            for (int batch = 0; batch < 3; ++batch) {
                set.begin_touch_batch();
                set.touch_held(1000, 1000, 1000, 1000);   // a player stays on r0_0; nobody comes near r1_0 again
                set.end_touch_batch();
                assert(set.let_go_idle(4) == 0);         // r1_0 idle for at most three batches
            }
            assert(set.let_go_idle(3) == 1);
            assert(set.region_held("r0_0") && !set.region_held("r1_0") && set.region_held("r2_0"));
            assert(set.bytes_held() == one_region_bytes * 2);
            assert(set.let_go_idle(3) == 0);
            // Asked about again, it is read back.
            assert(set.covers(4800, 1000) && set.region_held("r1_0"));
        }
        std::filesystem::remove_all(dir);
    }
    {
        // Hundreds of players can need every region of the map. Keep their demand stable across passes:
        // when the bytes and tile table fit, no loaded region should be read back in or evicted for another one.
        constexpr int count = 169;
        constexpr int players = 400;
        constexpr int width = 3840;
        NavSoup soup;
        box(soup, 0, 0, -50, count * width, 4000, 0);
        const std::vector<aoc::world::NavAgentSpec> agents{aoc::world::retail_nav_agents()[0]};
        const aoc::world::NavGrid grid{0, 0};
        const auto dir = std::filesystem::temp_directory_path() / "aoc-test-nav-residency";
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
        std::string index = R"({"format": "aoc-nav-set/1", "regions": [)";
        size_t file_bytes = 0, expected_tiles = 0;
        for (int i = 0; i < count; ++i) {
            aoc::world::NavBuildReport report;
            const auto bytes = aoc::world::build_nav_mesh(soup, i * double(width), 0, (i + 1) * double(width), 4000,
                                                          agents, 64, 2, report, &grid);
            assert(report.failed_tiles == 0 && report.tiles > 1);
            file_bytes += bytes.size();
            expected_tiles += report.tiles;
            const std::string name = "r" + std::to_string(i) + "_0";
            std::ofstream(dir / (name + ".bin"), std::ios::binary)
                .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            if (i) index += ",";
            index += R"({"id": ")" + name + R"(", "file": ")" + name + R"(.bin", "rect": [)" +
                     std::to_string(i * width) + ", 0, " + std::to_string((i + 1) * width) +
                     ", 4000], \"tiles\": " + std::to_string(report.tiles) + "}";
        }
        index += "]}";
        std::ofstream(dir / "index.json") << index;

        const auto touch = [](const NavMesh& set, int i, bool required = true) {
            const double x = i * double(width) + 1000;
            set.touch_held(x, 1000, x, 1000, required);
        };
        const auto unread = [](const NavMesh& set, int i) {
            const double x = i * double(width) + 1000;
            return set.unread(x, 1000, x, 1000);
        };
        const auto hold_all = [](const NavMesh& set) {
            for (int tick = 0; (set.read_ahead() || set.unloading()) && tick < 1024; ++tick)
                assert(set.hold_ahead(128));
            assert(set.read_ahead() == 0 && set.unloading() == 0);
        };
        {
            const auto set = NavMesh::load(dir);
            set.set_region_byte_budget(file_bytes);
            assert(set.problem().empty() && set.regions() == count);
            set.begin_touch_batch();
            for (int i = 0; i < players; ++i) touch(set, i % count);
            set.end_touch_batch();
            for (int i = 0; i < count; ++i) {
                const auto files = unread(set, i);
                assert(files.size() == 1);
                set.hand_in(NavMesh::read_region(files.front()));
            }
            hold_all(set);
            assert(set.regions_loaded() == count && set.tiles() == expected_tiles);
            assert(set.bytes_held() <= file_bytes);
            const auto reads = set.counters().region_reads;
            for (int pass = 0; pass < 4; ++pass) {
                set.begin_touch_batch();
                for (int i = 0; i < players; ++i) touch(set, (pass % 2 ? i : players - 1 - i) % count);
                set.end_touch_batch();
                for (int i = 0; i < count; ++i) {
                    assert(unread(set, i).empty());
                    assert(set.region_held("r" + std::to_string(i) + "_0"));
                    assert(set.covers(i * double(width) + 1000, 1000));
                }
                assert(set.regions_loaded() == count && set.tiles() == expected_tiles);
            }
            assert(set.counters().region_reads == reads);
        }
        {
            // Reserve room before files come back from the worker. A third requested region must not start IO
            // while two current players already own the budget, even if neither file has been handed in yet.
            const auto set = NavMesh::load(dir);
            const size_t two_files = static_cast<size_t>(std::filesystem::file_size(dir / "r0_0.bin") +
                                                        std::filesystem::file_size(dir / "r1_0.bin"));
            const size_t budget = two_files + two_files / 4;
            set.set_region_byte_budget(budget);
            set.begin_touch_batch();
            for (int i = 0; i < 3; ++i) touch(set, i);
            set.end_touch_batch();
            const auto first = unread(set, 0), second = unread(set, 1);
            assert(first.size() == 1 && second.size() == 1);
            assert(unread(set, 2).empty());
            assert(!set.covers(1000, 1000));   // reserved for the worker, not read again on the game thread
            assert(set.counters().region_reads == 0);
            set.hand_in(NavMesh::read_region(first.front()));
            hold_all(set);
            assert(set.region_held("r0_0") && !set.region_held("r1_0"));
            const auto reads = set.counters().region_reads;
            for (int pass = 0; pass < 4; ++pass) {
                set.begin_touch_batch();
                for (int i = 2; i >= 0; --i) touch(set, i);
                set.end_touch_batch();
                assert(unread(set, 2).empty());
                assert(!set.covers(2 * width + 1000, 1000));
                assert(!set.floor(2 * width + 1000, 1000, 90));
                assert(!set.near_mesh({2 * width + 1000, 1000, 90}));
                assert(!set.raycast({2 * width + 1000, 1000, 90}, {2 * width + 2000, 1000, 90}));
                assert(aoc::world::plan_nav_way(set, {1000, 1000, 90}, {2 * width + 1000, 1000, 90}).way ==
                       aoc::world::NavWay::Off);
                assert(set.region_held("r0_0") && set.regions_loaded() == 1);
                assert(set.bytes_held() <= budget && set.counters().region_reads == reads);
            }
            // The second player left. Its outstanding read loses its reservation; the third can use that room.
            auto stale = NavMesh::read_region(second.front());
            set.begin_touch_batch();
            touch(set, 0);
            touch(set, 2);
            set.end_touch_batch();
            set.hand_in(std::move(stale));
            assert(set.read_ahead() == 0);
            const auto third = unread(set, 2);
            assert(third.size() == 1);
            set.hand_in(NavMesh::read_region(third.front()));
            hold_all(set);
            assert(set.region_held("r0_0") && set.region_held("r2_0") && !set.region_held("r1_0"));
            assert(set.regions_loaded() == 2 && set.bytes_held() <= budget);
        }
        {
            // A region read for a player's 500 m fringe must not starve another player's actual position.
            // Keep the first player's own region while replacing its optional neighbor with a required one.
            const auto set = NavMesh::load(dir);
            const size_t two_files = static_cast<size_t>(std::filesystem::file_size(dir / "r0_0.bin") +
                                                        std::filesystem::file_size(dir / "r1_0.bin"));
            const size_t budget = two_files + two_files / 4;
            set.set_region_byte_budget(budget);
            set.begin_touch_batch();
            touch(set, 0);
            touch(set, 1, false);
            set.end_touch_batch();
            const auto first = unread(set, 0), fringe = unread(set, 1);
            assert(first.size() == 1 && fringe.size() == 1);
            set.hand_in(NavMesh::read_region(first.front()));
            set.hand_in(NavMesh::read_region(fringe.front()));
            hold_all(set);
            assert(set.region_held("r0_0") && set.region_held("r1_0"));
            set.begin_touch_batch();
            touch(set, 0);
            touch(set, 1, false);
            touch(set, 2);
            set.end_touch_batch();
            const auto required = unread(set, 2);
            assert(required.size() == 1);
            assert(set.region_held("r0_0") && !set.region_held("r1_0"));
            assert(unread(set, 1).empty());
            set.hand_in(NavMesh::read_region(required.front()));
            hold_all(set);
            assert(set.region_held("r0_0") && set.region_held("r2_0") && !set.region_held("r1_0"));
            assert(set.regions_loaded() == 2 && set.bytes_held() <= budget);
            // Both endpoints have navmesh, but the intermediate region could not fit. That is unavailable
            // navigation, not proof that a wall blocks the target or that a creature should start evading.
            const NavMesh::Point start{1000, 1000, 90}, goal{2 * width + 1000, 1000, 90};
            const auto reads = set.counters().region_reads;
            assert(!set.path(start, goal));
            assert(!set.reaches(start, goal));
            assert(!set.raycast(start, goal));
            assert(aoc::world::plan_nav_way(set, start, goal).way == aoc::world::NavWay::Off);
            assert(set.counters().region_reads == reads);
            assert(set.region_held("r0_0") && set.region_held("r2_0"));
        }
        {
            // Priority also applies before a fringe read finishes, not just to already-loaded regions.
            const auto set = NavMesh::load(dir);
            const size_t two_files = static_cast<size_t>(std::filesystem::file_size(dir / "r0_0.bin") +
                                                        std::filesystem::file_size(dir / "r1_0.bin"));
            set.set_region_byte_budget(two_files + two_files / 4);
            set.begin_touch_batch();
            touch(set, 0);
            touch(set, 1, false);
            set.end_touch_batch();
            const auto first = unread(set, 0), fringe = unread(set, 1);
            assert(first.size() == 1 && fringe.size() == 1);
            auto stale = NavMesh::read_region(fringe.front());
            set.begin_touch_batch();
            touch(set, 0);
            touch(set, 1, false);
            touch(set, 2);
            set.end_touch_batch();
            const auto required = unread(set, 2);
            assert(required.size() == 1 && unread(set, 1).empty());
            set.hand_in(std::move(stale));
            assert(set.read_ahead() == 0);
            set.hand_in(NavMesh::read_region(first.front()));
            set.hand_in(NavMesh::read_region(required.front()));
            hold_all(set);
            assert(set.region_held("r0_0") && set.region_held("r2_0") && !set.region_held("r1_0"));
        }
        {
            // A region can lose demand halfway through sliced tile installation. Drop its partial tiles too;
            // it was never counted as loaded, and must not leave refs or bytes behind after cancellation.
            const auto set = NavMesh::load(dir);
            set.begin_touch_batch();
            touch(set, 0);
            set.end_touch_batch();
            const auto files = unread(set, 0);
            assert(files.size() == 1);
            set.hand_in(NavMesh::read_region(files.front()));
            assert(set.hold_ahead(1));
            assert(set.read_ahead() == 1 && set.tiles() == 1 && set.bytes_held() > 0);
            assert(set.regions_loaded() == 0);
            set.begin_touch_batch();
            touch(set, 1);
            set.end_touch_batch();
            assert(set.read_ahead() == 0 && set.tiles() == 0 && set.bytes_held() == 0);
            assert(set.regions_loaded() == 0);
            const auto next = unread(set, 1);
            assert(next.size() == 1);
            set.hand_in(NavMesh::read_region(next.front()));
            hold_all(set);
            assert(set.region_held("r1_0") && !set.region_held("r0_0"));
            assert(set.regions_loaded() == 1);
        }
        {
            // One region larger than the budget is still usable on its own, without admitting a second one.
            const auto set = NavMesh::load(dir);
            set.set_region_byte_budget(1);
            set.begin_touch_batch();
            touch(set, 0);
            touch(set, 1);
            set.end_touch_batch();
            const auto files = unread(set, 0);
            assert(files.size() == 1 && unread(set, 1).empty());
            set.hand_in(NavMesh::read_region(files.front()));
            hold_all(set);
            assert(set.regions_loaded() == 1 && set.bytes_held() > 1);
            assert(set.covers(1000, 1000) && !set.covers(width + 1000, 1000));
        }
        {
            // Keep hundreds of scattered players' local tiles, rather than every tile in their 169 source
            // regions. The budget cannot hold the whole pack, but every player still has a valid floor.
            const auto set = NavMesh::load(dir, 1);
            const size_t budget = file_bytes / 4;
            set.set_region_byte_budget(budget);
            assert(set.problem().empty() && set.regions() > count);
            const auto chunks = set.region_list();
            const auto sources = set.source_region_list();
            assert(sources.size() == count && chunks.size() > sources.size());
            for (int i = 0; i < count; ++i) {
                assert(sources[i].id == "r" + std::to_string(i) + "_0" && !sources[i].held);
                assert(sources[i].rect[0] == i * width && sources[i].rect[2] == (i + 1) * width);
            }
            const auto point = [](int i) {
                return NavMesh::Point{(i % count) * double(width) + 640, (i / count) * 1280.0 + 640, 90};
            };
            set.begin_touch_batch();
            for (int i = 0; i < players; ++i) {
                const auto p = point(i);
                set.touch_held(p.x, p.y, p.x, p.y);
            }
            set.end_touch_batch();
            for (int i = 0; i < players; ++i) {
                const auto p = point(i);
                const auto files = set.unread(p.x, p.y, p.x, p.y);
                assert(files.size() == 1);
                // Chunk IDs are an implementation detail. Its rectangle must own this player's tile.
                const auto chunk = std::find_if(chunks.begin(), chunks.end(), [&](const auto& r) {
                    return p.x >= r.rect[0] && p.x < r.rect[2] && p.y >= r.rect[1] && p.y < r.rect[3];
                });
                assert(chunk != chunks.end());
                assert(files.front().index);
                assert(std::equal(files.front().rect, files.front().rect + 4, chunk->rect));
                set.hand_in(NavMesh::read_region(files.front()));
            }
            hold_all(set);
            assert(set.regions_loaded() == players && set.tiles() == players);
            const auto ready_sources = set.source_region_list();
            assert(ready_sources.size() == count);
            for (const auto& source : ready_sources) assert(source.held && source.id.find('/') == std::string::npos);
            assert(set.tiles() * 4 < expected_tiles && set.bytes_held() <= budget);
            const auto reads = set.counters().region_reads;
            for (int pass = 0; pass < 4; ++pass) {
                set.begin_touch_batch();
                for (int i = 0; i < players; ++i) {
                    const auto p = point(players - 1 - i);
                    set.touch_held(p.x, p.y, p.x, p.y);
                }
                set.end_touch_batch();
                for (int i = 0; i < players; ++i) {
                    const auto p = point(i);
                    assert(set.unread(p.x, p.y, p.x, p.y).empty());
                    assert(set.covers(p.x, p.y));
                    const auto floor = set.floor(p.x, p.y, p.z);
                    assert(floor && std::abs(*floor) < 30);
                }
                assert(set.tiles() == players && set.bytes_held() <= budget);
                assert(set.counters().region_reads == reads);
            }
        }
        {
            // Invalid interest and query coordinates never reach the streamed spatial index or Detour.
            const auto set = NavMesh::load(dir, 1);
            const double nan = std::numeric_limits<double>::quiet_NaN();
            const double inf = std::numeric_limits<double>::infinity();
            set.begin_touch_batch();
            set.touch_held(nan, 0, nan, 1000);
            set.touch_held(-inf, 0, inf, 1000);
            set.end_touch_batch();
            assert(set.unread(nan, 0, nan, 1000).empty());
            assert(set.unread(-inf, 0, inf, 1000).empty());
            assert(!set.read_area(nan, 0, nan, 1000));
            assert(!set.read_area(1000, 0, 0, 1000));
            assert(!set.covers(inf, 640));
            assert(!set.floor(nan, 640, 90));
            assert(!set.near_mesh({640, nan, 90}));
            assert(!set.path({nan, 640, 90}, {640, 640, 90}));
            assert(!set.reaches({640, 640, 90}, {640, inf, 90}));
            assert(!set.raycast({640, nan, 90}, {640, 640, 90}));
            // The double coordinate is still below INT_MAX tiles, but converting it to Detour's float can
            // round the tile coordinate up to 2^31. Reject it before any float-to-int grid cast.
            const double rounded_limit = (std::numeric_limits<int>::max() - 3.0) * 1280.0;
            assert(!set.path_ready({rounded_limit, 640, 90}, {rounded_limit, 640, 90}));
            assert(set.unread_queries().empty());
            assert(set.regions_loaded() == 0 && set.read_ahead() == 0 && set.unloading() == 0);
            assert(set.tiles() == 0 && set.bytes_held() == 0 && set.counters().region_reads == 0);
            set.begin_touch_batch();
            set.touch_held(640, 640, 640, 640);
            set.end_touch_batch();
            const auto valid = set.unread(640, 640, 640, 640);
            assert(valid.size() == 1);
            set.hand_in(NavMesh::read_region(valid.front()));
            hold_all(set);
            assert(set.floor(640, 640, 90));
        }
        {
            // Eviction removes logical coverage immediately, but physical tile bytes stay charged until the
            // shared pump actually removes them. A one-tile budget cannot free a whole multi-tile chunk at once.
            const auto set = NavMesh::load(dir, 2);
            set.begin_touch_batch();
            set.touch_held(640, 640, 640, 640);
            set.end_touch_batch();
            const auto first = set.unread(640, 640, 640, 640);
            assert(first.size() == 1);
            set.hand_in(NavMesh::read_region(first.front()));
            hold_all(set);
            const size_t old_bytes = set.bytes_held(), old_tiles = set.tiles();
            assert(old_bytes > 0 && old_tiles > 2);
            set.set_region_byte_budget(old_bytes);
            set.begin_touch_batch();
            set.touch_held(640, 640, 640, 640, false);
            set.touch_held(3200, 640, 3200, 640);
            set.end_touch_batch();
            assert(set.unread(3200, 640, 3200, 640).empty());
            assert(set.unloading() == 1 && set.regions_loaded() == 0);
            assert(!set.covers(640, 640));
            assert(set.tiles() == old_tiles && set.bytes_held() == old_bytes);
            assert(set.unread(3200, 640, 3200, 640).empty() && set.unloading() == 1);
            assert(set.hold_ahead(1));
            assert(set.tiles() == old_tiles - 1 && set.bytes_held() > 0 && set.bytes_held() < old_bytes);
            assert(set.unloading() == 1 && set.regions_loaded() == 0);
            assert(set.unread(3200, 640, 3200, 640).empty());
            hold_all(set);
            assert(set.tiles() == 0 && set.bytes_held() == 0 && set.regions_loaded() == 0);
            const auto next = set.unread(3200, 640, 3200, 640);
            assert(next.size() == 1);
            set.hand_in(NavMesh::read_region(next.front()));
            hold_all(set);
            assert(set.regions_loaded() == 1 && set.bytes_held() <= old_bytes);
            assert(set.floor(3200, 640, 90));
        }
        {
            // Cancel a partly installed multi-tile chunk after its player leaves, just as for a whole region.
            const auto set = NavMesh::load(dir, 2);
            set.begin_touch_batch();
            set.touch_held(640, 640, 640, 640);
            set.end_touch_batch();
            const auto files = set.unread(640, 640, 640, 640);
            assert(files.size() == 1);
            set.hand_in(NavMesh::read_region(files.front()));
            assert(set.hold_ahead(1));
            assert(set.read_ahead() == 1 && set.tiles() == 1 && set.bytes_held() > 0);
            assert(set.regions_loaded() == 0);
            set.begin_touch_batch();
            set.touch_held(width + 640, 640, width + 640, 640);
            set.end_touch_batch();
            assert(set.read_ahead() == 0 && set.unloading() == 1 && set.tiles() == 1 && set.bytes_held() > 0);
            assert(set.hold_ahead(1));
            // The installed tile left, but the three uninstalled payloads still wait for budgeted cleanup.
            assert(set.unloading() == 1 && set.tiles() == 0 && set.bytes_held() == 0);
            hold_all(set);
            assert(set.unloading() == 0 && set.tiles() == 0 && set.bytes_held() == 0);
            assert(set.regions_loaded() == 0);
        }
        {
            // Warm a margin around the interaction band, then walk across both chunk and source-region edges.
            // The new interaction band overlaps those warm tiles, so nearby actors retain floors and paths
            // throughout the crossing while the next optional margin can be queued separately.
            const auto set = NavMesh::load(dir, 1);
            set.set_region_byte_budget(static_cast<size_t>(std::filesystem::file_size(dir / "r0_0.bin")) * 3);
            constexpr double radius = 1280, margin = 2560, y = 1920;
            const auto chunks = set.region_list();
            bool warmed = false;
            // Until each source index is ready, admission reserves its conservative full-file bound. Pump the
            // normal snapshots so each completed read makes exact chunk costs available for the next one.
            for (int pass = 0; pass < 8 && !warmed; ++pass) {
                set.begin_touch_batch();
                set.touch_held(3200 - margin, y - margin, 3200 + margin, y + margin, false);
                set.touch_held(3200 - radius, y - radius, 3200 + radius, y + radius);
                set.end_touch_batch();
                for (const auto& file : set.unread(3200 - margin, y - margin, 3200 + margin, y + margin))
                    set.hand_in(NavMesh::read_region(file));
                hold_all(set);
                warmed = true;
                for (const auto& chunk : chunks)
                    if (3200 + margin >= chunk.rect[0] && 3200 - margin < chunk.rect[2] &&
                        y + margin >= chunk.rect[1] && y - margin < chunk.rect[3] && !set.region_held(chunk.id))
                        warmed = false;
            }
            assert(warmed);
            const size_t warm_tiles = set.tiles();
            assert(warm_tiles > 0 && warm_tiles < expected_tiles);
            NavMesh::Point previous{3200, y, 90};
            for (const double x : {3440.0, 3680.0, 3920.0, 4160.0, 4400.0}) {
                set.begin_touch_batch();
                set.touch_held(x - margin, y - margin, x + margin, y + margin, false);
                set.touch_held(x - radius, y - radius, x + radius, y + radius);
                set.end_touch_batch();
                assert(set.unread(x - radius, y - radius, x + radius, y + radius).empty());
                const NavMesh::Point current{x, y, 90};
                assert(aoc::world::plan_nav_way(set, previous, current).way == aoc::world::NavWay::Walk);
                for (const auto& offset : {std::array<double, 2>{-1000, 0}, {1000, 0}, {0, -1000}, {0, 1000}}) {
                    const auto floor = set.floor(x + offset[0], y + offset[1], 90);
                    assert(floor && std::abs(*floor) < 30);
                }
                assert(set.tiles() == warm_tiles && set.counters().region_reads == 0);
                previous = current;
            }
        }
        {
            // SandalCore e3c67e90248481a8e7f7bd0c7464e8de637c25cf,
            // server/worldd/tests/test_worldd_nav_window.cpp:439-470: a newcomer's own chunk must not starve
            // behind the first player's still-required outer ring. Equal-distance centers never trade places.
            const auto set = NavMesh::load(dir, 1);
            const NavMesh::Point first{640, 640, 90}, newcomer{640, 1920, 90};
            const auto chunks = set.region_list();
            const auto id_at = [&](double x, double y) {
                const auto it = std::find_if(chunks.begin(), chunks.end(), [&](const auto& r) {
                    return x >= r.rect[0] && x < r.rect[2] && y >= r.rect[1] && y < r.rect[3];
                });
                assert(it != chunks.end());
                return it->id;
            };
            set.begin_touch_batch();
            set.touch_held(first.x, first.y, first.x, first.y);
            set.end_touch_batch();
            const auto initial = set.unread(first.x, first.y, first.x, first.y);
            assert(initial.size() == 1);
            set.hand_in(NavMesh::read_region(initial.front()));
            hold_all(set);   // the source's shared index is now ready for exact costs of the other chunks
            const size_t budget = set.bytes_held() * 7 / 2;
            set.set_region_byte_budget(budget);
            const auto old_band = [&] { set.touch_held(first.x - 2800, first.y, first.x + 2800, first.y); };
            set.begin_touch_batch();
            old_band();
            set.end_touch_batch();
            for (const auto& file : set.unread(first.x - 2800, first.y, first.x + 2800, first.y))
                set.hand_in(NavMesh::read_region(file));
            hold_all(set);
            assert(set.regions_loaded() == 3 && set.region_held(id_at(3200, 640)));
            set.begin_touch_batch();
            old_band();
            set.touch_held(newcomer.x, newcomer.y, newcomer.x, newcomer.y);
            set.end_touch_batch();
            auto needed = set.unread(newcomer.x, newcomer.y, newcomer.x, newcomer.y);
            assert(needed.empty() && set.unloading() == 1 && !set.region_held(id_at(3200, 640)));
            hold_all(set);
            needed = set.unread(newcomer.x, newcomer.y, newcomer.x, newcomer.y);
            assert(needed.size() == 1);
            set.hand_in(NavMesh::read_region(needed.front()));
            hold_all(set);
            assert(set.region_held(id_at(first.x, first.y)) && set.region_held(id_at(newcomer.x, newcomer.y)));
            for (int pass = 0; pass < 6; ++pass) {
                set.begin_touch_batch();
                if (pass % 2) old_band();
                set.touch_held(newcomer.x, newcomer.y, newcomer.x, newcomer.y);
                if (!(pass % 2)) old_band();
                set.end_touch_batch();
                assert(set.unread(first.x - 2800, first.y, first.x + 2800, first.y).empty());
                assert(set.unread(newcomer.x, newcomer.y, newcomer.x, newcomer.y).empty());
                assert(set.region_held(id_at(first.x, first.y)) && set.region_held(id_at(newcomer.x, newcomer.y)));
                assert(!set.region_held(id_at(3200, 640)));
                assert(set.regions_loaded() == 3 && set.bytes_held() <= budget);
            }
            assert(set.counters().region_reads == 0);
        }
        {
            // A creature's actual floor/path query outside the player's own chunk outranks optional prefetch.
            const auto set = NavMesh::load(dir, 1);
            const NavMesh::Point player{640, 640, 90}, fringe{1280 + 640, 640, 90}, npc{2560 + 640, 640, 90};
            set.begin_touch_batch();
            set.touch_held(player.x, player.y, player.x, player.y);
            set.touch_held(fringe.x, fringe.y, fringe.x, fringe.y, false);
            set.end_touch_batch();
            const auto first = set.unread(player.x, player.y, player.x, player.y);
            assert(first.size() == 1);
            set.hand_in(NavMesh::read_region(first.front()));
            hold_all(set);
            const size_t one_tile_bytes = set.bytes_held();
            assert(one_tile_bytes > 0);
            set.set_region_byte_budget(one_tile_bytes * 5 / 2);
            const auto optional = set.unread(fringe.x, fringe.y, fringe.x, fringe.y);
            assert(optional.size() == 1);
            set.hand_in(NavMesh::read_region(optional.front()));
            hold_all(set);
            assert(set.regions_loaded() == 2);
            assert(!set.floor(npc.x, npc.y, npc.z));   // records demand without doing IO on this query
            set.begin_touch_batch();
            set.touch_held(player.x, player.y, player.x, player.y);
            set.touch_held(fringe.x, fringe.y, fringe.x, fringe.y, false);
            set.end_touch_batch();
            auto needed = set.unread_queries();
            assert(needed.empty() && set.unloading() == 1);
            hold_all(set);
            needed = set.unread_queries();
            assert(needed.size() == 1);
            set.hand_in(NavMesh::read_region(needed.front()));
            hold_all(set);
            const auto floor = set.floor(npc.x, npc.y, npc.z);
            assert(floor && std::abs(*floor) < 30);
            assert(set.covers(player.x, player.y) && !set.covers(fringe.x, fringe.y));
            assert(set.regions_loaded() == 2 && set.bytes_held() <= one_tile_bytes * 5 / 2);
            assert(set.counters().region_reads == 0);
        }
        {
            // Town stages replace streamed tiles on the reader thread too. Changing or removing a stage
            // invalidates the old chunk, then the normal async read installs the new stage or the base floor.
            auto set = NavMesh::load(dir, 1);
            std::vector<std::filesystem::path> stages;
            for (const int height : {300, 600}) {
                NavSoup stage;
                box(stage, 0, 0, height - 50, width, 4000, height);
                aoc::world::NavBuildReport report;
                const auto bytes = aoc::world::build_nav_mesh(stage, 0, 0, width, 4000, agents, 64, 2, report, &grid);
                assert(report.failed_tiles == 0 && report.tiles > 0);
                const auto file = dir / ("town-" + std::to_string(height) + ".bin");
                std::ofstream(file, std::ios::binary)
                    .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
                stages.push_back(file);
            }
            assert(set.overlay("test-town", {stages[0]}));
            set.begin_touch_batch();
            set.touch_held(640, 640, 640, 640);
            set.end_touch_batch();
            const auto initial = set.unread(640, 640, 640, 640);
            assert(initial.size() == 1);
            set.hand_in(NavMesh::read_region(initial.front()));
            hold_all(set);
            const auto town = set.floor(640, 640, 390);
            assert(town && std::abs(*town - 300) < 30);
            const auto reload_query = [&](double near_z) {
                assert(!set.floor(640, 640, near_z));
                set.begin_touch_batch();
                set.end_touch_batch();
                hold_all(set);
                const auto needed = set.unread_queries();
                assert(needed.size() == 1);
                set.hand_in(NavMesh::read_region(needed.front()));
                hold_all(set);
                return set.floor(640, 640, near_z);
            };
            const auto before_change = set.changes();
            assert(set.overlay("test-town", {stages[1]}));
            assert(set.changes() > before_change);
            const auto changed = reload_query(690);
            assert(changed && std::abs(*changed - 600) < 30);
            const auto before_remove = set.changes();
            assert(set.overlay("test-town", {}));
            assert(set.changes() > before_remove);
            const auto base = reload_query(90);
            assert(base && std::abs(*base) < 30);
            assert(set.regions_loaded() == 1 && set.tiles() == 1 && set.counters().region_reads == 0);
        }
        std::filesystem::remove_all(dir);
    }
    {
        // Recast counts heights in 13 bits (1638 m of 20 cm cells). A shape 1500 m down in one corner and a floor 300 m
        // up in another are more than that apart: each tile is measured on its own, so the high floor keeps its height
        // (built over the whole rectangle's heights it came out flat over the deep shape, r3_8 2026-10-06).
        NavSoup soup;
        box(soup, 0, 0, -150000, 500, 500, -149950);    // deep, under the first tile
        box(soup, 2000, 2000, 29950, 4000, 4000, 30000); // a floor 300 m up, tiles away
        aoc::world::NavBuildReport report;
        const auto bytes = aoc::world::build_nav_mesh(soup, 0, 0, 4000, 4000, {aoc::world::retail_nav_agents()[0]}, 64, 2,
                                                      report);
        const auto tall = NavMesh::from_bytes(bytes);
        const auto high = tall.floor(3000, 3000, 30090);
        assert(report.failed_tiles == 0 && high && std::abs(*high - 30000) < 30);
    }
    {
        // Retail's step is 100 cm (AOC/Config/DefaultEngine.ini, RecastNavMesh AgentMaxStepHeight; docs/navmesh.md
        // "Retail's settings"): a 90 cm ledge is walked up, a 300 cm one is not. With the engine's 35 cm the ledge
        // was a wall and the floor on it an island.
        NavSoup soup;
        box(soup, 0, 0, -50, 4000, 4000, 0);
        box(soup, 2000, 0, 0, 4000, 4000, 90);         // a ledge, 90 cm up, from x 2000
        box(soup, 3200, 3200, 90, 3800, 3800, 390);    // on it, a block 300 cm higher
        aoc::world::NavBuildReport report;
        const auto bytes = aoc::world::build_nav_mesh(soup, 0, 0, 4000, 4000, {aoc::world::retail_nav_agents()[0]}, 64, 2,
                                                      report);
        const auto ledge = NavMesh::from_bytes(bytes);
        const auto up = ledge.path({500, 1000, 0}, {3000, 1000, 90});
        assert(up && std::abs(up->back().x - 3000) < 30 && std::abs(up->back().z - 90) < 30);
        const auto block = ledge.path({500, 1000, 0}, {3500, 3500, 390});
        assert(block && std::abs(block->back().z - 390) > 100);   // as near as it gets: the ledge, not the block's top
    }
    {
        // Water (docs/navmesh.md, "Water"): a river's swim volume across the whole floor, 4 m wide, its top 150 cm over
        // the bed. Its floor is water: still a floor under a body standing there, but no walker plans across it. An
        // anti volume over one end makes a dry ford, and the way goes round by it. A river 50 cm deep is waded.
        using aoc::world::NavWaterVolume;
        auto volume = [](NavWaterVolume::Kind kind, double cx, double cy, double cz, double ex, double ey, double ez) {
            NavWaterVolume v;
            v.kind = kind;
            v.center[0] = cx, v.center[1] = cy, v.center[2] = cz;
            v.axes[0][0] = v.axes[1][1] = v.axes[2][2] = 1;
            v.extent[0] = ex, v.extent[1] = ey, v.extent[2] = ez;
            return v;
        };
        const NavWaterVolume river = volume(NavWaterVolume::Kind::Swim, 2000, 2000, 0, 200, 2100, 150);
        const NavWaterVolume ford = volume(NavWaterVolume::Kind::Anti, 2000, 3700, 0, 300, 300, 200);
        auto build_wet = [&](const std::vector<NavWaterVolume>& water, NavSoup soup = {}) {
            if (soup.tris.empty()) box(soup, 0, 0, -50, 4000, 4000, 0);
            aoc::world::NavBuildReport report;
            const auto bytes = aoc::world::build_nav_mesh(soup, 0, 0, 4000, 4000, {aoc::world::retail_nav_agents()[0]}, 64,
                                                          2, report, nullptr, water);
            assert(report.failed_tiles == 0);
            return std::pair{NavMesh::from_bytes(bytes), report};
        };
        const auto [wet, wet_report] = build_wet({river});
        assert(wet_report.water_polys > 0);
        const auto across = wet.path(from, to);
        assert(!across || across->back().x <= 1810);   // as near as it gets: the near bank
        const auto bed = wet.floor(2000, 1000, 90);
        assert(bed && std::abs(*bed) < 30);
        const auto water = wet.polygons(NavMesh::Agent::Default, true);
        assert(!water.empty());
        for (const auto& polygon : water)
            for (const auto& p : polygon) assert(p.x > 1750 && p.x < 2250);
        for (const auto& polygon : wet.polygons())
            for (const auto& p : polygon) assert(p.x < 1850 || p.x > 2150);

        const auto [shallow, shallow_report] = build_wet({volume(NavWaterVolume::Kind::Swim, 2000, 2000, -50, 200, 2100, 100)});
        const auto waded = shallow.path(from, to);
        assert(shallow_report.water_polys > 0 && waded && waded->size() == 2);   // straight through the water
        assert(!shallow.polygons(NavMesh::Agent::Default, true).empty());       // and it is still water

        const auto [forded, forded_report] = build_wet({river, ford});
        const auto round = forded.path(from, to);
        assert(round && std::abs(round->back().x - to.x) < 30 && std::abs(round->back().y - to.y) < 30);
        double furthest = 0;
        for (const auto& p : *round) furthest = std::max(furthest, p.y);
        assert(furthest >= 3390);   // through the ford, y 3400 to 4000

        // The sea: a shore 0 m high to x 2000, then a sea bed 5 m down. The shallows are water, walked (50 cm deep), and
        // past them, deeper than the agent is tall (144 cm), there is no navmesh at all.
        NavSoup coast;
        box(coast, 0, 0, -50, 2000, 4000, 0);
        box(coast, 2000, 0, -550, 4000, 4000, -500);
        const NavWaterVolume sea = volume(NavWaterVolume::Kind::Sea, 3000, 2000, -1000, 1500, 2100, 1050);   // top 50
        const auto [shore, shore_report] = build_wet({sea}, coast);
        assert(shore_report.water_polys > 0);
        assert(shore.floor(1000, 1000, 90));                 // dry land
        assert(shore.floor(1700, 1000, 90));                 // the shallows
        assert(!shore.floor(3000, 1000, -410));              // the deep sea: nothing
        const auto paddle = shore.path({1000, 1000, 90}, {1700, 1000, 90});
        assert(paddle && std::abs(paddle->back().x - 1700) < 30);
        assert(!shore.path({1000, 1000, 90}, {3000, 1000, -410}) ||
               shore.path({1000, 1000, 90}, {3000, 1000, -410})->back().x < 2050);

        // `water_near` (AFK fishing's water check, world/fishing/fishing_water.h): a water floor within the radius,
        // seen from above, and within the span above or below; nothing where the navmesh cannot say.
        assert(wet.water_near({2000, 1000, 90}, 100, 500) == std::optional<bool>(true));    // in the river
        assert(wet.water_near({1000, 1000, 90}, 100, 500) == std::optional<bool>(false));   // the bank, 8 m off
        assert(wet.water_near({1500, 1000, 90}, 100, 500) == std::optional<bool>(false));
        assert(wet.water_near({1500, 1000, 90}, 450, 500) == std::optional<bool>(true));    // reaches the river
        assert(wet.water_near({2000, 1000, 3000}, 100, 500) == std::optional<bool>(false)); // 30 m over it
        assert(wet.water_near({2000, 1000, 3000}, 100, 4000) == std::optional<bool>(true));
        assert(!wet.water_near({50000, 50000, 0}, 100, 500));     // no tile: the navmesh cannot say
        assert(!wet.water_near({2000, 1000, 90}, -1, 500) && !wet.water_near({2000, 1000, 90}, 100, std::nan("")));
        assert(!NavMesh{}.water_near({2000, 1000, 90}, 100, 500));   // no navmesh at all
        assert(shallow.water_near({2000, 1000, 40}, 100, 500) == std::optional<bool>(true));   // waded, still water
        assert(forded.water_near({2000, 3800, 90}, 50, 500) == std::optional<bool>(false));   // the dry ford
        assert(forded.water_near({2000, 2000, 90}, 50, 500) == std::optional<bool>(true));
        assert(shore.water_near({1700, 1000, 40}, 100, 500) == std::optional<bool>(true));    // the shallows
        assert(shore.water_near({1000, 1000, 90}, 100, 500) == std::optional<bool>(false));   // dry land
        // The deep sea has no floor at all, so it is never water here (dry in a set, which covers it; nothing in a file
        // with no tile there): a cast from a shore finds the shallows first.
        assert(shore.water_near({3500, 1000, 40}, 100, 500) != std::optional<bool>(true));
        // The same shore as a set, the live server's format (docs/navmesh.md "The set"): a set covers its region's
        // rectangle whole, so the deep sea there, no tile and no floor, is asked and answers dry -- a cast over it
        // fails (docs/fishing.md "Where you can fish"). Only outside every region can the set not say.
        {
            const aoc::world::NavGrid sea_grid{0, 0};
            aoc::world::NavBuildReport sea_report;
            const auto bytes = aoc::world::build_nav_mesh(coast, 0, 0, 4000, 4000, {aoc::world::retail_nav_agents()[0]},
                                                          64, 2, sea_report, &sea_grid, {sea});
            assert(sea_report.failed_tiles == 0 && sea_report.tiles > 0 && sea_report.water_polys > 0);
            const auto dir = std::filesystem::temp_directory_path() / "aoc-test-nav-water-set";
            std::filesystem::remove_all(dir);
            std::filesystem::create_directories(dir);
            std::ofstream(dir / "r0_0.bin", std::ios::binary)
                .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            std::ofstream(dir / "index.json") << R"({"format": "aoc-nav-set/1", "regions": [)"
                                              << R"({"id": "r0_0", "file": "r0_0.bin", "rect": [0, 0, 4000, 4000], "tiles": )"
                                              << sea_report.tiles << R"(}]})";
            const auto set = NavMesh::load(dir);
            assert(set.problem().empty() && set.regions() == 1);
            assert(set.water_near({1700, 1000, 40}, 100, 500) == std::optional<bool>(true));    // the shallows
            assert(set.water_near({1000, 1000, 90}, 100, 500) == std::optional<bool>(false));   // dry land
            assert(set.covers(3500, 1000));
            assert(set.water_near({3500, 1000, 40}, 100, 500) == std::optional<bool>(false));   // the deep sea: dry
            assert(!set.water_near({50000, 50000, 0}, 100, 500));                               // no region: unknown
        }
    }
    {
        // Heights (docs/navmesh.md, "Heights"): Recast counts a floor in 20 cm cells rounded up and stood ~30 cm over
        // the shapes; settled on them, the floor of a 17 degree ramp is within a few cm of the ramp everywhere.
        NavSoup soup;
        soup.verts = {0, 0, 0, 4000, 0, 1200, 4000, 4000, 1200, 0, 4000, 0};
        soup.tris = {0, 1, 2, 0, 2, 3};
        aoc::world::NavBuildReport report;
        const auto bytes = aoc::world::build_nav_mesh(soup, 0, 0, 4000, 4000, {aoc::world::retail_nav_agents()[0]}, 64, 2,
                                                      report);
        const auto ramp = NavMesh::from_bytes(bytes);
        double worst = 0;
        for (double x = 300; x <= 3700; x += 170)
            for (double y = 300; y <= 3700; y += 230) {
                const auto z = ramp.floor(x, y, 0.3 * x + 50);
                assert(z);
                worst = std::max(worst, std::abs(*z - 0.3 * x));
            }
        std::cout << "ramp: the floor at most " << worst << " cm off the ramp\n";
        assert(worst < 5);
        assert(report.corners_settled > 0 && report.height_error_cm[0] + report.height_error_cm[1] > 0);
    }
    {
        // Landscape holes (docs/navmesh.md, "Landscape holes"): an 8 m landscape of one component, flat at 0, its corner
        // x, y 0-400 cm cut away (tools/pak --terrain-holes: a bit a landscape vertex, a metre apart). The four 2 m
        // quads inside the hole lay no ground; the ones along its edge (3 of their 9 vertices holes) stay.
        const auto dir = std::filesystem::temp_directory_path();
        auto put = [](std::ofstream& out, auto v) { out.write(reinterpret_cast<const char*>(&v), sizeof v); };
        const auto heights_file = dir / "aoc-test-nav-holes-heights.bin";
        {
            std::ofstream out(heights_file, std::ios::binary);
            out.write("AOCTERR1", 8);
            put(out, uint32_t{1});
            for (const double v : {0.0, 0.0, 0.0, 100.0, 100.0, 128.0}) put(out, v);
            for (const uint32_t v : {8u, 2u, 5u, 1u}) put(out, v);   // quads, step, samples, components
            put(out, int32_t{0}), put(out, int32_t{0});
            for (int k = 0; k < 25; ++k) put(out, uint16_t{32768});
        }
        const auto holes_file = dir / "aoc-test-nav-holes.bin";
        {
            std::ofstream out(holes_file, std::ios::binary);
            out.write("AOCHOLE1", 8);
            put(out, uint32_t{1});
            for (const double v : {0.0, 0.0, 0.0, 100.0, 100.0, 128.0}) put(out, v);
            for (const uint32_t v : {8u, 9u, 1u}) put(out, v);   // quads, vertices a side, components
            put(out, int32_t{0}), put(out, int32_t{0});
            std::vector<uint8_t> bits((9 * 9 + 7) / 8, 0);
            for (int j = 0; j <= 4; ++j)
                for (int i = 0; i <= 4; ++i) bits[(j * 9 + i) >> 3] |= static_cast<uint8_t>(1 << ((j * 9 + i) & 7));
            out.write(reinterpret_cast<const char*>(bits.data()), static_cast<std::streamsize>(bits.size()));
        }
        const auto terrain = aoc::world::TerrainHeights::load(heights_file);
        const auto holes = aoc::world::TerrainHoles::load(holes_file.string());
        assert(!terrain.empty() && holes.problem().empty() && holes.components() == 1);
        assert(holes.hole(0, 0) && holes.hole(400, 400) && !holes.hole(500, 400) && !holes.hole(800, 800));
        NavSoup whole, cut;
        aoc::world::append_terrain(whole, terrain, 0, 0, 800, 800);
        aoc::world::append_terrain(cut, terrain, 0, 0, 800, 800, 200.0, &holes);
        // The heights answer up to the component's last sample but one (3 x 3 quads of 2 m here): the hole takes 2 x 2.
        assert(whole.tris.size() / 3 == 18 && whole.tris.size() / 3 - cut.tris.size() / 3 == 8);
        assert(!aoc::world::TerrainHoles::load((dir / "no-such-holes.bin").string()).problem().empty());
        std::filesystem::remove(heights_file);
        std::filesystem::remove(holes_file);
    }
    {
        // Off-mesh ladder link connects an unreachable loft (z=300) to the ground floor (z=0).
        NavSoup soup;
        box(soup, 0, 0, -50, 4000, 4000, 0);          // ground floor
        box(soup, 2200, 1000, 280, 3600, 3000, 300);  // raised loft, no ramp/stairs
        aoc::world::NavBuildReport rep_no_link;
        const auto no_link_bytes = aoc::world::build_nav_mesh(
            soup, 0, 0, 4000, 4000, aoc::world::retail_nav_agents(), 128, 1, rep_no_link);
        const auto nav_no_link = NavMesh::from_bytes(no_link_bytes);
        assert(nav_no_link.reaches({800, 2000, 0}, {3000, 2000, 300}) == false);

        std::vector<aoc::world::NavOffMeshLink> links;
        aoc::world::NavOffMeshLink ladder;
        ladder.start[0] = 2000.f; ladder.start[1] = 2000.f; ladder.start[2] = 0.f;
        ladder.end[0] = 2400.f;   ladder.end[1] = 2000.f;   ladder.end[2] = 300.f;
        ladder.radius_cm = 80.f;
        ladder.bidirectional = true;
        links.push_back(ladder);

        aoc::world::NavBuildReport rep_link;
        const auto link_bytes = aoc::world::build_nav_mesh(
            soup, 0, 0, 4000, 4000, aoc::world::retail_nav_agents(), 128, 1, rep_link, nullptr, {}, links);
        const auto nav_link = NavMesh::from_bytes(link_bytes);
        assert(nav_link.problem().empty() && !nav_link.empty());
        const auto climb_up = nav_link.path({800, 2000, 0}, {3000, 2000, 300});
        const auto climb_down = nav_link.path({3000, 2000, 300}, {800, 2000, 0});
        assert(climb_up && climb_up->size() >= 3 && std::abs(climb_up->back().z - 300.0) < 30.0);
        assert(climb_down && climb_down->size() >= 3 && std::abs(climb_down->back().z) < 30.0);
    }
    {
        // Node platform heights plug a cut-away town bowl on the same world grid.
        const auto dir = std::filesystem::temp_directory_path();
        const auto ph_file = dir / "aoc-test-nav-platform-heights.bin";
        aoc::tests::PlatformHeightsLevel level;
        level.name = "Test_Platform";
        level.origin = {0.0, 0.0, 0.0};
        level.scale = {100.0, 100.0, 100.0};
        level.columns = 21;
        level.rows = 21;
        level.heights.assign(21 * 21, 32768);
        aoc::tests::write_platform_heights(ph_file, {level}, {{77, {0.0, 0.0, 500.0}, 0}});
        aoc::world::PlatformLayout layout;
        layout.guid = 1;
        layout.name = "Test_Platform";
        layout.x0 = 0.0;
        layout.y0 = 0.0;
        layout.component_cm = 2000.0;
        layout.columns = 1;
        layout.rows = 1;
        layout.z = {{0.0, 1000.0}};
        aoc::world::NodePlatforms platforms({{1000.0, 1000.0, 0.0, 0.0, 1, 77}}, {layout});
        auto ph = aoc::world::PlatformHeights::load(ph_file);
        assert(!ph.empty());
        platforms.use_heights(std::move(ph));
        NavSoup soup;
        aoc::world::append_platform_heights(soup, platforms, 0.0, 0.0, 4000.0, 4000.0, 200.0);
        assert(!soup.tris.empty());
        aoc::world::NavBuildReport rep;
        const auto bytes = aoc::world::build_nav_mesh(soup, 0.0, 0.0, 4000.0, 4000.0, aoc::world::retail_nav_agents(),
                                                      128, 1, rep);
        const auto pnav = NavMesh::from_bytes(bytes);
        assert(pnav.problem().empty() && !pnav.empty());
        const auto z = pnav.floor(2000.0, 2000.0, 600.0);
        assert(z && std::abs(*z - 500.0) < 25.0);
        assert(!platforms.overlap_box(90000.0, 90000.0, 95000.0, 95000.0).has_value());
        std::filesystem::remove(ph_file);
    }
    {
        const auto foreign = NavMesh::from_bytes({'n', 'o', 't', ' ', 'a', ' ', 'n', 'a', 'v', 0, 0, 0});
        assert(foreign.empty() && !foreign.problem().empty() && !foreign.path(from, to));
        assert(NavMesh::load("no-such-navmesh.bin").empty());
    }
    std::cout << "test_nav_mesh: ok\n";
    return 0;
}
