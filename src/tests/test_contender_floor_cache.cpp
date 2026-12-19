#include "world/contender_floor_cache.h"

#include <cassert>
#include <iostream>
#include <limits>

int main() {
    aoc::world::ContenderFloorCache cache(1.0);
    int calls = 0;
    auto resolve = [&](double x, double y) -> std::optional<double> {
        ++calls;
        return 1000.0 + 0.1 * x + 0.01 * y;
    };

    // 1. First lookup misses and caches.
    const auto z1 = cache.lookup("char-1", 100.0, 200.0, resolve);
    assert(z1.has_value() && *z1 == 1012.0 && calls == 1 && cache.misses() == 1 && cache.hits() == 0);

    // 2. Stationary or micro-jitter (< 1 cm) hits cache without calling resolver.
    const auto z2 = cache.lookup("char-1", 100.5, 200.5, resolve);
    assert(z2.has_value() && *z2 == 1012.0 && calls == 1 && cache.hits() == 1);

    // 3. Horizontal move > 1 cm invalidates and refreshes.
    const auto z3 = cache.lookup("char-1", 110.0, 200.0, resolve);
    assert(z3.has_value() && *z3 == 1013.0 && calls == 2 && cache.misses() == 2);

    // 4. Nullopt landscape results are also cached while stationary.
    auto none_resolver = [&](double, double) -> std::optional<double> {
        ++calls;
        return std::nullopt;
    };
    const auto n1 = cache.lookup("char-2", 0.0, 0.0, none_resolver);
    const auto n2 = cache.lookup("char-2", 0.2, 0.2, none_resolver);
    assert(!n1.has_value() && !n2.has_value() && calls == 3 && cache.hits() == 2);

    // 5. Non-finite coordinates return nullopt without polluting the cache.
    const double nan = std::numeric_limits<double>::quiet_NaN();
    assert(!cache.lookup("char-1", nan, 0.0, resolve).has_value());
    assert(calls == 3);

    // 6. forget() removes a disconnected character cleanly.
    assert(cache.size() == 2);
    cache.forget("char-1");
    assert(cache.size() == 1);
    (void)cache.lookup("char-1", 110.0, 200.0, resolve);
    assert(calls == 4);

    std::cout << "test_contender_floor_cache: all passed\n";
    return 0;
}
