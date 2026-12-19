// How steep a landscape a creature walks (world/world_ground.h
// `GroundAgent::max_slope_deg`, the landscape's too): retail's creatures walk its navmesh,
// built to AgentMaxSlope=52 (AOC/Config/DefaultEngine.ini
// [/Script/NavigationSystem.RecastNavMesh]; docs/navmesh.md), so landscape
// steeper than 52 degrees is no floor -- up it or down it. Before the limit
// the landscape was a floor at any slope, and a creature chasing across a
// 60-degree cliff climbed it 87 cm a 50 cm probe, under its 100 cm step.
// And the ground snap: a spawn on a cliff face or in the air stands on the
// nearest floor it can stand on, and a step from the air comes down.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "tests/collision_test_files.h"
#include "world/creature_ground.h"
#include "world/terrain_heights.h"
#include "world/world_ground.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

using namespace aoc::world;
using aoc::test_files::kPi;
using aoc::test_files::ramp_height;
using aoc::test_files::write_ramp;

namespace {

constexpr double kRampCm = 1000.0;
constexpr double kStandingCm = 90.0;

int failures = 0;

void check(bool ok, const std::string& what) {
    if (!ok) {
        ++failures;
        std::cerr << "FAIL: " << what << "\n";
    }
}

GroundFloor landscape_floor(double slope_deg) {
    GroundFloor floor;
    floor.terrain = true;
    floor.normal_z = static_cast<float>(std::cos(slope_deg * kPi / 180.0));
    floor.headroom_cm = 1e9;
    return floor;
}

void standable_limit() {
    const GroundAgent agent;
    check(agent.max_slope_deg == 52.0, "the slope limit is retail's AgentMaxSlope, 52");
    check(WorldGround::standable(landscape_floor(0), agent), "flat landscape stands");
    check(WorldGround::standable(landscape_floor(48), agent), "48-degree landscape stands");
    check(WorldGround::standable(landscape_floor(51.5), agent), "51.5-degree landscape stands");
    check(!WorldGround::standable(landscape_floor(53), agent), "53-degree landscape does not stand");
    check(!WorldGround::standable(landscape_floor(70), agent), "a 70-degree cliff does not stand");
    // And the headroom still counts on the landscape.
    GroundFloor low = landscape_floor(10);
    low.headroom_cm = 100;
    check(!WorldGround::standable(low, agent), "landscape under a 100 cm roof does not stand a 144 cm agent");
}

void walks(double slope_deg, bool climbs) {
    const auto file = write_ramp("aoc_landscape_slope_" + std::to_string(static_cast<int>(slope_deg)) + ".bin",
                                 slope_deg);
    const auto terrain = TerrainHeights::load(file);
    check(terrain.problem().empty(), "the ramp file loads");
    const WorldGround ground(&terrain, nullptr);
    const std::string at = std::to_string(static_cast<int>(slope_deg)) + " degrees: ";
    const double top = ramp_height(kRampCm, slope_deg);

    // The landscape's own floor reports the ramp's slope.
    const auto floors = ground.floors(500, 0);
    check(!floors.empty() && floors.back().terrain, at + "a landscape floor mid-ramp");
    if (!floors.empty())
        check(std::abs(floors.back().normal_z - std::cos(slope_deg * kPi / 180.0)) < 0.01,
              at + "mid-ramp normal_z " + std::to_string(floors.back().normal_z));

    // Straight up it, the way a chase walks at its target.
    const GroundAgent agent;
    const auto up = ground.step(-300, 0, 0, kRampCm + 300, 0, agent);
    if (climbs) {
        check(up.ok && up.stop == GroundStep::Stop::None, at + "walks up");
        check(std::abs(up.feet_z - top) < 5, at + "stands on the top, feet " + std::to_string(up.feet_z));
    } else {
        check(!up.ok && up.stop != GroundStep::Stop::None, at + "stopped at the foot");
        check(up.feet_z < 100 && up.x < 100, at + "stays at the foot, x " + std::to_string(up.x) + " feet " +
                                                  std::to_string(up.feet_z));
    }

    // Down it: no navmesh on a cliff either way.
    const auto down = ground.step(kRampCm + 300, 0, top, -300, 0, agent);
    if (climbs) {
        check(down.ok && std::abs(down.feet_z) < 5, at + "walks down");
    } else {
        check(!down.ok && down.feet_z > top - 100, at + "stays at the top, feet " + std::to_string(down.feet_z));
    }

    // The way the server steps a creature (step_creature, sliding along
    // what stops it): never up the cliff.
    const auto creature = creature_agent(35);
    double x = -300, y = 0, feet = 0;
    for (int i = 0; i < 40; ++i) {
        const auto s = step_creature(ground, x, y, feet, x + 60, y, creature);
        check(s.known, at + "the creature steps on the landscape");
        x = s.x;
        y = s.y;
        feet = s.feet_z;
    }
    if (climbs)
        check(std::abs(feet - top) < 5, at + "the creature reaches the top, feet " + std::to_string(feet));
    else
        check(feet < 100, at + "the creature never climbs the cliff, feet " + std::to_string(feet));

    // Ground snap: a spawn on the cliff face stands on a floor it can stand
    // on -- the foot or the top -- not on the face.
    const double face = ramp_height(500, slope_deg);
    const auto spawn = place_spawn(ground, 500, 0, face + kStandingCm, kStandingCm, agent);
    check(spawn.known, at + "the face spawn is placed");
    const auto spawn_floor = terrain.ground(spawn.x, spawn.y);
    check(spawn_floor && std::abs(spawn.z - kStandingCm - *spawn_floor) < 5,
          at + "the face spawn stands on the ground");
    if (climbs) {
        check(spawn.why == SpawnGround::Why::OnFloor && std::abs(spawn.x - 500) < 1,
              at + "a walkable slope keeps its spawn");
    } else {
        check(spawn.why == SpawnGround::Why::Moved, at + "the face spawn is moved");
        check(spawn.x <= 50 || spawn.x >= kRampCm - 50, at + "off the face, x " + std::to_string(spawn.x));
    }

    // Ground snap: a spawn floating 4 m over the flat comes down to it, and
    // so does a creature stepping from the air.
    const auto floating = place_spawn(ground, -2000, 0, 400 + kStandingCm, kStandingCm, agent);
    check(floating.known && std::abs(floating.z - kStandingCm) < 1,
          at + "a floating spawn snaps down, z " + std::to_string(floating.z));
    const auto airborne = step_creature(ground, -2000, 0, 200, -1950, 0, creature);
    check(airborne.known && std::abs(airborne.feet_z) < 1,
          at + "a creature left 2 m in the air comes down, feet " + std::to_string(airborne.feet_z));

    std::filesystem::remove(file);
}

}  // namespace

