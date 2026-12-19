// Edge tests for aoc::world::ExperienceCurve/ExperienceProgress: the strict-increase check must start at
// threshold index 1, level_for/minimum_for/snapshot must be exact at every threshold boundary, and a
// default-constructed ExperienceSnapshot is a fresh level-one character (total 0, level_start 0, no next).
#include "world/experience.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using aoc::world::ExperienceCurve;
using aoc::world::ExperienceProgress;
using aoc::world::ExperienceSnapshot;

// Runs f and reports whether it threw std::invalid_argument carrying exactly `message`
// (the literals are the ones experience.h passes to its throws).
template <class F>
bool rejects_with(F&& f, const char* message) {
    try {
        f();
    } catch (const std::invalid_argument& e) {
        return std::string(e.what()) == std::string(message);
    }
    return false;
}

template <class F>
bool throws_invalid_argument(F&& f) {
    try {
        f();
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}
} // namespace

int main() {
    // ---- 1. Constructor: the increase check runs from i = 1, so every pair thresholds_[i-1] < thresholds_[i].
    // thresholds_[0] must be 0, so a bad second entry is one that is <= 0. Two entries {0,0}: index 1 is the
    // last one, and the loop must still reject it. Message: "Experience thresholds must increase".
    assert(rejects_with([] { ExperienceCurve c(std::vector<int64_t>{0, 0}); },
                        "Experience thresholds must increase"));
    assert(rejects_with([] { ExperienceCurve c(std::vector<int64_t>{0, 0, 100}); },
                        "Experience thresholds must increase"));
    assert(rejects_with([] { ExperienceCurve c(std::vector<int64_t>{0, -1, 100}); },
                        "Experience thresholds must increase"));
    // A front that is not zero is the other constructor guard. Message: "Experience curve must start at zero".
    assert(rejects_with([] { ExperienceCurve c(std::vector<int64_t>{10, 20}); },
                        "Experience curve must start at zero"));
    // A single-entry curve is legal: no pair to compare, so the loop body never runs.
    const std::vector<int64_t> one{0};
    const std::vector<int64_t> five{0, 250, 2500, 10000, 50000};
    const std::vector<int64_t> two{0, 42};
    const ExperienceCurve single(one);
    const ExperienceCurve curve(five);
    const ExperienceCurve short_curve(two);

    // ---- 2. level_for = upper_bound(thresholds, total) - begin: one past the last entry <= total.
    // For {0,250,2500,10000,50000}: below each threshold stays a level, at it advances by exactly one.
    assert(single.max_level() == 1);
    assert(single.level_for(0) == 1);
    assert(single.level_for(1) == 1);
    assert(single.level_for(std::numeric_limits<int64_t>::max()) == 1);
    assert(curve.max_level() == 5);
    assert(curve.level_for(0) == 1);
    assert(curve.level_for(249) == 1);
    assert(curve.level_for(250) == 2);
    assert(curve.level_for(251) == 2);
    assert(curve.level_for(2499) == 2);
    assert(curve.level_for(2500) == 3);
    assert(curve.level_for(9999) == 3);
    assert(curve.level_for(10000) == 4);
    assert(curve.level_for(49999) == 4);
    assert(curve.level_for(50000) == 5);
    assert(curve.level_for(50001) == 5);
    assert(curve.level_for(std::numeric_limits<int64_t>::max()) == 5);
    // Two-entry curve: 41 is still level 1, 42 is the last level and has no next.
    assert(short_curve.max_level() == 2);
    assert(short_curve.level_for(41) == 1);
    assert(short_curve.level_for(42) == 2);
    assert(short_curve.level_for(std::numeric_limits<int64_t>::max()) == 2);

    // ---- 3. minimum_for(level) = thresholds_[level-1]; level 0 and level > max_level are rejected
    // with "Unsupported experience level".
    assert(single.minimum_for(1) == 0);
    assert(curve.minimum_for(1) == 0);
    assert(curve.minimum_for(2) == 250);
    assert(curve.minimum_for(3) == 2500);
    assert(curve.minimum_for(4) == 10000);
    assert(curve.minimum_for(5) == 50000);
    assert(throws_invalid_argument([&] { curve.minimum_for(0); }));
    assert(throws_invalid_argument([&] { curve.minimum_for(6); }));
    assert(rejects_with([&] { curve.minimum_for(6); }, "Unsupported experience level"));

    // ---- 4. ExperienceSnapshot's default member values describe a fresh level-one character: the header
    // says entry zero is the total XP needed for level one, and the curve is entered at total 0.
    const ExperienceSnapshot fresh;
    assert(fresh.total == 0);
    assert(fresh.level == 1);
    assert(fresh.level_start == 0);
    assert(!fresh.next_level.has_value());

    // ---- 5. ExperienceProgress: the default total argument is 0, and snapshot() is
    // {total_, level_for(total_), minimum_for(level), minimum_for(level+1) unless level == max_level}.
    auto shared_curve = std::make_shared<const ExperienceCurve>(five);
    ExperienceProgress p(shared_curve);
    assert(p.snapshot().total == 0);
    assert(p.snapshot().level == 1);
    assert(p.snapshot().level_start == 0);
    assert(p.snapshot().next_level.has_value());
    assert(*p.snapshot().next_level == 250);

    assert(p.add_experience(249));
    assert(p.snapshot().level == 1);
    assert(*p.snapshot().next_level == 250);
    // Exactly on the level-2 threshold: level, level_start and the next threshold all move.
    assert(p.add_experience(1));
    assert(p.snapshot().total == 250);
    assert(p.snapshot().level == 2);
    assert(p.snapshot().level_start == 250);
    assert(p.snapshot().next_level.has_value());
    assert(*p.snapshot().next_level == 2500);
    // On the last threshold the next level does not exist.
    assert(p.set_experience(50000));
    assert(p.snapshot().total == 50000);
    assert(p.snapshot().level == 5);
    assert(p.snapshot().level_start == 50000);
    assert(!p.snapshot().next_level.has_value());
    assert(p.snapshot().next_level == std::nullopt);

    // set_experience returns whether the total actually changed; add_experience(0) therefore returns false.
    assert(p.set_experience(50000) == false);
    assert(p.add_experience(0) == false);
    assert(p.snapshot().total == 50000);
    assert(p.set_experience(49999));
    assert(p.snapshot().level == 4);
    assert(p.snapshot().level_start == 10000);
    assert(*p.snapshot().next_level == 50000);

    // set_level(level) is set_experience(minimum_for(level)).
    assert(p.set_level(3));
    assert(p.snapshot().total == 2500);
    assert(p.snapshot().level == 3);
    assert(p.set_level(1));
    assert(p.snapshot().total == 0);
    assert(p.snapshot().level == 1);
    assert(throws_invalid_argument([&] { p.set_level(0); }));
    assert(throws_invalid_argument([&] { p.set_level(6); }));
    assert(p.snapshot().total == 0);

    // The explicit-total constructor argument, and the guards on negative values.
    ExperienceProgress seeded(shared_curve, 2500);
    assert(seeded.snapshot().total == 2500);
    assert(seeded.snapshot().level == 3);
    assert(seeded.snapshot().level_start == 2500);
    assert(rejects_with([&] { seeded.set_experience(-1); }, "Experience must be nonnegative"));
    assert(rejects_with([&] { seeded.add_experience(-1); }, "Experience award is negative or overflows"));
    assert(seeded.snapshot().total == 2500);

    // Overflow: at INT64_MAX no positive amount fits, and none may wrap the total.
    assert(seeded.set_experience(std::numeric_limits<int64_t>::max()));
    assert(rejects_with([&] { seeded.add_experience(1); }, "Experience award is negative or overflows"));
    assert(seeded.add_experience(0) == false);
    assert(seeded.snapshot().total == std::numeric_limits<int64_t>::max());
    assert(seeded.snapshot().level == 5);
    assert(!seeded.snapshot().next_level.has_value());

    // A null curve is rejected with "Experience curve is required".
    assert(rejects_with([] { ExperienceProgress none(nullptr, 0); }, "Experience curve is required"));

    // A one-threshold curve tops out at level 1, so the snapshot never has a next level.
    auto shared_single = std::make_shared<const ExperienceCurve>(one);
    ExperienceProgress only_one(shared_single);
    assert(only_one.snapshot().level == 1);
    assert(only_one.snapshot().level_start == 0);
    assert(!only_one.snapshot().next_level.has_value());
    assert(only_one.add_experience(1));
    assert(only_one.snapshot().total == 1);
    assert(only_one.snapshot().level == 1);
    assert(only_one.set_level(1));  // 1 -> 0, so the total changed
    assert(only_one.snapshot().total == 0);
    assert(only_one.snapshot().level == 1);
    assert(throws_invalid_argument([&] { only_one.set_level(2); }));

    // Two-threshold curve: 41 -> (level 1, start 0, next 42); 42 -> (level 2, start 42, no next).
    auto shared_short = std::make_shared<const ExperienceCurve>(two);
    ExperienceProgress tiny(shared_short);
    assert(tiny.add_experience(41));
    assert(tiny.snapshot().level == 1);
    assert(tiny.snapshot().level_start == 0);
    assert(tiny.snapshot().next_level.has_value());
    assert(*tiny.snapshot().next_level == 42);
    assert(tiny.add_experience(1));
    assert(tiny.snapshot().total == 42);
    assert(tiny.snapshot().level == 2);
    assert(tiny.snapshot().level_start == 42);
    assert(!tiny.snapshot().next_level.has_value());

    // The aggregate fields line up positionally, so an all-fields snapshot compares equal to the
    // field-by-field values traced above.
    const ExperienceSnapshot at_250{250, 2, 250, std::optional<int64_t>(2500)};
    assert(at_250.total == 250);
    assert(at_250.level == 2);
    assert(at_250.level_start == 250);
    assert(at_250.next_level.has_value());
    assert(*at_250.next_level == 2500);

    std::cout << "test_experience_edges: constructor increase check from index 1, level_for/minimum_for/"
                 "snapshot boundary values, default snapshot is level 1\n";
    return 0;
}
