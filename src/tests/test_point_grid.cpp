// util/point_grid.h: every point within a radius is among those `for_each_near` gives, the far ones are not, and a reload
// (another list) builds the grid again.
#include "util/point_grid.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <random>
#include <set>
#include <utility>
#include <vector>

int main() {
    std::mt19937 random(7);
    std::uniform_real_distribution<double> map(-1'000'000.0, 1'000'000.0);
    std::vector<std::pair<double, double>> sites(2000);
    for (auto& site : sites) site = {map(random), map(random)};
    const double radius = 12'500;   // a world object's close radius
    aoc::util::PointGrid grid;
    grid.ensure(sites.data(), sites.size(), radius, [&](size_t i) { return sites[i]; });
    size_t asked = 0, found = 0;
    for (int probe = 0; probe < 500; ++probe) {
        const double x = map(random), y = map(random);
        std::set<size_t> nearby;
        grid.for_each_near(x, y, radius, [&](size_t i) { nearby.insert(i); });
        asked += nearby.size();
        for (size_t i = 0; i < sites.size(); ++i) {
            const bool within = std::hypot(sites[i].first - x, sites[i].second - y) <= radius;
            if (within) { assert(nearby.count(i)); ++found; }
        }
        // 3 x 3 cells of the radius at most: a few sites, not the whole list.
        assert(nearby.size() < 50);
    }
    // Points on a cell's edge and at negative coordinates fall in the cells the query covers.
    std::vector<std::pair<double, double>> edge{{0, 0}, {-radius, -radius}, {radius, 0}, {-0.5, 0.5}};
    grid.ensure(edge.data(), edge.size(), radius, [&](size_t i) { return edge[i]; });
    std::set<size_t> nearby;
    grid.for_each_near(-1, -1, radius * 1.5, [&](size_t i) { nearby.insert(i); });
    assert(nearby.size() == edge.size());
    // Handed another list, the grid holds that one alone: far from the edge points, the 2000 sites are gone.
    std::set<size_t> after;
    grid.for_each_near(900'000, 900'000, radius, [&](size_t i) { after.insert(i); });
    assert(after.empty());
    std::cout << "test_point_grid: all checks passed (" << found << " within, " << asked << " asked)\n";
    return 0;
}
