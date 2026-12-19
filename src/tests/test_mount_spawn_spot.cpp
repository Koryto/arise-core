// Where a summoned mount stands (world/creature_ground.h `mount_spawn_spot`;
// docs/mounts.md "Where a summoned mount stands"): its capsule centre on the
// floor under its spawn point, a player's standing height over it -- on flat
// ground the rider's own height, at the foot of a slope the slope's, out of
// a rock, and the rider's height where the files know nothing, or do not hold
// what a rider on a floor stands on; never in the air under a rider who is. On
// files the test writes itself, as test_creature_ground does; GameServer needs
// a live database, so its call site is pinned by its text. Round 18 bug 12: up a
// steep slope, a rider in the open has the mount looked for from the
// landscape's surface, never on a cliff mesh buried in the hill, and a
// dismissed mount's run-off follows the ground (`mount_summon_spot`,
// `mount_run_off_z`).
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "tests/collision_test_files.h"
#include "tests/source_pins.h"
#include "world/contender_ground.h"
#include "world/creature_ground.h"
#include "world/monster_definition.h"
#include "world/structure_collision.h"
#include "world/terrain_heights.h"
#include "world/world_ground.h"

#include <array>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

using namespace aoc::world;

using aoc::test_files::at;
using aoc::test_files::box;
using aoc::test_files::TestMesh;
using aoc::test_files::TestTile;
using aoc::test_files::write_collision;
using aoc::test_files::write_terrain;

