// ============================================================================
//  tests/test_materialization_spatial_index.cpp
//
//  Unit tests for aoc::world::PlayerProximityGrid (Perf/OOP Wave 8).
// ============================================================================
#ifdef NDEBUG
#undef NDEBUG
#endif

#include "world/gathering/materialization_spatial_index.h"

#include <array>
#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>

using aoc::world::PlayerProximityGrid;

namespace {

bool brute_any_within(const std::vector<std::array<double, 2>>& pts,
                      double x, double y, double radius) {
    const double r2 = radius * radius;
    for (const auto& p : pts) {
        const double dx = p[0] - x;
        const double dy = p[1] - y;
        if (dx * dx + dy * dy <= r2) return true;
    }
    return false;
}

}  // namespace

int main() {
    PlayerProximityGrid grid;
    assert(grid.empty());
    assert(!grid.any_within(0.0, 0.0, 5000.0));

    // Small player set (<= kLinearThreshold): linear fast path.
    std::vector<std::array<double, 2>> small = {
        {1000.0, 2000.0},
        {-50000.0, 75000.0},
    };
    grid.rebuild(small, 10000.0);
    assert(grid.size() == 2);
    assert(grid.any_within(1000.0, 2000.0, 0.0));
    assert(grid.any_within(11000.0, 2000.0, 10000.0));   // exact inclusive boundary
    assert(!grid.any_within(11000.1, 2000.0, 10000.0));
    assert(grid.any_within(-50000.0, 84999.0, 10000.0));
    assert(!grid.any_within(0.0, 0.0, -1.0));

    // Large player set (> kLinearThreshold): spatial hash path across negative/positive cells.
    std::vector<std::array<double, 2>> large;
    for (int i = 0; i < 64; ++i) {
        const double x = -200000.0 + (i % 8) * 53000.0 + (i * 137) % 9000;
        const double y = -150000.0 + (i / 8) * 47000.0 - (i * 251) % 7000;
        large.push_back({x, y});
    }
    constexpr double kCloseRadius = 18750.0;
    grid.rebuild(large, kCloseRadius);
    assert(grid.size() == 64);

    // Compare against brute-force reference across a dense sample grid + cell borders.
    for (int gx = -220000; gx <= 220000; gx += 15000) {
        for (int gy = -170000; gy <= 220000; gy += 15000) {
            const bool got = grid.any_within(gx, gy, kCloseRadius);
            const bool expected = brute_any_within(large, gx, gy, kCloseRadius);
            assert(got == expected);
        }
    }

    // Also works when query radius > cell_size_cm.
    assert(grid.any_within(large[0][0] + 35000.0, large[0][1], 40000.0));
    assert(!grid.any_within(9000000.0, 9000000.0, 40000.0));

    grid.clear();
    assert(grid.empty());
    assert(!grid.any_within(large[0][0], large[0][1], kCloseRadius));

    std::cout << "materialization spatial index: all checks passed\n";
    return 0;
}
