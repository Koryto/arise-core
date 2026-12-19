// Structure collision and the ground it makes with the landscape
// (world/structure_collision.h, world/world_ground.h), on small files
// written here in `tools/pak --collision`'s own shape: a box, a rock open
// underneath, a slab filled underneath, a mirrored ramp and a null area, on a
// flat landscape written in `tools/pak --terrain`'s; and a cave room's shell,
// open above, with another room's floor over its ceiling.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "tests/collision_test_files.h"
#include "world/structure_collision.h"
#include "world/ground_warmer.h"
#include "world/terrain_heights.h"
#include "world/world_ground.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

using aoc::world::GroundAgent;
using aoc::world::GroundStep;
using aoc::world::SettleReach;
using aoc::world::StructureCollision;
using aoc::world::TerrainHeights;
using aoc::world::WorldGround;

using aoc::test_files::at;
using aoc::test_files::box;
using aoc::test_files::profile_prism;
using aoc::test_files::TestMesh;
using aoc::test_files::TestPlacement;
using aoc::test_files::TestTile;
using aoc::test_files::write_collision;
using aoc::test_files::write_flat_terrain;

namespace {

// A four-sided pyramid with no floor: apex (0, 0, 300) over the square
// [-200, 200]^2 at z 0, its sides looking out -- a rock sunk into the ground.
TestMesh open_rock() {
    TestMesh m{"rock", {-200, -200, 0, 200, -200, 0, 200, 200, 0, -200, 200, 0, 0, 0, 300}, {}};
    m.i = {0, 1, 4, 1, 2, 4, 2, 3, 4, 3, 0, 4};
    return m;
}

// A wedge rising 100 along x over [0, 400] x [-100, 100]: a 14 deg ramp,
// closed.
TestMesh ramp() {
    TestMesh m{"ramp", {0, -100, 0, 400, -100, 0, 400, 100, 0, 0, 100, 0, 400, -100, 100, 400, 100, 100}, {}};
    m.i = {0, 2, 1, 0, 3, 2,      // floor, looking down
           0, 1, 4, 3, 5, 2,      // the sides
           1, 2, 5, 1, 5, 4,      // the back wall, +x
           0, 4, 5, 0, 5, 3};     // the slope, looking up and back
    return m;
}

// A cave room's shell, open as the cave kit's are: its ceiling over
// [-300, 300]^2 at z 400 looking down into the room, and one wall at x -300
// looking in, standing 0..1600 -- so the shell's bounds reach 12 m over its
// ceiling, where another room of the same cave can be.
TestMesh cave_room() {
    TestMesh m{"cave_room",
               {-300, -300, 400, 300, -300, 400, 300, 300, 400, -300, 300, 400,
                -300, -300, 0, -300, 300, 0, -300, 300, 1600, -300, -300, 1600},
               {}};
    m.i = {0, 3, 2, 0, 2, 1, 4, 5, 6, 4, 6, 7};
    return m;
}

bool close(double value, double expected, double tolerance = 0.05) { return std::abs(value - expected) <= tolerance; }

}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const auto dir = std::filesystem::temp_directory_path();
    const auto file = dir / "aoc-collision-test.bin";
    const auto terrain_file = dir / "aoc-collision-test-terrain.bin";
    const uint32_t solid = StructureCollision::kNavRelevant;
    // Tile (0, 0): the box, 200 x 200 x 100 at (1000, 1000), z 50..150; the
    // open rock at (3000, 1000) sunk 50 into the ground; a slab filled
    // underneath at (5000, 1000) floating at 400..420; the ramp mirrored to
    // rise along -x from (8000, 1000); a null area at (10000, 1000).
    // Tile (-1, 0): a box reaching into tile (0, 0) from x -25500..+100.
    const std::vector<TestMesh> meshes = {box("box", 50), open_rock(), ramp(), box("null", 100)};
    std::vector<TestTile> tiles = {
        {0, 0, {{0, solid, at(1000, 1000, 100, 2, 2, 1)},
                {1, solid, at(3000, 1000, -50)},
                {0, solid | StructureCollision::kFillUnderneath, at(5000, 1000, 410, 1, 1, 0.2f)},
                {2, solid, at(8000, 1000, 0, -1, 1, 1)},
                {3, StructureCollision::kNullArea, at(10000, 1000, 0)}}},
        {-1, 0, {{0, solid, at(12900, 2000, 50, 256, 1, 1)}}},
    };
    write_collision(file, meshes, tiles);
    write_flat_terrain(terrain_file);
    {
        const auto c = StructureCollision::load(file);
        assert(c.problem().empty() && !c.empty() && c.mesh_count() == 4 && c.tile_count() == 2);
        assert(c.mesh_name(2) == "ramp" && c.mesh_name(9).empty());
        double box_region[4];
        assert(!c.region(box_region));
        // Through the box: one stretch, 50..150, its top flat.
        auto s = c.column(1000, 1000);
        assert(s.size() == 1 && close(s[0].bottom, 50) && close(s[0].top, 150) && s[0].top_normal_z > 0.999f);
        assert(c.mesh_name(s[0].mesh) == "box");
        assert(c.column(1150, 1000).empty() && c.column(1000, 1101).empty());
        // On the box's edge and corner, still one stretch: the triangles
        // sharing the edge are one surface.
        assert(c.column(1000, 1000.0).size() == 1 && c.column(1100, 1100).size() == 1);
        // The open rock: out through its side without coming in, so solid
        // from its own bottom, -50, to the side's height there.
        s = c.column(3000, 1000);
        assert(s.size() == 1 && close(s[0].bottom, -50) && close(s[0].top, 250));
        s = c.column(3100, 1000);   // halfway down a side: 300 * 0.5 - 50
        assert(s.size() == 1 && close(s[0].top, 100) && s[0].top_normal_z > 0.5f && s[0].top_normal_z < 0.6f);
        // The slab filled underneath: physical queries keep the slab itself (400..420) so
        // stacked multi-story floors and cave rooms underneath stay open (#544, #1297);
        // requesting fill_underneath explicitly extends it to -infinity.
        s = c.column(5000, 1000);
        assert(s.size() == 1 && close(s[0].bottom, 400) && close(s[0].top, 420));
        StructureCollision::Filter with_fill{};
        with_fill.fill_underneath = true;
        s = c.column(5000, 1000, with_fill);
        assert(s.size() == 1 && std::isinf(s[0].bottom) && s[0].bottom < 0 && close(s[0].top, 420));
        // The mirrored ramp rises along -x: at x 7900, 25 up; its top still
        // a floor looking up.
        s = c.column(7900, 1000);
        assert(s.size() == 1 && close(s[0].bottom, 0) && close(s[0].top, 25) && s[0].top_normal_z > 0.96f);
        // The null area is no solid, unless asked for.
        assert(c.column(10000, 1000).empty());
        assert(!c.inside(10000, 1000, 0) && c.inside(10000, 1000, 0, {StructureCollision::kNullArea, 0}));
        // A placement from tile (-1, 0) reaching into tile (0, 0).
        s = c.column(50, 2000);
        assert(s.size() == 1 && close(s[0].top, 100));
        // Filters: requiring a flag nothing has leaves nothing.
        assert(c.column(1000, 1000, {StructureCollision::kGatherable, 0}).empty());
        // A segment into the box's side stops at its face, looking back at it.
        const double a[3] = {700, 1000, 100}, b[3] = {1000, 1000, 100};
        auto hit = c.segment(a, b);
        assert(hit && close(hit->fraction, 200.0 / 300.0, 1e-4) && close(hit->x, 900) && hit->nx < -0.999f);
        assert(c.mesh_name(hit->mesh) == "box");
        // From inside out it is not stopped, and over the top it misses.
        const double c0[3] = {1000, 1000, 100}, c1[3] = {1300, 1000, 100};
        assert(!c.segment(c0, c1));
        const double o0[3] = {700, 1000, 151}, o1[3] = {1300, 1000, 151};
        assert(!c.segment(o0, o1));
        assert(c.inside(1000, 1000, 100) && !c.inside(1000, 1000, 151));
        // A box round the box's side touches it; one in the open, or above every placement, touches nothing.
        const double t_lo[3] = {850, 950, 90}, t_hi[3] = {950, 1050, 110};
        assert(c.touches(t_lo, t_hi, {}));
        const double f_lo[3] = {20000, 20000, 0}, f_hi[3] = {20100, 20100, 100};
        assert(!c.touches(f_lo, f_hi, {}));
        const double u_lo[3] = {850, 950, 500}, u_hi[3] = {1150, 1050, 600};
        assert(!c.touches(u_lo, u_hi, {}));
        assert(!c.touches(t_lo, t_hi, {StructureCollision::kGatherable, 0}));
        // Never false where a segment inside the box hits: every segment over a grid that hits has its box touched.
        int hits = 0;
        for (double x0 = -200; x0 <= 13200; x0 += 350)
            for (double y0 = 600; y0 <= 2400; y0 += 300)
                for (double z0 = -60; z0 <= 460; z0 += 130) {
                    const double sa[3] = {x0, y0, z0}, sb[3] = {x0 + 410, y0 + 170, z0 + 35};
                    if (!c.segment(sa, sb)) continue;
                    ++hits;
                    const double lo[3] = {std::min(sa[0], sb[0]), std::min(sa[1], sb[1]), std::min(sa[2], sb[2])};
                    const double hi[3] = {std::max(sa[0], sb[0]), std::max(sa[1], sb[1]), std::max(sa[2], sb[2])};
                    assert(c.touches(lo, hi, {}));
                }
        assert(hits > 0);
        const auto stats = c.stats();
        assert(stats.tiles_loaded == 2 && stats.meshes_loaded == 4 && stats.placements_loaded == 6);
        std::cout << "Columns, segments and filters read the placed meshes as solids\n";
    }
    {
        // Read ahead (`prefetch`): the same tiles and meshes the queries read, built outside the lock; a query after
        // finds them read and answers the same; a second prefetch reads nothing.
        const auto c = StructureCollision::load(file);
        const auto before = c.column(1000, 1000);
        const auto fresh = StructureCollision::load(file);
        const auto read = fresh.prefetch(-100000, -100000, 100000, 100000);
        assert(read.tiles == 2 && read.meshes == 4);
        const auto stats = fresh.stats();
        assert(stats.tiles_loaded == 2 && stats.meshes_loaded == 4 && stats.placements_loaded == 6);
        const auto after = fresh.column(1000, 1000);
        assert(after.size() == before.size());
        for (size_t i = 0; i < after.size(); ++i) assert(after[i].bottom == before[i].bottom && after[i].top == before[i].top);
        assert(fresh.stats().tiles_loaded == 2);
        const auto again = fresh.prefetch(-100000, -100000, 100000, 100000);
        assert(again.tiles == 0 && again.meshes == 0);
        // The warmer reads it on its own thread.
        const auto warmed = StructureCollision::load(file);
        aoc::world::GroundWarmer warmer(warmed, 100000);
        warmer.want({{1000, 1000}});
        warmer.drain();
        assert(warmer.tiles_read() == 2 && warmer.meshes_read() == 4 && warmed.stats().tiles_loaded == 2);
        warmer.stop();
        std::cout << "Read ahead outside the lock, the same floors after; the warmer does it on its own thread\n";
    }
    {
        const auto c = StructureCollision::load(file);
        const auto terrain = TerrainHeights::load(terrain_file);
        assert(terrain.ground(1000, 1000) && close(*terrain.ground(1000, 1000), 0));
        const WorldGround ground(&terrain, &c);
        // The landscape under the box: its top at 0, 50 of room under the
        // box; the box's top at 150, open sky over it.
        auto f = ground.floors(1000, 1000);
        assert(f.size() == 2 && f[0].terrain && close(f[0].z, 0) && close(f[0].headroom_cm, 50) &&
               !f[1].terrain && close(f[1].z, 150) && std::isinf(f[1].headroom_cm));
        // Beside it, the landscape alone; over the open rock, the rock's top
        // swallows the landscape inside it.
        f = ground.floors(1300, 1000);
        assert(f.size() == 1 && f[0].terrain && f[0].normal_z > 0.999f);
        f = ground.floors(3000, 1000);
        assert(f.size() == 1 && !f[0].terrain && close(f[0].z, 250));
        const GroundAgent agent;
        // Feet over the box stand on it, and feet 30 m over it fall onto it;
        // feet inside it are pushed out of its top; feet under it stand on
        // the landscape, where there is no room for the agent.
        assert(close(ground.settle(1000, 1000, 160, agent)->z, 150));
        assert(close(ground.settle(1000, 1000, 152, agent)->z, 150));
        assert(close(ground.settle(1000, 1000, 146, agent)->z, 150));   // within 5 cm under: on it
        assert(close(ground.settle(1000, 1000, 100, agent)->z, 150));
        assert(close(ground.settle(1000, 1000, 3000, agent)->z, 150));
        assert(!ground.settle(1000, 1000, 4000, agent));   // past reach.down_cm
        const SettleReach strict{3700, 700, true};
        const auto under = ground.settle(1000, 1000, 10, agent);
        assert(under && under->terrain && close(under->z, 0) && close(under->headroom_cm, 50));
        assert(!ground.settle(1000, 1000, 10, agent, strict));
        // On the open rock's steep side (56 deg), the agent cannot stand:
        // strict finds nothing, the fallback the side itself; feet in the
        // rock are pushed out of the side.
        assert(!ground.settle(3100, 1000, 100, agent, strict));
        assert(close(ground.settle(3100, 1000, 100, agent)->z, 100));
        assert(close(ground.settle(3100, 1000, 0, agent)->z, 100));
        // A creature buried under the landscape rises to it; one 8 m under
        // it is past reach.rise_cm.
        assert(close(ground.settle(1300, 1000, -300, agent)->z, 0));
        assert(!ground.settle(1300, 1000, -800, agent));
        // The slab at 400..420 carries kFillUnderneath, which physical queries
        // do not extend to -inf (default fill_underneath=false): the landscape
        // underneath keeps 400 cm of headroom, while opt-in fill_underneath=true
        // buries it so only the slab's top is a floor.
        f = ground.floors(5000, 1000);
        assert(f.size() == 2 && close(f[0].z, 0) && close(f[0].headroom_cm, 400) && close(f[1].z, 420));
        aoc::world::GroundOptions fill_opt;
        fill_opt.filter.fill_underneath = true;
        const WorldGround filled_ground(&terrain, &c, fill_opt);
        f = filled_ground.floors(5000, 1000);
        assert(f.size() == 1 && close(f[0].z, 420));
        // Walking at the box: stopped short of it by a wall.
        auto w = ground.step(500, 1000, 0, 1500, 1000, agent);
        assert(!w.ok && w.stop == GroundStep::Stop::Wall && w.x < 900 - agent.radius_cm + 1 && close(w.feet_z, 0));
        assert(c.mesh_name(w.mesh) == "box");
        // Walking up the ramp: each probe rises with it, and stands on top.
        w = ground.step(8200, 1000, 0, 7700, 1000, agent);
        assert(w.ok && close(w.x, 7700) && close(w.feet_z, 75));
        // Off its high end, a 100 cm drop: a step, allowed. A smaller step
        // is a ledge.
        w = ground.step(7650, 1000, 87.5, 7500, 1000, agent);
        assert(w.ok && close(w.feet_z, 0));
        GroundAgent small = agent;
        small.step_cm = 40;
        w = ground.step(7650, 1000, 87.5, 7500, 1000, small);
        assert(!w.ok && w.stop == GroundStep::Stop::Ledge && w.x > 7599);
        // A creature caught in the box stands on it before it goes
        // anywhere; off its 150 cm edge is a ledge.
        w = ground.step(1050, 1000, 60, 1050, 1000, agent);
        assert(w.ok && close(w.feet_z, 150));
        w = ground.step(1050, 1000, 60, 1400, 1000, agent);
        assert(!w.ok && w.stop == GroundStep::Stop::Ledge && close(w.feet_z, 150) && w.x <= 1100.001);
        // A spawn placed inside the open rock, whose point no agent stands
        // on, comes out beside it; one on the box's top stays put; one
        // falling onto it lands on it; one in the ground under the box,
        // with no room there, comes out from under it, 75 cm across, the
        // nearest ring clear of it.
        auto p = ground.place(3000, 1000, 0, agent);
        assert(p && p->floor.terrain && close(p->floor.z, 0) && std::hypot(p->x - 3000, p->y - 1000) <= 200.001);
        p = ground.place(1000, 1000, 150, agent);
        assert(p && close(p->x, 1000) && close(p->floor.z, 150));
        p = ground.place(1000, 1000, 2000, agent);
        assert(p && close(p->x, 1000) && close(p->floor.z, 150));
        p = ground.place(1000, 1050, -10, agent);
        assert(p && p->floor.terrain && p->y > 1100 && close(std::hypot(p->x - 1000, p->y - 1050), 75) && close(p->floor.z, 0));
        // `climb` takes the nearest floor within a step: the ramp's top, not
        // the landscape it buries.
        const auto on_ramp = ground.climb(7900, 1000, 0, agent);
        assert(on_ramp && !on_ramp->terrain && close(on_ramp->z, 25));
        assert(!ground.climb(1000, 1000, 0, agent));   // the landscape under the box: no room; the box: too high
        // Without structures, the landscape alone; without either, nothing.
        const WorldGround bare(&terrain, nullptr);
        assert(bare.floors(1000, 1000).size() == 1 && !bare.blocked(std::array<double, 3>{500, 1000, 0}.data(),
                                                                     std::array<double, 3>{1500, 1000, 0}.data()));
        const WorldGround none(nullptr, nullptr);
        assert(none.floors(1000, 1000).empty() && !none.settle(1000, 1000, 0));
        std::cout << "Floors, settling and walks put the box, the rock and the ramp under the agent's feet\n";
    }
    {
        // A cave room open above, with a slab -- another room's floor -- 6 m
        // over its ceiling, inside the shell's bounds: the ceiling is a
        // ceiling 3 m thick, not rock up to the top of the bounds, so the
        // slab is a floor with room over it and a creature on it stands there.
        const auto cave_file = dir / "aoc-collision-cave.bin";
        write_collision(cave_file, {cave_room(), box("slab", 50)},
                        {{0, 0, {{0, solid, at(12000, 1000, 0)}, {1, solid, at(12000, 1000, 1000, 2, 2, 0.3f)}}}});
        const auto c = StructureCollision::load(cave_file);
        const auto s = c.column(12000, 1000);
        assert(s.size() == 2 && close(s[0].bottom, 400) && close(s[0].top, 700) && s[0].top_normal_z == 0.0f);
        assert(close(s[1].bottom, 985) && close(s[1].top, 1015) && s[1].top_normal_z > 0.999f);
        assert(c.inside(12000, 1000, 500) && !c.inside(12000, 1000, 900) && !c.inside(12000, 1000, 1020));
        // Under the ceiling, the room: open down to the landscape.
        assert(!c.inside(12000, 1000, 200));
        const auto terrain = TerrainHeights::load(terrain_file);
        const WorldGround ground(&terrain, &c);
        const auto on_slab = ground.settle(12000, 1000, 1015);
        assert(on_slab && close(on_slab->z, 1015) && std::isinf(on_slab->headroom_cm));
        const auto in_room = ground.settle(12000, 1000, 100);
        assert(in_room && in_room->terrain && close(in_room->z, 0) && close(in_room->headroom_cm, 400));
        std::cout << "A cave room's shell is open: its ceiling a ceiling, the room under it, another over it\n";
    }
    {
        // A narrow chamfer between two flats, 20 cm up over 12 cm (59 deg,
        // normal 0.51, steeper than the 52 the agent stands on), on a floating
        // platform at z 500: `climb` crosses it, for an agent stands on both
        // sides a radius away. Probe transects on New Aela's structures (collision_probe --floors):
        // 18004.3 to 18019.1 over ~11 cm, 21110 to 21132 over ~12 cm, 21147.6 to 21138.2 over ~6 cm.
        const std::vector<TestMesh> lip_meshes = {
            profile_prism("chamfer", {{-300, 0}, {-6, 0}, {6, 20}, {300, 20}}),
            profile_prism("wide ramp", {{-600, 0}, {-150, 0}, {150, 480}, {600, 480}}),
            profile_prism("edge", {{-300, 0}, {-6, 0}, {6, 20}, {20, 20}})};
        const std::vector<TestTile> lip_tiles = {
            {0, 0, {{0, StructureCollision::kNavRelevant, at(5000, 5000, 500)},
                    {1, StructureCollision::kNavRelevant, at(5000, 8000, 500)},
                    {2, StructureCollision::kNavRelevant, at(5000, 11000, 500)}}}};
        const auto lip_file = dir / "aoc-collision-lip.bin";
        write_collision(lip_file, lip_meshes, lip_tiles);
        const auto c = StructureCollision::load(lip_file);
        const auto terrain = TerrainHeights::load(terrain_file);
        assert(c.problem().empty() && !c.empty());
        const WorldGround ground(&terrain, &c);
        const GroundAgent agent;
        const double min_normal_z = std::cos(agent.max_slope_deg * 3.14159265358979 / 180.0);
        // The chamfer's own floor is too steep to stand on...
        auto top_floor = [&](double x, double y) {
            const auto all = ground.floors(x, y);
            return all.back();
        };
        const auto steep = top_floor(5000, 5000);
        assert(!steep.terrain && close(steep.z, 510) && steep.normal_z < min_normal_z);
        assert(!WorldGround::standable(steep, agent));
        // ...and `climb` crosses it, from either flat, with feet on it.
        auto up = ground.climb(5000, 5000, 505, agent);
        assert(up && close(up->z, 510));
        up = ground.climb(5000, 5000, 515, agent);
        assert(up && close(up->z, 510));
        // The flats either side are standable as before.
        auto flat = ground.climb(4900, 5000, 500, agent);
        assert(flat && close(flat->z, 500));
        flat = ground.climb(5100, 5000, 520, agent);
        assert(flat && close(flat->z, 520));
        // A wide ramp of 58 deg: its sides are the ramp, not standable.
        const auto ramp_floor = top_floor(5000, 8000);
        assert(ramp_floor.normal_z < min_normal_z && close(ramp_floor.z, 740));
        assert(!ground.climb(5000, 8000, 740, agent));
        // A chamfer with no floor beyond it (the platform ends 14 cm on, the landscape is 500 down): refused.
        assert(!ground.climb(5000, 11000, 510, agent));
        std::cout << "A narrow chamfer between two flats is climbed; a wide ramp and an edge are not\n";
    }
    {
        // Regression #544/#1297 (stacked SM_Aela_Floor_02 slabs carrying kFillUnderneath),
        // #508/#764/#1066 (landscape visibility hole over a cave mouth), and
        // #573/#1191 (85 cm stair/ledge step onto a ramp spanning >100 cm over a 50 cm probe).
        const auto nav_file = dir / "aoc-collision-nav-regressions.bin";
        const auto holes_file = dir / "aoc-collision-nav-holes.bin";
        // Floor slab 1000 x 1000 x 60 cm, stair ramp rising from z=85 at x=0 to z=285 at x=400 (26.6 deg),
        // and a 120 cm wall taller than step_cm (100 cm).
        TestMesh stair_step{"stair_step",
                            {0, -200, 0, 400, -200, 0, 400, 200, 0, 0, 200, 0,
                             0, -200, 85, 0, 200, 85, 400, -200, 285, 400, 200, 285},
                            {0, 2, 1, 0, 3, 2,          // bottom
                             0, 4, 5, 0, 5, 3,          // front riser 0..85 at x=0 (-x)
                             1, 2, 7, 1, 7, 6,          // back wall (+x)
                             0, 1, 6, 0, 6, 4,          // -y side
                             3, 5, 7, 3, 7, 2,          // +y side
                             4, 6, 7, 4, 7, 5}};        // walkable ramp 85..285 (+z)
        const std::vector<TestMesh> rmeshes = {box("slab", 50), stair_step};
        // 1) Multi-story hall at (2000, 2000): floor 1 at 100..160, floor 2 at 1900..1960 (both kFillUnderneath).
        // 2) Cave floor under holed landscape at (6000, 2000), z=-60..-20 (under flat landscape z=0).
        // 3) Stair step at (10000, 2000): riser +85 cm onto 26.6 deg ramp (a 50 cm probe spans +110 cm!).
        // 4) Wall at (14000, 2000): 0..120 cm (taller than 100 cm step -> must still block!).
        const uint32_t filled = solid | StructureCollision::kFillUnderneath;
        const std::vector<TestTile> rtiles = {
            {0, 0, {{0, filled, at(2000, 2000, 130, 10, 10, 0.6f)},
                    {0, filled, at(2000, 2000, 1930, 10, 10, 0.6f)},
                    {0, solid, at(6000, 2000, -40, 10, 10, 0.4f)},
                    {1, solid, at(10000, 2000, 0)},
                    {0, solid, at(14000, 2000, 60, 2, 4, 1.2f)}}}};
        write_collision(nav_file, rmeshes, rtiles);
        // Write AOCHOLE1 file punching a visibility hole around (6000, 2000) (quads 510, scale 100 cm, origin 0,0).
        {
            const uint32_t ver = 1, quads = 510, side = 511, count = 1;
            const double origin[3] = {0, 0, 0}, scale[3] = {100, 100, 100};
            const int32_t base[2] = {0, 0};
            std::vector<uint8_t> bits((static_cast<size_t>(side) * side + 7) / 8, 0);
            for (int y = 16; y <= 24; ++y)
                for (int x = 56; x <= 64; ++x) {
                    const size_t k = static_cast<size_t>(y) * side + static_cast<size_t>(x);
                    bits[k >> 3] |= static_cast<uint8_t>(1u << (k & 7));
                }
            std::ofstream out(holes_file, std::ios::binary);
            out.write("AOCHOLE1", 8);
            out.write(reinterpret_cast<const char*>(&ver), 4);
            out.write(reinterpret_cast<const char*>(origin), sizeof origin);
            out.write(reinterpret_cast<const char*>(scale), sizeof scale);
            out.write(reinterpret_cast<const char*>(&quads), 4);
            out.write(reinterpret_cast<const char*>(&side), 4);
            out.write(reinterpret_cast<const char*>(&count), 4);
            out.write(reinterpret_cast<const char*>(base), sizeof base);
            out.write(reinterpret_cast<const char*>(bits.data()), static_cast<std::streamsize>(bits.size()));
        }
        const auto c = StructureCollision::load(nav_file);
        const auto terrain = TerrainHeights::load(terrain_file);
        const auto holes = aoc::world::TerrainHoles::load(holes_file);
        assert(!c.empty() && !terrain.empty() && !holes.empty() && holes.components() == 1);
        assert(holes.hole(6000, 2000) && !holes.hole(2000, 2000) && !holes.hole(-50000, -50000));

        WorldGround ground(&terrain, &c);
        ground.use_holes(&holes);
        const GroundAgent agent;

        // 1) Multi-story hall: lower floor at z=160 stays standable & walkable beneath filled upper floor at z=1960.
        const auto lower = ground.settle(2000, 2000, 162, agent);
        assert(lower && close(lower->z, 160) && lower->headroom_cm > 1700 && WorldGround::standable(*lower, agent));
        const auto hall_walk = ground.step(1700, 2000, 160, 2300, 2000, agent);
        assert(hall_walk.ok && close(hall_walk.feet_z, 160));

        // 2) Cave mouth under visibility hole: landscape z=0 is removed inside the hole, so walking from outside
        // onto the cave floor at z=-20 does not float up onto the uncut landscape or get cramped under it.
        assert(!ground.landscape_z(6000, 2000).has_value());
        const auto cave = ground.settle(6000, 2000, -18, agent);
        assert(cave && !cave->terrain && close(cave->z, -20) && std::isinf(cave->headroom_cm));
        const auto into_cave = ground.step(5550, 2000, 0, 6000, 2000, agent);
        assert(into_cave.ok && close(into_cave.feet_z, -20));

        // 3) Stair step +85 cm onto 26.6 deg ramp: walkable despite low ray and 50 cm coarse probe spanning >100 cm.
        const auto up_stairs = ground.step(9970, 2000, 0, 10200, 2000, agent);
        assert(up_stairs.ok && close(up_stairs.feet_z, 185, 1.0));

        // 4) Real 120 cm wall still stops the agent.
        const auto into_wall = ground.step(13700, 2000, 0, 14000, 2000, agent);
        assert(!into_wall.ok && into_wall.stop == GroundStep::Stop::Wall);

        std::cout << "Multi-story fill, cave-mouth visibility holes, and 85 cm stair steps all pass\n";
    }
    {
        // Hollow cliff/mountain shells enclosing interior dungeon floors (Lost Abyss #1102, Briarhome Cave)
        // and secondary cave landscapes (Ursine Caves #916/#938).
        const auto shell_file = dir / "aoc-collision-shell.bin";
        const auto sec_file = dir / "aoc-secondary-landscape.bin";
        const std::vector<TestMesh> smeshes = {box("cliff", 500), box("floor", 100)};
        // 1) Hollow mountain/cliff shell at (3000, 3000): z = -1000..+15000 (160 m tall, >= 120 m threshold)
        //    enclosing interior room floor at z = 500..540 and ceiling at z = 1200..1240.
        // 2) Solid boulder at (9000, 3000): z = -1000..+1000 (20 m tall) enclosing ONLY bare landscape (z=0):
        //    must stay solid so creatures do not clip inside rocks on bare landscape.
        const std::vector<TestTile> stiles = {
            {0, 0, {{0, solid, at(3000, 3000, 7000, 2, 2, 16)},
                    {1, solid, at(3000, 3000, 520, 4, 4, 0.2f)},
                    {1, solid, at(3000, 3000, 1220, 4, 4, 0.2f)},
                    {0, solid, at(9000, 3000, 0, 1, 1, 2)}}}};
        write_collision(shell_file, smeshes, stiles);
        // Write a 4x4-quad secondary cave landscape at (15000, 3000), z = -500 (5 m under flat z=0 landscape).
        {
            std::ofstream out(sec_file, std::ios::binary);
            out.write("AOCSLND1", 8);
            const uint32_t ver = 1, count = 1, quads = 4, samples = 5;
            const double origin[3] = {14800.0, 2800.0, -500.0}, scale[3] = {100.0, 100.0, 100.0}, yaw = 0.0;
            const uint8_t has_holes = 0;
            out.write(reinterpret_cast<const char*>(&ver), 4);
            out.write(reinterpret_cast<const char*>(&count), 4);
            out.write(reinterpret_cast<const char*>(origin), sizeof origin);
            out.write(reinterpret_cast<const char*>(scale), sizeof scale);
            out.write(reinterpret_cast<const char*>(&yaw), sizeof yaw);
            out.write(reinterpret_cast<const char*>(&quads), 4);
            out.write(reinterpret_cast<const char*>(&samples), 4);
            out.write(reinterpret_cast<const char*>(&has_holes), 1);
            const std::vector<uint16_t> h(samples * samples, 32768);
            out.write(reinterpret_cast<const char*>(h.data()), static_cast<std::streamsize>(h.size() * 2));
        }
        const auto c = StructureCollision::load(shell_file);
        const auto terrain = TerrainHeights::load(terrain_file);
        const auto sec = aoc::world::SecondaryLandscapes::load(sec_file);
        assert(!c.empty() && !terrain.empty() && !sec.empty() && sec.components() == 1);
        WorldGround ground(&terrain, &c);
        ground.use_secondary_landscapes(&sec);
        const GroundAgent agent;

        // 1) Inside hollow cliff shell: dungeon floor z=540 stays standable & walkable; cliff top z=15000 stays intact.
        const auto room = ground.settle(3000, 3000, 545, agent);
        assert(room && !room->terrain && close(room->z, 540) && close(room->headroom_cm, 660, 1.0) &&
               WorldGround::standable(*room, agent));
        const auto walk_in = ground.step(2800, 3000, 540, 3200, 3000, agent);
        assert(walk_in.ok && close(walk_in.feet_z, 540));
        const auto cliff_top = ground.settle(3000, 3000, 15010, agent);
        assert(cliff_top && close(cliff_top->z, 15000));

        // 2) Boulder over bare landscape only: landscape z=0 remains buried inside the solid boulder.
        const auto bf = ground.floors(9000, 3000);
        assert(bf.size() == 1 && close(bf[0].z, 1000));

        // 3) Secondary cave landscape under main landscape: stands and walks on z=-500 without rising to z=0.
        const auto cave_floor = ground.settle(15000, 3000, -495, agent);
        assert(cave_floor && cave_floor->terrain && close(cave_floor->z, -500) &&
               WorldGround::standable(*cave_floor, agent));
        const auto cave_walk = ground.step(14900, 3000, -500, 15100, 3000, agent);
        assert(cave_walk.ok && close(cave_walk.feet_z, -500));

        std::cout << "Hollow cliff interiors and secondary cave landscapes settle and walk cleanly\n";
    }
    {
        // Non-watertight ComplexAsSimple meshes (e.g. SM_SBCitadel_WallPetal_A at Citadel of Steel Bloom):
        //   1. Unpaired underside face below a closed walkway + upper ledge (down 100, down 425, up 820, down 1040, up 1110)
        //      must preserve the walkable floor at 820 (220 cm headroom) and ledge at 1110 rather than swallowing them.
        //   2. Close unpaired underside face (down 100, down 150, up 250) merges downward without burying the top at 250.
        //   3. Unpaired upper face over an open room (down 100, up 200, up 300, down 550, up 650, up 750) keeps the room
        //      300..550 open instead of filling back to p.lo[2] through the walkway.
        //   4. Balanced nested convex hulls (down 100, down 120, up 180, up 200) still collapse to one solid [100..200].
        const auto sheet = [](TestMesh& m, double z, bool up) {
            const uint32_t base = static_cast<uint32_t>(m.v.size() / 3);
            const float fz = static_cast<float>(z);
            m.v.insert(m.v.end(), {-200.f, -200.f, fz, 200.f, -200.f, fz, 200.f, 200.f, fz, -200.f, 200.f, fz});
            if (up) m.i.insert(m.i.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
            else m.i.insert(m.i.end(), {base, base + 2, base + 1, base, base + 3, base + 2});
        };
        TestMesh petal_hover{"petal_hover", {}, {}};
        sheet(petal_hover, 100, false);
        sheet(petal_hover, 425, false);
        sheet(petal_hover, 820, true);
        sheet(petal_hover, 1040, false);
        sheet(petal_hover, 1110, true);

        TestMesh close_down{"close_down", {}, {}};
        sheet(close_down, 100, false);
        sheet(close_down, 150, false);
        sheet(close_down, 250, true);

        TestMesh petal_room{"petal_room", {}, {}};
        sheet(petal_room, 100, false);
        sheet(petal_room, 200, true);
        sheet(petal_room, 300, true);
        sheet(petal_room, 550, false);
        sheet(petal_room, 650, true);
        sheet(petal_room, 750, true);

        TestMesh nested{"nested", {}, {}};
        sheet(nested, 100, false);
        sheet(nested, 120, false);
        sheet(nested, 180, true);
        sheet(nested, 200, true);

        const auto nw_file = dir / "aoc-collision-nonwatertight.bin";
        write_collision(nw_file, {petal_hover, close_down, petal_room, nested},
                        {{0, 0, {{0, solid, at(2000, 6000, 0)},
                                 {1, solid, at(4000, 6000, 0)},
                                 {2, solid, at(6000, 6000, 0)},
                                 {3, solid, at(8000, 6000, 0)}}}});
        const auto c = StructureCollision::load(nw_file);
        const auto terrain = TerrainHeights::load(terrain_file);
        const WorldGround ground(&terrain, &c);
        // 1. Walkway at 820 preserved with 220 cm headroom under [1040..1110], unpaired down 100 capped at 400.
        auto s = c.column(2000, 6000);
        assert(s.size() == 3 && close(s[0].bottom, 100) && close(s[0].top, 400) && s[0].top_normal_z == 0.0f);
        assert(close(s[1].bottom, 425) && close(s[1].top, 820) && s[1].top_normal_z > 0.999f);
        assert(close(s[2].bottom, 1040) && close(s[2].top, 1110) && s[2].top_normal_z > 0.999f);
        const auto on_petal = ground.settle(2000, 6000, 823);
        assert(on_petal && close(on_petal->z, 820) && close(on_petal->headroom_cm, 220));
        // 2. Close unpaired down extends bottom down to 100 without burying top at 250.
        s = c.column(4000, 6000);
        assert(s.size() == 1 && close(s[0].bottom, 100) && close(s[0].top, 250) && s[0].top_normal_z > 0.999f);
        // 3. Unpaired upper face at 750 stays on [550..750] and leaves the room 300..550 open.
        s = c.column(6000, 6000);
        assert(s.size() == 2 && close(s[0].bottom, 100) && close(s[0].top, 300) && s[0].top_normal_z > 0.999f);
        assert(close(s[1].bottom, 550) && close(s[1].top, 750) && s[1].top_normal_z > 0.999f);
        assert(!c.inside(6000, 6000, 400) && c.inside(6000, 6000, 650));
        const auto in_petal_room = ground.settle(6000, 6000, 304);
        assert(in_petal_room && close(in_petal_room->z, 300) && close(in_petal_room->headroom_cm, 250));
        // 4. Balanced nested hulls still collapse to one solid [100..200].
        s = c.column(8000, 6000);
        assert(s.size() == 1 && close(s[0].bottom, 100) && close(s[0].top, 200) && s[0].top_normal_z > 0.999f);
        std::cout << "Non-watertight multi-part meshes preserve walkable floors and open rooms\n";
    }
    {
        // A missing, foreign or cut-short file is an empty one that answers
        // nothing.
        const auto missing = StructureCollision::load(dir / "aoc-no-such-collision.bin");
        assert(missing.empty() && missing.problem().empty() && missing.column(0, 0).empty());
        std::ofstream(dir / "aoc-collision-foreign.bin") << "not a collision file, not at all, no indeed, nothing like one";
        const auto foreign = StructureCollision::load(dir / "aoc-collision-foreign.bin");
        assert(foreign.empty() && foreign.problem() == "not a version 1 collision file");
        write_collision(dir / "aoc-collision-cut.bin", meshes, tiles, 25600.0, 200);
        const auto cut = StructureCollision::load(dir / "aoc-collision-cut.bin");
        assert(cut.empty() && !cut.problem().empty());
        const double a[3] = {0, 0, 0}, b[3] = {100, 0, 0};
        assert(!cut.segment(a, b) && !cut.inside(0, 0, 0) && cut.stats().tiles_loaded == 0);
        std::cout << "A missing, foreign or cut-short file answers nothing\n";
    }
    {
        // Concurrent cold-miss lazy loading and hot shared-lock reads across 8 worker threads:
        // verifies shared_mutex lock upgrades and thread-local QueryScratch produce exact results.
        const auto c = StructureCollision::load(file);
        std::vector<std::thread> workers;
        for (int t = 0; t < 8; ++t) {
            workers.emplace_back([&, t] {
                for (int i = 0; i < 150; ++i) {
                    if ((i + t) % 17 == 0) (void)c.prefetch(-25600, 0, 12000, 4000);
                    const auto col = c.column(1000, 1000);
                    assert(col.size() == 1 && close(col[0].bottom, 50) && close(col[0].top, 150));
                    const auto cr = c.crossings(3000, 1000);
                    assert(!cr.empty());
                    const double lo[3] = {900, 900, 40}, hi[3] = {1100, 1100, 160};
                    assert(c.touches(lo, hi, StructureCollision::Filter{}));
                    const double a[3] = {800, 1000, 100}, b[3] = {1200, 1000, 100};
                    const auto hit = c.segment(a, b);
                    assert(hit && close(hit->x, 900));
                }
            });
        }
        for (auto& w : workers) w.join();
        assert(c.stats().tiles_loaded == 2 && c.stats().meshes_loaded >= 2);
        std::cout << "Concurrent shared-lock queries and cold-miss upgrades stay consistent\n";
    }
    for (const auto* name : {"aoc-collision-test.bin", "aoc-collision-test-terrain.bin", "aoc-collision-foreign.bin", "aoc-collision-cut.bin",
                             "aoc-collision-cave.bin", "aoc-collision-lip.bin",
                             "aoc-collision-nav-regressions.bin", "aoc-collision-nav-holes.bin",
                             "aoc-collision-shell.bin", "aoc-secondary-landscape.bin",
                             "aoc-collision-nonwatertight.bin"})
        std::filesystem::remove(dir / name);
    std::cout << "structure_collision: all checks passed\n";
    return 0;
}