/// A creature left on a cliff face too wide for `place` to find a floor it
/// stands on within reach (its last resort keeps it on the face) walks down
/// the face to the foot, and never up it.
void stranded_on_a_wide_face() {
    constexpr double kLong = 3000.0, kSlope = 70.0;
    const auto file = write_ramp("aoc_landscape_slope_wide.bin", kSlope, kLong);
    const auto terrain = TerrainHeights::load(file);
    check(terrain.problem().empty(), "the wide cliff file loads");
    const WorldGround ground(&terrain, nullptr);
    const auto creature = creature_agent(35);
    const double face = ramp_height(1500, kSlope, kLong);
    double x = 1500, y = 0, feet = face;
    for (int i = 0; i < 80; ++i) {
        const auto s = step_creature(ground, x, y, feet, x - 60, y, creature);
        check(s.known, "the stranded creature steps, x " + std::to_string(x));
        check(s.feet_z <= feet + 1, "the stranded creature never goes up the face, feet " + std::to_string(s.feet_z));
        x = s.x;
        y = s.y;
        feet = s.feet_z;
    }
    check(x < 0 && std::abs(feet) < 5,
          "the stranded creature walks down to the foot, x " + std::to_string(x) + " feet " + std::to_string(feet));
    const auto up = step_creature(ground, x, y, feet, x + 300, y, creature);
    check(up.feet_z < 100, "from the foot it does not climb back up, feet " + std::to_string(up.feet_z));
    std::filesystem::remove(file);
}

int main() {
    standable_limit();
    walks(30, true);
    walks(48, true);
    walks(60, false);
    walks(75, false);
    stranded_on_a_wide_face();
    if (failures) {
        std::cerr << failures << " failed\n";
        return 1;
    }
    std::cout << "test_landscape_slope: ok\n";
    return 0;
}
