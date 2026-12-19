// An objective's map circles (features/dynamic_events/runtime/event_markers.h; DESIGN.md 2.3.10), with no server: the
// retail Grumpy Grem boss marker (pkt1294: one target, its own point, radius 5000), a pack of four as one circle, packs
// apart as circles apart, the biggest first, a point alone, centres within merge_cm joined, the cap of max_clusters, the
// box centre when not weighted, and the radius kept between min and max. (A circle is drawn once and never sent again,
// so there is no "moved" rule: test_event_stages holds that.)
#undef NDEBUG
#include "features/dynamic_events/runtime/event_markers.h"

#include <cassert>
#include <cmath>
#include <exception>
#include <iostream>
#include <vector>

using namespace aoc::dynamic_events;

namespace {

bool near(double a, double b, double tolerance = 0.01) { return std::abs(a - b) <= tolerance; }

void the_grem_boss() {
    // Every objective of the file has these settings; the struct's defaults are them.
    const WorldMarkerSettings grem;
    const Vec3 boss{-645871.4, 522608.8, 14093.2};  // world-event-sets.json, set 0x5429e5787ad52577
    const auto circles = cluster_markers({boss}, grem);
    assert(circles.size() == 1);
    assert(circles[0].centre == boss && circles[0].radius_cm == 5000 && circles[0].points == 1);
    // The wire's whole centimetres: pkt1294's (-645871, 522609, 14093).
    assert(std::lround(circles[0].centre.x) == -645871 && std::lround(circles[0].centre.y) == 522609 &&
           std::lround(circles[0].centre.z) == 14093);
    assert(cluster_markers({}, grem).empty());
}

void packs() {
    const WorldMarkerSettings s;
    // Four rabids 30 m apart: one circle on their mean, as wide as the farthest (kept at least 5000).
    const std::vector<Vec3> pack{{0, 0, 100}, {3000, 0, 100}, {0, 3000, 100}, {3000, 3000, 140}};
    auto circles = cluster_markers(pack, s);
    assert(circles.size() == 1 && circles[0].points == 4);
    assert(near(circles[0].centre.x, 1500) && near(circles[0].centre.y, 1500) && near(circles[0].centre.z, 110));
    assert(circles[0].radius_cm == 5000);  // 2121 cm reach, under the minimum
    // A wider pack: the radius is the farthest point's reach.
    circles = cluster_markers({{0, 0, 0}, {16000, 0, 0}}, s);
    assert(circles.size() == 1 && near(circles[0].centre.x, 8000) && near(circles[0].radius_cm, 8000));

    // Three packs a kilometre apart, of 3, 2 and 1: three circles, the biggest first.
    std::vector<Vec3> three{{0, 0, 0},       {1000, 0, 0},     {0, 1000, 0},      // 3
                            {100000, 0, 0},  {101000, 0, 0},                       // 2
                            {0, 100000, 0}};                                       // 1 (a point alone)
    circles = cluster_markers(three, s);
    assert(circles.size() == 3 && circles[0].points == 3 && circles[1].points == 2 && circles[2].points == 1);
    assert(near(circles[2].centre.y, 100000) && circles[2].radius_cm == 5000);

    // Two points out of reach of each other, min_points 2: each is its own circle.
    circles = cluster_markers({{0, 0, 0}, {30000, 0, 0}}, s);
    assert(circles.size() == 2 && circles[0].points == 1 && circles[1].points == 1);
}

void merge_cap_box_and_clamp() {
    // min_points 3, epsilon 1000: two points 500 apart are each alone, and their centres (500 apart, under merge_cm
    // 6000) join.
    WorldMarkerSettings strict;
    strict.min_points = 3;
    strict.epsilon_cm = 1000;
    auto circles = cluster_markers({{0, 0, 0}, {0, 500, 0}}, strict);
    assert(circles.size() == 1 && circles[0].points == 2 && near(circles[0].centre.y, 250));

    // 60 points 10 km apart: 50 circles at most.
    std::vector<Vec3> spread;
    for (int i = 0; i < 60; ++i) spread.push_back({i * 1000000.0, 0, 0});
    assert(cluster_markers(spread, WorldMarkerSettings{}).size() == 50);

    // Not weighted: the box's middle, not the mean.
    WorldMarkerSettings box;
    box.weighted_center = false;
    circles = cluster_markers({{0, 0, 0}, {1000, 0, 0}, {1000, 0, 0}, {1000, 0, 0}}, box);
    assert(circles.size() == 1 && near(circles[0].centre.x, 500));
    circles = cluster_markers({{0, 0, 0}, {1000, 0, 0}, {1000, 0, 0}, {1000, 0, 0}}, WorldMarkerSettings{});
    assert(near(circles[0].centre.x, 750));

    // The radius stops at max_radius_cm: a chain of points 150 m apart, 3 km long.
    WorldMarkerSettings small;
    small.max_radius_cm = 100000;
    std::vector<Vec3> chain;
    for (int i = 0; i <= 20; ++i) chain.push_back({i * 15000.0, 0, 0});
    circles = cluster_markers(chain, small);
    assert(circles.size() == 1 && circles[0].points == 21 && circles[0].radius_cm == 100000);
}

int run_all() {
    the_grem_boss();
    packs();
    merge_cap_box_and_clamp();
    std::cout << "test_event_markers: ok\n";
    return 0;
}

}  // namespace

int main() {
    try {
        return run_all();
    } catch (const std::exception& e) {
        std::cerr << "test_event_markers: " << e.what() << "\n";
        return 1;
    }
}
