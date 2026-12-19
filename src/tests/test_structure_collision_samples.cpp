// Structure collision on real extracted samples: two cuts of the game's own
// collision (`tools/pak --collision <file> x0 y0 x1 y1`) and of the heights
// under them (design generator), committed in fixtures/collision so
// this runs without Git LFS (docs/structure-collision.md, "Fixtures"):
//
//   kraken  Kraken's Belly, a cave 30 m under the landscape whose floor is
//           SM_Riverlands_Rock_Flat01 and whose roof is cavern rocks
//   aela    the Aela ruins at the Riverlands start: floors, stairs, rubble
//
// and where the user's own client stood there on 2026-10-03
// (fixtures/collision/user-positions.tsv, its feet: z less 97.9 cm).
//
//   1. Every position settles within 30 cm of where the client stood but
//      three in the ruins (a crate's edge, a jump), and none is inside a
//      structure; the heights file alone has 0 of 61 in the cave and 208 of
//      285 in the ruins.
//   2. The cave's roof rocks block a pawn but are not navigation-relevant,
//      so retail's own navmesh -- `Filter{kNavRelevant}` -- has nothing over
//      the cave floor; ours, by default, has the roof.
//   3. The walks the client made between saves a few metres apart, a
//      creature makes too, but where the client's capsule rested on a
//      rock's edge over its steep side (28 of 33 in the cave, 146 of 151 in
//      the ruins): retail's navmesh, its floor drawn in by the agent's
//      radius, has nothing there either. A walk on the cave's floor stays on
//      it, and stops at a rock pile in the way.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "world/structure_collision.h"
#include "world/terrain_heights.h"
#include "world/world_ground.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

using aoc::world::GroundStep;
using aoc::world::StructureCollision;
using aoc::world::TerrainHeights;
using aoc::world::WorldGround;

namespace {

struct Point {
    double x = 0, y = 0, feet = 0;
    std::string when;
};

std::map<std::string, std::vector<Point>> user_positions(const std::filesystem::path& file) {
    std::map<std::string, std::vector<Point>> out;
    std::ifstream in(file);
    std::string line;
    bool header = true;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        if (header) {
            header = false;
            continue;
        }
        std::stringstream s(line);
        std::string region, x, y, feet, when;
        std::getline(s, region, '\t');
        std::getline(s, x, '\t');
        std::getline(s, y, '\t');
        std::getline(s, feet, '\t');
        std::getline(s, when, '\t');
        out[region].push_back({std::stod(x), std::stod(y), std::stod(feet), when});
    }
    return out;
}

std::string short_name(const std::string& path) {
    const auto dot = path.rfind('.');
    return dot == std::string::npos ? path : path.substr(dot + 1);
}

struct Counts {
    int settled = 0, bare = 0, inside = 0;
};

