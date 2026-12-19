// ============================================================================
//  tests/test_population_relevancy_index.cpp
//
//  Unit tests for aoc::world::PopulationRelevancyIndex (Perf/OOP Wave 8).
// ============================================================================
#ifdef NDEBUG
#undef NDEBUG
#endif

#include "world/population_relevancy_index.h"

#include <algorithm>
#include <cassert>
#include <iostream>
#include <vector>

using aoc::world::PopulationRelevancyIndex;

int main() {
    PopulationRelevancyIndex index;
    assert(index.size() == 0);
    assert(index.find(1) == nullptr);

    int payloads[5] = {10, 20, 30, 40, 50};
    std::vector<PopulationRelevancyIndex::Entry> entries = {
        {1, 0.0, 0.0, &payloads[0]},
        {2, 5000.0, 0.0, &payloads[1]},
        {3, -4999.0, 0.0, &payloads[2]},
        {4, 15000.0, 15000.0, &payloads[3]},
        {5, 100.0, 100.0, &payloads[4]},
    };

    index.rebuild(6000.0, entries);
    assert(index.size() == 5);
    assert(index.matches(5, 6000.0));
    assert(!index.matches(6, 6000.0));
    assert(!index.matches(5, 8000.0));

    // O(1) lookup by actor id.
    assert(index.find(1) == &payloads[0]);
    assert(index.find(4) == &payloads[3]);
    assert(index.find(999) == nullptr);

    // Spatial collect within 5000 cm of origin (accept all).
    std::vector<const void*> out;
    index.collect_within(0.0, 0.0, 5000.0, out, [](uint64_t) { return true; });
    assert(out.size() == 4);
    assert(std::find(out.begin(), out.end(), &payloads[0]) != out.end());
    assert(std::find(out.begin(), out.end(), &payloads[1]) != out.end());
    assert(std::find(out.begin(), out.end(), &payloads[2]) != out.end());
    assert(std::find(out.begin(), out.end(), &payloads[4]) != out.end());
    assert(std::find(out.begin(), out.end(), &payloads[3]) == out.end());

    // Pre-filtering predicate skips already-opened actors before pushing into out.
    out.clear();
    index.collect_within(0.0, 0.0, 5000.0, out, [](uint64_t actor) { return actor != 1 && actor != 5; });
    assert(out.size() == 2);
    assert(std::find(out.begin(), out.end(), &payloads[1]) != out.end());
    assert(std::find(out.begin(), out.end(), &payloads[2]) != out.end());

    // Incremental insert & remove preserve O(1) lookup and spatial membership.
    int extra_payload = 60;
    index.insert({6, 200.0, -200.0, &extra_payload});
    assert(index.size() == 6);
    assert(index.find(6) == &extra_payload);
    out.clear();
    index.collect_within(0.0, 0.0, 500.0, out, [](uint64_t) { return true; });
    assert(std::find(out.begin(), out.end(), &extra_payload) != out.end());

    index.remove(6, 200.0, -200.0);
    assert(index.size() == 5);
    assert(index.find(6) == nullptr);
    out.clear();
    index.collect_within(0.0, 0.0, 500.0, out, [](uint64_t) { return true; });
    assert(std::find(out.begin(), out.end(), &extra_payload) == out.end());

    // Invalidation forces matches() false until next rebuild.
    index.invalidate();
    assert(!index.matches(5, 6000.0));

    index.clear();
    assert(index.size() == 0);
    assert(index.find(1) == nullptr);

    std::cout << "population relevancy index: all checks passed\n";
    return 0;
}