namespace {
bool close(double value, double expected, double tolerance = 0.5) { return std::abs(value - expected) <= tolerance; }
}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const auto dir = std::filesystem::temp_directory_path();
    const auto file = dir / "aoc-mount-spawn-spot-test.bin";
    const auto terrain_file = dir / "aoc-mount-spawn-spot-test-terrain.bin";
    const uint32_t solid = StructureCollision::kNavRelevant;
    // A rock 3 x 3 m and 2 m tall standing on the landscape at (0, 0), as in test_creature_ground,
    // and a slab 40 x 40 m with its top 1050 cm under the landscape at (-20000, 5000), which is at -80 there,
    // and a ledge 4 x 4 m and 6 m tall at (5000, 5000), its top at 600 (the rider who steps off it, below).
    write_collision(file, {box("rock", 50)},
                    {{0, 0, {{0, solid, at(0, 0, 100, 3, 3, 2)}, {0, solid, at(-20000, 5000, -1180, 40, 40, 1)},
                             {0, solid, at(5000, 5000, 300, 4, 4, 6)}}}});
    // The landscape rises 40 cm per 100 m along x, level at x = 0: 40 cm at
    // x = 10000, the order of the 35.41 cm retail's Raptor summon stood over its rider.
    // Past y = 30000 it climbs 571 cm per 100 m along y: 35.4 cm over a summon's 620 cm.
    std::array<double, 121> heights{};
    for (int j = 0; j < 11; ++j)
        for (int i = 0; i < 11; ++i) heights[j * 11 + i] = 40.0 * (i - 5) + (j > 8 ? 571.0 * (j - 8) : 0.0);
    write_terrain(terrain_file, heights);
    const auto structures = StructureCollision::load(file);
    const auto terrain = TerrainHeights::load(terrain_file);
    assert(structures.problem().empty() && !structures.empty() && !terrain.empty());
    const WorldGround ground(&terrain, &structures);
    const double standing = kPlayerStandingHeightCm;
    const double radius = 22.0;   // kDefaultNpcBodyRadiusCm, world/npc.h

    {
        // Flat floor, the rider on it: the rider's own height.
        const auto m = mount_spawn_spot(ground, 0, 5000, standing, radius);
        assert(m.known && close(m.z, standing) && close(m.x, 0) && close(m.y, 5000));
        std::cout << "A mount on flat ground stands at its rider's height\n";
    }
    {
        // Up the slope from a rider on the level: the slope's floor, not the rider's z.
        const auto m = mount_spawn_spot(ground, 10000, 5000, standing, radius);
        assert(m.known && close(m.z, 40.0 + standing) && close(m.dz_cm, 40.0, 1.0));
        // Down it from a rider higher up: down onto it, never in the air.
        const auto d = mount_spawn_spot(ground, 0, 5000, 40.0 + standing, radius);
        assert(d.known && close(d.z, standing));
        std::cout << "A mount on a slope stands on the slope's floor\n";
    }
    {
        // The spawn point inside the rock: out of it, onto its top or beside it, never inside.
        const auto m = mount_spawn_spot(ground, 0, 0, standing, radius);
        assert(m.known && m.was_inside);
        assert(!structures.inside(m.x, m.y, m.z - standing + 1.0));
        std::cout << "A mount spawned in a rock comes out of it\n";
    }
    {
        // Nothing known there: the point and the rider's z, as before.
        const auto m = mount_spawn_spot(ground, 90000, 90000, 1234.5, radius);
        assert(!m.known && m.x == 90000 && m.y == 90000 && m.z == 1234.5);
        std::cout << "A mount off both files keeps the rider's height\n";
    }
    // Round 18 bug 12, "Mount spawns underground when summoned while running uphill".
    // A hill: level at 0 for x <= 0, rising 25 cm a metre (14 deg) to 2500 at x = 10000,
    // level after. Inside it at (4000, 5000) a buried cliff mesh, 4 x 4 m at z 0..560:
    // its top 390 to 490 cm under the landscape's surface, deeper than a floor "inside
    // the ground" (`kUnderLandscapeMaxCm`), as S_Riverlands_Cliff_02's top lies 309 cm
    // under the live landscape at (-653553, 510093). And a cave: the top of a rock
    // 8 x 8 m at (15000, 5000), z 0..1500, 10 m under the level landscape there.
    const auto hill_file = dir / "aoc-mount-spawn-spot-test-hill.bin";
    const auto hill_terrain_file = dir / "aoc-mount-spawn-spot-test-hill-terrain.bin";
    write_collision(hill_file, {box("cliff", 50)},
                    {{0, 0, {{0, solid, at(4000, 5000, 280, 4, 4, 5.6f)}, {0, solid, at(15000, 5000, 750, 8, 8, 15)}}}});
    std::array<double, 121> hill_heights{};
    for (int j = 0; j < 11; ++j)
        for (int i = 0; i < 11; ++i) hill_heights[j * 11 + i] = i >= 6 ? 2500.0 : 0.0;
    write_terrain(hill_terrain_file, hill_heights);
    {
        const auto hill_structures = StructureCollision::load(hill_file);
        const auto hill_terrain = TerrainHeights::load(hill_terrain_file);
        assert(hill_structures.problem().empty() && !hill_structures.empty() && !hill_terrain.empty());
        const WorldGround hill(&hill_terrain, &hill_structures);
        assert(close(*hill.landscape_z(2000, 5000), 500.0) && close(*hill.landscape_z(4000, 5000), 1000.0));
        // The rider on the slope at x = 2000, their feet 5 m under the surface at the summon point.
        const double rider_z = 500.0 + standing;
        {
            // The fault: looked for from the rider's feet, 5 m under the surface ahead and
            // inside the buried cliff, the mount came out of the cliff's top, inside the hill.
            const auto old = mount_spawn_spot(hill, 4000, 5000, rider_z, radius);
            assert(old.known && old.was_inside && close(old.z, 560.0 + standing, 2.0));
            assert(old.z - standing < *hill.landscape_z(old.x, old.y) - kUnderLandscapeMaxCm);
            // The fix: from the surface, on it.
            const auto m = mount_summon_spot(hill, 4000, 5000, 2000, 5000, rider_z, true, radius);
            // Up the 14 deg slope it rides the slope's lift higher (`slope_lift_cm`): 1.85 cm for a 60 cm body.
            const double lift = slope_lift_cm(hill, 4000, 5000, kMountBodyRadiusCm);
            assert(close(lift, 60.0 * (std::sqrt(1.0 + 0.25 * 0.25) - 1.0), 0.05));
            assert(m.known && close(m.x, 4000) && close(m.y, 5000) && close(m.z, 1000.0 + standing + lift));
            assert(m.z - standing >= *hill.landscape_z(m.x, m.y) - 1.0);
            std::cout << "A mount summoned up a steep slope stands on its surface, not on a cliff buried in it\n";
        }
        {
            // Down the slope, and on the level: as before.
            const auto down = mount_summon_spot(hill, 2000, 5000, 4000, 5000, 1000.0 + standing, true, radius);
            const auto was = mount_spawn_spot(hill, 2000, 5000, 1000.0 + standing, radius);
            assert(down.known && close(down.z, 500.0 + standing, 2.0) &&
                   close(down.z, was.z + slope_lift_cm(hill, 2000, 5000, kMountBodyRadiusCm)) && close(down.x, was.x));
            const auto level = mount_summon_spot(hill, -3000, 5000, -3620, 5000, standing, true, radius);
            assert(level.known && close(level.z, standing) && slope_lift_cm(hill, -3000, 5000, kMountBodyRadiusCm) == 0.0);
            std::cout << "Down a slope and on the level a mount stands as it did\n";
        }
        {
            // A rider in a cave -- on its floor 10 m under the surface over them -- has it on
            // that floor, as before, not up on the hill over the cave.
            const auto cave = mount_summon_spot(hill, 15200, 5000, 14800, 5000, 1500.0 + standing, true, radius);
            const auto cave_was = mount_spawn_spot(hill, 15200, 5000, 1500.0 + standing, radius);
            assert(cave.known && close(cave.z, 1500.0 + standing, 2.0) && close(cave.z, cave_was.z));
            std::cout << "A mount summoned in a cave stands on the cave's floor\n";
        }
        {
            // Off both files: the rider's x, y and z, as before; a node town's platform: as before.
            const auto off = mount_summon_spot(hill, 90000, 90000, 89400, 90000, 1234.5, true, radius);
            assert(!off.known && off.x == 90000 && off.y == 90000 && off.z == 1234.5);
            const auto platform = mount_summon_spot(hill, 4000, 5000, 2000, 5000, rider_z, true, radius, kSpawnSearchCm, true);
            const auto platform_was = mount_spawn_spot(hill, 4000, 5000, rider_z, radius, kSpawnSearchCm, true);
            assert(platform.known == platform_was.known);
            assert(close(platform.z, platform_was.z) ||
                   close(platform.z, platform_was.z + slope_lift_cm(hill, platform.x, platform.y, kMountBodyRadiusCm)));
            std::cout << "Off the files and on a node town's platform a mount stands as it did\n";
        }
        {
            // A dismissed mount's run-off: up the slope it rises with it (it kept z, and ran
            // into the hill), down it it comes down, over a buried cliff it stays on the
            // surface, and in the air it keeps its height over the ground.
            const double up = mount_run_off_z(hill, 2000, 5000, 2170, 5000, rider_z, radius);
            assert(close(up, 542.5 + standing, 1.0));
            const double over_cliff = mount_run_off_z(hill, 3000, 5000, 4000, 5000, 750.0 + standing, radius);
            assert(close(over_cliff, 1000.0 + standing, 1.0));
            const double down = mount_run_off_z(hill, 4000, 5000, 2000, 5000, 1000.0 + standing, radius);
            assert(close(down, 500.0 + standing, 1.0));
            const double flying = mount_run_off_z(hill, 2000, 5000, 2170, 5000, rider_z + 1000.0, radius);
            assert(close(flying, 542.5 + standing + 1000.0, 1.0));
            assert(mount_run_off_z(hill, 90000, 90000, 90170, 90000, 777.0, radius) == 777.0);
            std::cout << "A dismissed mount runs off along the ground\n";
        }
    }
    {
        // A rider 19 m under the landscape with nothing under the feet stands on
        // something the files do not hold: live 2026-10-31 the mount of a rider
        // on ground the client had and the files did not went up to the
        // landscape, "z +1943 cm from the rider's", in the air over them.
        const double z = standing - 1943.0;
        const auto m = mount_summon_spot(ground, 620, 5000, 0, 5000, z, true, radius);
        assert(!m.known && m.why == SpawnGround::Why::RiderOffFiles && m.x == 620 && m.y == 5000 && m.z == z);
        std::cout << "A mount stays at the height of a rider the files have buried\n";
        // The same place falling: they stand on nothing, and it comes up to the ground.
        const auto air = mount_summon_spot(ground, 620, 5000, 0, 5000, z, false, radius);
        assert(air.known && close(air.z, 2.5 + standing));
        std::cout << "A mount comes up to the ground for a rider falling under it\n";
    }
    {
        // Metres over the first floor under the feet, 1666 cm at the castle
        // (docs/mounts.md): a deck, or ground the files do not hold: not down
        // onto the floor under it. Within 3 m the files are believed.
        const double z = standing + 1666.0;
        const auto m = mount_summon_spot(ground, 620, 5000, 0, 5000, z, true, radius);
        assert(!m.known && m.why == SpawnGround::Why::RiderOffFiles && m.x == 620 && m.y == 5000 && m.z == z);
        const double over = standing + 301.0;
        const auto high = mount_summon_spot(ground, 620, 5000, 0, 5000, over, true, radius);
        assert(!high.known && high.z == over);
        const auto low = mount_summon_spot(ground, 620, 5000, 0, 5000, standing + 299.0, true, radius);
        assert(low.known && close(low.z, 2.5 + standing));
        std::cout << "A mount stays at the height of a rider over the files' floor\n";
        // In the air they stand on nothing, whatever a deck would have said: never a mount in the air.
        const auto air = mount_summon_spot(ground, 620, 5000, 0, 5000, z, false, radius);
        assert(air.known && close(air.z, 2.5 + standing));
        std::cout << "A mount goes down to the ground under a rider in the air\n";
    }
    {
        // Metres under the landscape with a floor of the files farther down, a
        // crypt's: the landscape would raise them 6.5 m, and the mount with them.
        const double feet = -80.0 - 650.0;
        const auto m = mount_summon_spot(ground, -19380, 5000, -20000, 5000, feet + standing, true, radius);
        assert(!m.known && m.why == SpawnGround::Why::RiderOffFiles && m.z == feet + standing);
        const double under = -80.0 - 301.0;
        const auto high = mount_summon_spot(ground, -19380, 5000, -20000, 5000, under + standing, true, radius);
        assert(!high.known && high.z == under + standing);
        const auto low = mount_summon_spot(ground, -19380, 5000, -20000, 5000, -80.0 - 299.0 + standing, true, radius);
        assert(low.known && close(low.z, -77.5 + standing));
        std::cout << "A mount stays at the height of a rider the files would raise metres\n";
    }
    {
        // On a node town's own landscape, metres over the main one: place_spawn keeps it, and says so.
        const double z = standing + 1666.0;
        const auto m = mount_summon_spot(ground, 620, 5000, 0, 5000, z, true, radius, kSpawnSearchCm, true);
        assert(!m.known && m.why == SpawnGround::Why::FarDown && m.platform && m.z == z);
        std::cout << "A mount on a node town's landscape is that town's, not the rider's\n";
    }
    {
        // A rider on the files' floor with the ground ahead rising over the
        // feet, 620 cm on, 35.4 cm up: the rider's feet are not in the ground
        // and the spawn point's are, and the mount stands on the surface there.
        // The rider is asked at their own spot: asked at the spawn point they
        // would look buried, off the files, and the mount would stay in the slope.
        const auto m = mount_summon_spot(ground, 0, 33620, 0, 33000, 171.3 + standing, true, radius);
        assert(m.known && m.why != SpawnGround::Why::RiderOffFiles && close(m.z, 206.7 + standing, 1.0));
        std::cout << "A mount ahead of a rider on the floor comes up out of the rising ground\n";
    }
    {
        // "My mount appeared in the air": a rider steps off a 6 m ledge the files hold and summons 0.4 s later.
        // The jump's grace keeps them `grounded` for a creature, on the floor they left, 600 cm up -- not under
        // them any more, and the files' floor under them is 5 m down. Believed as a floor, `place_spawn` at their
        // own spot finds them 5 m over it and the mount stays at their height, in the air
        // (`Why::RiderOffFiles`). `on_floor_now` is false for them: develop's answer, on the ground.
        const GroundTrailRule trail_rule;
        const ContenderGroundRule floor_rule;
        const double ledge_top = 600.0;
        GroundTrail trail;
        // Along the ledge's top to its edge at x = 5200 on the ground, then off it, falling from the next move on.
        for (int i = 0; i <= 8; ++i) trail.observe(4800.0 + 50.0 * i, 5000, ledge_top + standing, true, -1.0 + 0.1 * i, trail_rule);
        trail.observe(5230, 5000, ledge_top + standing, false, 0.0, trail_rule);
        const double x = 5330, y = 5000, z = ledge_top + standing - 80.0;   // 0.4 s on: some 80 cm down
        const auto landscape = ground.landscape_z(x, y);
        assert(landscape && *landscape < 30.0 && z - standing - *landscape > kKeepDzCm);
        const auto floor = contender_ground(x, y, z, landscape, trail, 0.4, nullptr, floor_rule);
        assert(floor.grounded && floor.floor_cm && close(*floor.floor_cm, ledge_top));
        // Believed, the grace puts the mount where the report found it.
        const auto believed = mount_summon_spot(ground, x + 620, y, x, y, z, true, radius);
        assert(!believed.known && believed.why == SpawnGround::Why::RiderOffFiles && believed.z == z);
        // Asked as the server asks it: develop's answer, the ground under the spot.
        const auto m = mount_summon_spot(ground, x + 620, y, x, y, z, floor.on_floor_now, radius);
        const auto develop = mount_summon_spot(ground, x + 620, y, x, y, z, false, radius);
        assert(m.known && m.why != SpawnGround::Why::RiderOffFiles);
        assert(close(m.z, *ground.landscape_z(m.x, m.y) + standing, 2.0) && close(m.z, develop.z, 0.01));
        std::cout << "A mount summoned in a jump's grace stands on the ground, not in the air\n";
        // The same rider standing on the ledge's top: on a floor now, the files hold it, develop's answer too.
        GroundTrail on_ledge;
        for (int i = 0; i <= 8; ++i)
            on_ledge.observe(4800.0 + 50.0 * i, 5000, ledge_top + standing, true, 0.1 * i, trail_rule);
        const double top_z = ledge_top + standing;
        const auto standing_on = contender_ground(5100, y, top_z, ground.landscape_z(5100, y), on_ledge, 0.9, nullptr,
                                                  floor_rule);
        assert(standing_on.grounded && standing_on.on_floor_now);
        const auto s = mount_summon_spot(ground, 5720, y, 5100, y, top_z, standing_on.on_floor_now, radius);
        const auto s_develop = mount_summon_spot(ground, 5720, y, 5100, y, top_z, false, radius);
        assert(s.known && s.why != SpawnGround::Why::RiderOffFiles && close(s.z, s_develop.z, 0.01));
        std::cout << "A mount summoned by a rider standing on a ledge the files hold is as it was\n";
    }
    {
        // #1914: Hollow stairs inside a cave/dungeon (Duunhold SM_Dunz_GrandStairKit_03):
        // overhead landscape at z = 4000, lower dungeon floor at z = 100, and thin rising
        // stair treads climbing from z = 240 (x = 0) to z = 420 (x = 650) with empty air
        // underneath. Probing horizontally at rider_feet (240) 620 cm ahead lands in the
        // hollow pocket under the stairs and drops the mount to z = 100; stepping up the
        // stairs places the mount on top of the stairs (~420).
        const auto stair_file = dir / "aoc-mount-spawn-spot-test-stairs.bin";
        const auto stair_terrain_file = dir / "aoc-mount-spawn-spot-test-stairs-terrain.bin";
        std::vector<TestTile> stair_tiles;
        TestTile stair_tile{0, 0, {}};
        // Lower floor slab: z = 0..100 across x = -500..1500, y = -500..500.
        stair_tile.placements.push_back({0, solid, at(500, 0, 50, 20, 10, 1)});
        // Rising thin stair treads: 30 cm thick, 100 cm wide in x, stepping +30 cm per 100 cm
        // from x = 0 (top 240) to x = 700 (top 450), leaving hollow air above z = 100 underneath.
        for (int s = 0; s < 8; ++s) {
            const double cx = s * 100.0;
            const double top = 240.0 + s * 30.0;
            stair_tile.placements.push_back({0, solid, at(cx, 0, top - 15.0, 1.1f, 4.0f, 0.3f)});
        }
        stair_tiles.push_back(std::move(stair_tile));
        write_collision(stair_file, {box("stair", 50)}, stair_tiles);
        std::array<double, 121> cave_roof{};
        cave_roof.fill(4000.0);
        write_terrain(stair_terrain_file, cave_roof);
        {
            const auto stair_structures = StructureCollision::load(stair_file);
            const auto stair_terrain = TerrainHeights::load(stair_terrain_file);
            assert(stair_structures.problem().empty() && !stair_structures.empty() && !stair_terrain.empty());
            const WorldGround stairs(&stair_terrain, &stair_structures);
            // Old horizontal probe at rider_feet = 240 lands under the tread at x = 620 (bottom 390) and drops to 100.
            const auto old_probe = mount_spawn_spot(stairs, 620, 0, 240.0 + standing, radius);
            assert(old_probe.known && close(old_probe.z, 100.0 + standing, 2.0));
            // Fix: mount_summon_spot traces up the stairs and spawns on top of the tread at x = 620 (top = 420).
            const auto fixed = mount_summon_spot(stairs, 620, 0, 0, 0, 240.0 + standing, true, radius);
            assert(fixed.known && close(fixed.x, 620.0, 5.0) && close(fixed.z, 420.0 + standing, 5.0));
            std::cout << "A mount summoned uphill on hollow dungeon stairs stands on the stairs, not underneath (#1914)\n";
        }
        std::error_code stair_err;
        std::filesystem::remove(stair_file, stair_err);
        std::filesystem::remove(stair_terrain_file, stair_err);
    }
    {
        // The rider's own spot goes in first, and whether they are on a floor is
        // asked before the mount out goes: while it is ridden, its moves are theirs.
        const std::filesystem::path root = AOC_REPO_ROOT;
        const auto inventory = source_pins::read_source(root / "src/features/inventory/net/game_server_inventory.cpp");
        const auto summon = source_pins::between(inventory, "aoc::net::CharacterPosition where{0, 0, 0};", "mount_x = spot.x;",
                                                 "the summon hands over the rider's spot and whether their moves have them on a floor");
        const auto asked =
            summon.find("const bool rider_grounded = contender_floor(cs, std::chrono::steady_clock::now()).on_floor_now;");
        assert(asked != std::string_view::npos && asked < summon.find("desummon_mount(cs, client_key,"));
        assert(source_pins::has(summon, "mount_spawn_spot(where[0] + step_x, where[1] + step_y, where[0], where[1], where[2], rider_grounded);"));
        const auto movement = source_pins::read_source(root / "src/net/game_server/npc_movement.cpp");
        const auto wrapper = source_pins::between(movement, "aoc::world::SpawnGround GameServer::mount_spawn_spot(",
                                                  "creature_ai().collision.spawn_search_cm,",
                                                  "GameServer::mount_spawn_spot passes the rider's grounded flag to mount_summon_spot");
        assert(source_pins::has(wrapper, "world_ground(), x_cm, y_cm, rider_x_cm, rider_y_cm, rider_z_cm, rider_grounded,"));
        std::cout << "The summon hands over the rider's spot and what their moves say\n";
    }
    // Windows keeps both files open while the loaded collision and heights live: the
    // throwing remove ended the test there (0xc0000409, pipeline 624), as
    // test_creature_ground's own cleanup knows.
    std::error_code ignored;
    std::filesystem::remove(file, ignored);
    std::filesystem::remove(terrain_file, ignored);
    std::filesystem::remove(hill_file, ignored);
    std::filesystem::remove(hill_terrain_file, ignored);
    std::cout << "ok\n";
    return 0;
}
