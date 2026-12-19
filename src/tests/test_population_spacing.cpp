// The load's spacing of population points (world::space_population, docs/monster-population.md "Spacing"): a point
// closer than the spacing to one placed before it moves onto a ring round itself, clear of every point, on its own
// floor, its slot's alternatives with it; what never moves stays and is kept clear of; other floors do not crowd.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "world/monster_population.h"
#include <cassert>
#include <cmath>
#include <iostream>
#include <string>

using namespace aoc::world;

namespace {

NpcPlacement point(const std::string& slot, double x, double y, double z = 0) {
    NpcPlacement placement;
    placement.id = "population:" + slot;
    placement.spawn_slot = slot;
    placement.x_cm = x;
    placement.y_cm = y;
    placement.z_cm = z;
    return placement;
}

double apart(const NpcPlacement& a, const NpcPlacement& b) { return std::hypot(a.x_cm - b.x_cm, a.y_cm - b.y_cm); }

// Flat ground at the placement's own height: it stands wherever it is asked.
const SpawnSpot kFlat = [](const NpcPlacement& at) -> std::optional<std::array<double, 3>> {
    return std::array{at.x_cm, at.y_cm, at.z_cm};
};

}  // namespace

int main() {
    // Two creatures half a metre apart: the second moves straight away from the first, to 2 m, its alternative with it.
    {
        MonsterPopulation population;
        population.placements = {point("a", 0, 0), point("b", 50, 0)};
        population.alternatives["b"] = {{point("b", 50, 0, 30), 50}, {point("b", 50, 0, 0), 50}};
        const auto spaced = space_population(population, 200, kFlat);
        assert(spaced.crowded == 1 && spaced.moved == 1 && spaced.kept == 0);
        const auto& first = population.placements[0];
        const auto& second = population.placements[1];
        assert(first.x_cm == 0 && first.y_cm == 0);
        assert(apart(first, second) >= 200 - 1e-6 && std::abs(second.x_cm - 250) < 1e-6 && std::abs(second.y_cm) < 1e-6);
        for (const auto& choice : population.alternatives["b"])
            assert(choice.placement.x_cm == second.x_cm && choice.placement.y_cm == second.y_cm);
        assert(population.alternatives["b"][0].placement.z_cm == 30);   // each alternative keeps its standing height
        std::cout << "  [ok] a creature 50 cm from another stands 2 m away, its slot's alternatives with it\n";
    }

    // The floor is kept: north of the line y = 100 east of x = 0 is a ledge 4 m up. The point is pushed north, the
    // ledge is passed over and it stands on the ring's first spot on its own floor.
    {
        MonsterPopulation population;
        population.placements = {point("a", 0, 0), point("b", 0, 50)};
        const SpawnSpot ledge = [](const NpcPlacement& at) -> std::optional<std::array<double, 3>> {
            const bool up = at.x_cm >= 0 && at.y_cm > 100;
            return std::array{at.x_cm, at.y_cm, at.z_cm + (up ? 400.0 : 0.0)};
        };
        const auto spaced = space_population(population, 200, ledge);
        assert(spaced.moved == 1);
        const auto& moved = population.placements[1];
        assert(moved.x_cm < 0 && moved.z_cm == 0 && apart(population.placements[0], moved) >= 200 - 1e-6);
        std::cout << "  [ok] a spot on a ledge 4 m up is passed over; it stands at (" << moved.x_cm << ", " << moved.y_cm
                  << ") on its own floor\n";
    }

    // No clear spot on its floor, or no floor at its own point: kept where it is.
    {
        MonsterPopulation population;
        population.placements = {point("a", 0, 0), point("b", 50, 0)};
        const SpawnSpot cliff = [](const NpcPlacement& at) -> std::optional<std::array<double, 3>> {
            return std::array{at.x_cm, at.y_cm, at.z_cm + (at.x_cm == 50 ? 0.0 : 400.0)};
        };
        auto spaced = space_population(population, 200, cliff);
        assert(spaced.crowded == 1 && spaced.kept == 1 && population.placements[1].x_cm == 50);
        spaced = space_population(population, 200, [](const NpcPlacement&) { return std::optional<std::array<double, 3>>{}; });
        assert(spaced.kept == 1 && population.placements[1].x_cm == 50);
        std::cout << "  [ok] with no clear spot on its floor it stays\n";
    }

    // What never moves is kept clear of even when it comes later; another floor crowds nobody; 0 is off.
    {
        MonsterPopulation population;
        auto vendor = point("v", 50, 0);
        vendor.interact_info.exact_location_spawn = true;
        population.placements = {point("a", 0, 0), vendor, point("c", 0, 50, 400)};
        auto spaced = space_population(population, 200, kFlat);
        assert(spaced.crowded == 1 && spaced.moved == 1);
        assert(population.placements[1].x_cm == 50 && population.placements[1].y_cm == 0);
        assert(apart(population.placements[0], population.placements[1]) >= 200 - 1e-6);
        assert(population.placements[2].x_cm == 0 && population.placements[2].y_cm == 50);   // 4 m up: its own floor
        MonsterPopulation off;
        off.placements = {point("a", 0, 0), point("b", 0, 0)};
        spaced = space_population(off, 0, kFlat);
        assert(spaced.crowded == 0 && off.placements[1].x_cm == 0);
        std::cout << "  [ok] an ExactLocation spawn stays and the other moves off it; another floor and spacing 0 "
                     "move nothing\n";
    }
    std::cout << "test_population_spacing: all passed\n";
}
