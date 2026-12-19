// A failed streamed read stays unavailable, then recovers after its demand-batch cooldown. Cover both a
// failed first index scan and a payload read that fails after the shared index was already built.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "world/nav_build.h"
#include "world/nav_mesh.h"

#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

using aoc::world::NavMesh;
using aoc::world::NavSoup;

namespace {
void box(NavSoup& soup, float x0, float y0, float z0, float x1, float y1, float z1) {
    const auto base = static_cast<uint32_t>(soup.verts.size() / 3);
    for (int i = 0; i < 8; ++i)
        soup.verts.insert(soup.verts.end(), {(i & 1) ? x1 : x0, (i & 2) ? y1 : y0, (i & 4) ? z1 : z0});
    const int faces[6][4] = {{0, 2, 3, 1}, {4, 5, 7, 6}, {0, 4, 6, 2}, {1, 3, 7, 5}, {0, 1, 5, 4}, {2, 6, 7, 3}};
    const float mx = (x0 + x1) / 2, my = (y0 + y1) / 2, mz = (z0 + z1) / 2;
    for (const auto& f : faces)
        for (const auto& t : {std::array<int, 3>{f[0], f[1], f[2]}, std::array<int, 3>{f[0], f[2], f[3]}}) {
            const float* a = &soup.verts[(base + t[0]) * 3];
            const float* b = &soup.verts[(base + t[1]) * 3];
            const float* c = &soup.verts[(base + t[2]) * 3];
            const float ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
            const float vx = c[0] - a[0], vy = c[1] - a[1], vz = c[2] - a[2];
            const float dot = (uy * vz - uz * vy) * ((a[0] + b[0] + c[0]) / 3 - mx) +
                              (uz * vx - ux * vz) * ((a[1] + b[1] + c[1]) / 3 - my) +
                              (ux * vy - uy * vx) * ((a[2] + b[2] + c[2]) / 3 - mz);
            if (dot >= 0) soup.tris.insert(soup.tris.end(), {base + t[0], base + t[1], base + t[2]});
            else soup.tris.insert(soup.tris.end(), {base + t[0], base + t[2], base + t[1]});
        }
}

void write_bytes(const std::filesystem::path& file, const std::vector<uint8_t>& bytes) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    assert(out.good());
}

void demand(const NavMesh& nav, const std::vector<NavMesh::Point>& points) {
    nav.begin_touch_batch();
    for (const auto& point : points) nav.touch_held(point.x, point.y, point.x, point.y);
    nav.end_touch_batch();
}

std::vector<NavMesh::RegionFile> unread(const NavMesh& nav, NavMesh::Point point) {
    return nav.unread(point.x, point.y, point.x, point.y);
}

void install(const NavMesh& nav, const NavMesh::RegionFile& file) {
    nav.hand_in(NavMesh::read_region(file));
    for (int tick = 0; nav.read_ahead() && tick < 1024; ++tick) assert(nav.hold_ahead(128));
    assert(nav.read_ahead() == 0);
}

void floor_is_zero(const NavMesh& nav, NavMesh::Point point) {
    const auto floor = nav.floor(point.x, point.y, point.z);
    assert(floor && std::abs(*floor) < 30);
}
}  // namespace

