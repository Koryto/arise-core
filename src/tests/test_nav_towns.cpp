// Tests NavTowns index loading, per-plot key computation, stage + plot patch
// selection, and live TownNavmesh::apply -> NavMesh::overlay tile swap/rollback.
#include "features/nodes/net/town_navmesh.h"
#include "world/nav_build.h"
#include "world/nav_mesh.h"
#include "world/nav_towns.h"

#include <cassert>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

namespace {

void add_box(aoc::world::NavSoup& soup, double x0, double y0, double z0, double x1, double y1, double z1) {
    const auto b = static_cast<uint32_t>(soup.verts.size() / 3);
    const float v[8][3] = {
        {float(x0), float(y0), float(z0)}, {float(x1), float(y0), float(z0)},
        {float(x1), float(y1), float(z0)}, {float(x0), float(y1), float(z0)},
        {float(x0), float(y0), float(z1)}, {float(x1), float(y0), float(z1)},
        {float(x1), float(y1), float(z1)}, {float(x0), float(y1), float(z1)},
    };
    for (const auto& p : v) soup.verts.insert(soup.verts.end(), p, p + 3);
    const uint32_t tris[] = {
        4, 5, 6, 4, 6, 7,   // top (+z)
        0, 2, 1, 0, 3, 2,   // bottom (-z)
        0, 1, 5, 0, 5, 4,   // front (-y)
        2, 3, 7, 2, 7, 6,   // back (+y)
        1, 2, 6, 1, 6, 5,   // right (+x)
        3, 0, 4, 3, 4, 7,   // left (-x)
    };
    for (uint32_t i : tris) soup.tris.push_back(b + i);
}

std::vector<uint8_t> build_grid_tile(bool wall, bool plot_block) {
    aoc::world::NavSoup soup;
    add_box(soup, 0, 0, -50, 5120, 5120, 0);
    if (wall) add_box(soup, 2400, 0, 0, 2720, 5120, 400);
    if (plot_block) add_box(soup, 0, 2200, 0, 2400, 2800, 400);
    aoc::world::NavBuildReport rep;
    const aoc::world::NavGrid grid{0.0, 0.0};
    return aoc::world::build_nav_mesh(soup, 0, 0, 5120, 5120, aoc::world::retail_nav_agents(), 128, 1, rep, &grid);
}

void write_bytes(const std::filesystem::path& p, const std::vector<uint8_t>& bytes) {
    std::filesystem::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

}  // namespace

int main() {
    using aoc::protocol::emit::NodeLayoutItem;
    using aoc::world::NavMesh;
    using aoc::world::NavTowns;

    // 1. Canonical plot key computation ignores node-owned props and sorts plot asset sets.
    {
        std::vector<NodeLayoutItem> items;
        items.push_back({1, 100, 0, 0, 999, {}});   // node prop (ignored)
        items.push_back({2, 200, 2, 1, 50, {}});    // plot 200
        items.push_back({3, 200, 2, 2, 10, {}});    // plot 200 (unsorted)
        items.push_back({4, 300, 2, 3, 77, {}});    // plot 300
        const auto keys = aoc::world::nav_town_plot_keys(100, items);
        assert(keys.size() == 2);
        assert(keys.at(200) == "10,50");
        assert(keys.at(300) == "77");
    }

    // 2. Live TownNavmesh::apply swaps stage wall in and restores open ground on stage 0.
    const auto dir = std::filesystem::temp_directory_path() /
                     ("aoc-test-nav-towns-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(dir / "towns" / "TestTown");

    const auto base_open = build_grid_tile(/*wall=*/false, /*plot_block=*/false);
    const auto stage3_wall = build_grid_tile(/*wall=*/true, /*plot_block=*/false);
    const auto plot_patch = build_grid_tile(/*wall=*/true, /*plot_block=*/true);

    write_bytes(dir / "r0_0.bin", base_open);
    write_bytes(dir / "towns" / "TestTown" / "stage_3.bin", stage3_wall);
    write_bytes(dir / "towns" / "TestTown" / "plot_200_alt.bin", plot_patch);

    std::ofstream(dir / "index.json")
        << "{\"format\":\"aoc-nav-set/1\",\"regions\":[{\"id\":\"r0_0\",\"file\":\"r0_0.bin\",\"rect\":[0,0,5120,5120],\"tiles\":8}]}\n";
    std::ofstream(dir / "towns" / "index.json") << R"({
  "format": "aoc-nav-towns/1",
  "towns": [
    {
      "node_guid": "100",
      "name": "TestTown",
      "stages": {
        "0": { "files": [], "plots": {"200": "10,50"} },
        "3": { "files": ["TestTown/stage_3.bin"], "plots": {"200": "10,50"} }
      },
      "plot_patches": {
        "200": { "99": "TestTown/plot_200_alt.bin" }
      }
    }
  ]
})";

    auto nav = NavMesh::load(dir);
    assert(nav.problem().empty() && !nav.empty());
    aoc::net::TownNavmesh towns;
    towns.load(dir);
    assert(towns.size() == 1);

    // Base world: straight path across x=2560 reaches b.
    const NavMesh::Point a{500, 2500, 0}, b{4500, 2500, 0};
    assert(nav.reaches(a, b) == true);

    // Advance to stage 3 (Village wall across x=2400..2720): b is now unreachable and path stops at wall.
    std::vector<NodeLayoutItem> stage3_default{{1, 200, 2, 0, 10, {}}, {2, 200, 2, 1, 50, {}}};
    assert(towns.apply(nav, 100, "TestTown", 3, stage3_default));
    assert(nav.reaches(a, b) == false);
    const auto blocked = nav.path(a, b);
    assert(blocked && blocked->back().x < 2450.0);

    // Plot 200 switches to alternate building ("99") blocking y=2200..2800 on the west side.
    const NavMesh::Point c{1200, 500, 0}, d{1200, 4500, 0};
    assert(nav.reaches(c, d) == true);
    std::vector<NodeLayoutItem> stage3_alt{{1, 200, 2, 0, 99, {}}};
    assert(towns.apply(nav, 100, "TestTown", 3, stage3_alt));
    assert(nav.reaches(c, d) == false);

    // Drop back to stage 0 (empty overlay): base world tiles return and both paths are reachable again.
    assert(towns.apply(nav, 100, "TestTown", 0, stage3_default));
    assert(nav.reaches(a, b) == true);
    assert(nav.reaches(c, d) == true);

    std::filesystem::remove_all(dir);
    std::cout << "test_nav_towns: ok\n";
    return 0;
}