Counts check(const std::vector<Point>& points, const StructureCollision& c, const WorldGround& ground,
             const WorldGround& bare) {
    Counts n;
    for (const auto& p : points) {
        const auto f = ground.settle(p.x, p.y, p.feet);
        if (f && std::abs(f->z - p.feet) <= 30) ++n.settled;
        const auto b = bare.settle(p.x, p.y, p.feet);
        if (b && std::abs(b->z - p.feet) <= 30) ++n.bare;
        if (c.inside(p.x, p.y, p.feet + 10)) ++n.inside;
    }
    return n;
}

}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const std::filesystem::path dir = AOC_TEST_COLLISION_FIXTURES;
    const auto users = user_positions(dir / "user-positions.tsv");
    const auto& kraken_points = users.at("kraken");
    const auto& aela_points = users.at("aela");
    assert(kraken_points.size() == 61 && aela_points.size() == 285);

    const auto kraken = StructureCollision::load(dir / "kraken.bin");
    const auto kraken_terrain = TerrainHeights::load(dir / "kraken-terrain.bin");
    const auto aela = StructureCollision::load(dir / "aela.bin");
    const auto aela_terrain = TerrainHeights::load(dir / "aela-terrain.bin");
    assert(kraken.problem().empty() && !kraken.empty() && aela.problem().empty() && !aela.empty());
    assert(kraken_terrain.size() == 2 && aela_terrain.size() == 2);
    double box[4];
    assert(kraken.region(box) && box[0] == -1859200 && box[3] == 715400);
    assert(aela.region(box) && box[0] == -803600 && box[3] == 626600);

    // 1. Where the client stood.
    {
        const WorldGround ground(&kraken_terrain, &kraken), bare(&kraken_terrain, nullptr);
        const auto n = check(kraken_points, kraken, ground, bare);
        std::printf("Kraken's Belly: %d of 61 settled within 30 cm, %d on the heights file alone, %d inside\n", n.settled, n.bare, n.inside);
        assert(n.settled == 61 && n.bare == 0 && n.inside == 0);
        // The cave's floor, 30 m under the landscape.
        const auto& first = kraken_points.front();
        const auto f = ground.settle(first.x, first.y, first.feet);
        assert(f && !f->terrain && short_name(kraken.mesh_name(f->mesh)) == "SM_Riverlands_Rock_Flat01");
        assert(*kraken_terrain.ground(first.x, first.y) - f->z > 2900);
    }
    {
        const WorldGround ground(&aela_terrain, &aela), bare(&aela_terrain, nullptr);
        const auto n = check(aela_points, aela, ground, bare);
        std::printf("Aela ruins: %d of 285 settled within 30 cm, %d on the heights file alone, %d inside\n", n.settled, n.bare, n.inside);
        assert(n.settled >= 282 && n.bare <= 208 && n.inside == 0);
    }

    // 2. The cave's roof: blocking, not navigation-relevant.
    {
        const auto& first = kraken_points.front();
        int roof = 0;
        for (const auto& s : kraken.column(first.x, first.y))
            if (s.bottom > first.feet + 100 && (s.flags & StructureCollision::kNavRelevant) == 0) ++roof;
        assert(roof > 0);
        const StructureCollision::Filter retail{StructureCollision::kNavRelevant, StructureCollision::kNullArea};
        for (const auto& s : kraken.column(first.x, first.y, retail)) assert(s.top < first.feet + 100);
        const WorldGround ours(&kraken_terrain, &kraken);
        const auto f = ours.settle(first.x, first.y, first.feet);
        assert(f && f->headroom_cm < 2000);   // the roof, some 15 m up
        std::printf("Kraken's Belly: its roof is %d placements over the floor, none of them navigation-relevant\n", roof);
    }

    // 3. Walks.
    for (const auto* which : {"kraken", "aela"}) {
        const bool cave = std::string(which) == "kraken";
        const auto& c = cave ? kraken : aela;
        const auto& t = cave ? kraken_terrain : aela_terrain;
        const auto& points = cave ? kraken_points : aela_points;
        const WorldGround ground(&t, &c);
        int pairs = 0, walked = 0;
        const auto t0 = std::chrono::steady_clock::now();
        for (size_t k = 1; k < points.size(); ++k) {
            const auto& a = points[k - 1];
            const auto& b = points[k];
            const double d = std::hypot(b.x - a.x, b.y - a.y);
            // Walking pace between two saves, on the same floor or a step off it.
            if (d < 50 || d > 600 || std::abs(b.feet - a.feet) > 100) continue;
            ++pairs;
            const auto w = ground.step(a.x, a.y, a.feet, b.x, b.y);
            if (w.ok && std::abs(w.feet_z - b.feet) <= 30) ++walked;
        }
        const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / std::max(pairs, 1);
        std::printf("%s: %d of %d walks the client made between saves, a creature makes too (%.0f us each)\n", which, walked, pairs, us);
        assert(pairs >= 20 && walked >= pairs * 8 / 10);
    }
    {
        // Walking 20 m from the first position in eight directions: never off
        // the cave's floor onto the landscape 30 m over it, and eastwards a
        // rock pile stands in the way some 15 m on.
        const WorldGround ground(&kraken_terrain, &kraken);
        const auto& first = kraken_points.front();
        int stopped = 0;
        for (int k = 0; k < 8; ++k) {
            const double a = k * 3.14159265358979 / 4;
            const auto w = ground.step(first.x, first.y, first.feet, first.x + 2000 * std::cos(a), first.y + 2000 * std::sin(a));
            assert(w.feet_z > first.feet - 100 && w.feet_z < first.feet + 100);
            if (!w.ok) ++stopped;
            if (k == 0) {
                assert(!w.ok && w.stop == GroundStep::Stop::Wall && w.fraction > 0.7 && w.fraction < 0.8);
                assert(short_name(kraken.mesh_name(w.mesh)) == "SM_Riverlands_Rock_Piles08");
            }
        }
        std::printf("Kraken's Belly: of 8 walks of 20 m, %d stopped, none off the cave's floor\n", stopped);
        assert(stopped >= 1 && stopped <= 4);
    }
    std::cout << "structure_collision_samples: all checks passed\n";
    return 0;
}