int main() {
    NavSoup soup;
    box(soup, 0, 0, -50, 3840, 4000, 0);
    const aoc::world::NavGrid grid{0, 0};
    const std::vector<aoc::world::NavAgentSpec> agents{aoc::world::retail_nav_agents()[0]};
    aoc::world::NavBuildReport report;
    const auto bytes = aoc::world::build_nav_mesh(soup, 0, 0, 3840, 4000, agents, 64, 2, report, &grid);
    assert(report.failed_tiles == 0 && report.tiles > 1);
    const auto dir = std::filesystem::temp_directory_path() / "aoc-test-nav-retry";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const auto source = dir / "r0_0.bin";
    write_bytes(source, bytes);
    std::ofstream(dir / "index.json") << R"({"format":"aoc-nav-set/1","regions":[{"id":"r0_0",)"
                                     << R"("file":"r0_0.bin","rect":[0,0,3840,4000],"tiles":)"
                                     << report.tiles << "}]}";
    const NavMesh::Point first{640, 640, 90}, second{3200, 3200, 90};
    {
        // The lazy source index has not been scanned when load returns. A broken first read must not cache
        // an empty resident chunk or retain call_once's first error after the source file is repaired.
        const auto nav = NavMesh::load(dir, 1);
        assert(nav.problem().empty() && !nav.empty());
        demand(nav, {first});
        const auto failed = unread(nav, first);
        assert(failed.size() == 1 && failed.front().index);
        std::filesystem::resize_file(source, 16);   // magic/version/agent count remain; agent header is gone
        nav.hand_in(NavMesh::read_region(failed.front()));
        assert(nav.read_ahead() == 0 && nav.regions_loaded() == 0 && nav.tiles() == 0 && nav.bytes_held() == 0);
        assert(!nav.covers(first.x, first.y) && !nav.floor(first.x, first.y, first.z));
        write_bytes(source, bytes);
        for (int batch = 1; batch < 30; ++batch) {
            demand(nav, {first});
            assert(unread(nav, first).empty());
            assert(nav.regions_loaded() == 0 && nav.bytes_held() == 0);
        }
        demand(nav, {first});
        const auto retry = unread(nav, first);
        assert(retry.size() == 1 && retry.front().index != failed.front().index);
        install(nav, retry.front());
        assert(nav.regions_loaded() == 1 && nav.tiles() == 1);
        floor_is_zero(nav, first);
        assert(nav.counters().region_reads == 0);
    }
    {
        // A later payload can disappear after its source index was validated. Already-held neighboring tiles
        // remain usable; after repair, a fresh index and the same cooldown let the failed chunk recover.
        const auto nav = NavMesh::load(dir, 1);
        demand(nav, {first});
        const auto initial = unread(nav, first);
        assert(initial.size() == 1);
        install(nav, initial.front());
        floor_is_zero(nav, first);
        const size_t held = nav.bytes_held();
        demand(nav, {first, second});
        const auto failed = unread(nav, second);
        assert(failed.size() == 1 && failed.front().index == initial.front().index);
        std::filesystem::resize_file(source, 16);
        nav.hand_in(NavMesh::read_region(failed.front()));
        assert(nav.read_ahead() == 0 && nav.regions_loaded() == 1 && nav.tiles() == 1);
        assert(nav.bytes_held() == held && !nav.covers(second.x, second.y));
        floor_is_zero(nav, first);
        write_bytes(source, bytes);
        for (int batch = 1; batch < 30; ++batch) {
            demand(nav, {first, second});
            assert(unread(nav, second).empty());
            assert(nav.regions_loaded() == 1 && nav.bytes_held() == held);
        }
        demand(nav, {first, second});
        const auto retry = unread(nav, second);
        assert(retry.size() == 1 && retry.front().index != failed.front().index);
        install(nav, retry.front());
        assert(nav.regions_loaded() == 2 && nav.tiles() == 2);
        floor_is_zero(nav, first);
        floor_is_zero(nav, second);
        assert(nav.counters().region_reads == 0);
    }
    {
        // A larger payload budget can raise Detour's startup capacity too. The index deliberately overstates
        // the tile count to exercise table sizing without writing a huge file; its actual payload is unchanged.
        std::ofstream(dir / "index.json") << R"({"format":"aoc-nav-set/1","regions":[{"id":"r0_0",)"
                                         << R"("file":"r0_0.bin","rect":[0,0,3840,4000],"tiles":300000}]})";
        const auto nav = NavMesh::load(dir, 1);
        demand(nav, {first});
        assert(unread(nav, first).empty());
        nav.set_region_byte_budget(6144ull * 1024 * 1024);
        const auto file = unread(nav, first);
        assert(file.size() == 1);
        install(nav, file.front());
        floor_is_zero(nav, first);
    }
    std::filesystem::remove_all(dir);
    std::cout << "test_nav_mesh_retry: ok\n";
}
