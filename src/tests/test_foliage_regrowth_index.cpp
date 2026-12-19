#include "world/gathering/foliage_regrowth_index.h"
#include "world/gathering/foliage_cells.h"

#undef NDEBUG
#include <cassert>
#include <iostream>
#include <map>
#include <vector>

int main() {
    using namespace aoc::world;

    // 1. FoliageRegrowthIndex tracks only cells with timed components and sweeps
    //    them in ascending actor order, untracking cells once regrowth finishes.
    {
        std::map<uint64_t, std::vector<FoliageComponentState>> cells;
        cells[300].resize(2);
        cells[100].resize(1);
        cells[200].resize(1);

        FoliageRegrowthIndex index;
        assert(index.empty());
        assert(!FoliageRegrowthIndex::any_timed(cells[100]));

        // Deplete one instance in cell 300 (due at t=50) and one in cell 100 (due at t=100).
        // Cell 200 stays untouched and must never be visited.
        assert(cells[300][1].deplete(7, kFoliageStateEmpty, 50.0));
        assert(cells[100][0].deplete(3, kFoliageStateEmpty, 100.0));
        assert(FoliageRegrowthIndex::any_timed(cells[300]));
        assert(FoliageRegrowthIndex::any_timed(cells[100]));

        index.track(300);
        index.track(100);
        index.track(100);  // idempotent
        assert(index.size() == 2);
        assert(index.contains(100) && index.contains(300) && !index.contains(200));

        // Deterministic ascending actor order on for_each_tracked (season rescale path).
        std::vector<uint64_t> seen;
        index.for_each_tracked([&](uint64_t actor) { seen.push_back(actor); });
        assert((seen == std::vector<uint64_t>{100, 300}));

        // Sweep at t=60: cell 300 finishes regrowth and is automatically untracked;
        // cell 100 remains tracked until t=100.
        std::vector<uint64_t> swept;
        index.sweep([&](uint64_t actor) {
            swept.push_back(actor);
            auto& states = cells.at(actor);
            for (auto& st : states) st.advance(60.0, [](uint8_t) { return FoliageStep{true}; });
            return FoliageRegrowthIndex::any_timed(states);
        });
        assert((swept == std::vector<uint64_t>{100, 300}));
        assert(index.size() == 1 && index.contains(100) && !index.contains(300));

        // Sweep at t=100: cell 100 finishes regrowth and index becomes empty.
        swept.clear();
        index.sweep([&](uint64_t actor) {
            swept.push_back(actor);
            auto& states = cells.at(actor);
            for (auto& st : states) st.advance(100.0, [](uint8_t) { return FoliageStep{true}; });
            return FoliageRegrowthIndex::any_timed(states);
        });
        assert((swept == std::vector<uint64_t>{100}));
        assert(index.empty());

        // Explicit untrack (retired settlement cell reaped before expiry).
        index.track(999);
        assert(index.contains(999));
        index.untrack(999);
        assert(!index.contains(999) && index.empty());
    }

    // 2. Suppressed-only component (respawn_at == 0) is not timed; deplete_suppressed makes it timed.
    {
        std::vector<FoliageComponentState> states(1);
        assert(states[0].suppress(42));
        assert(!FoliageRegrowthIndex::any_timed(states));
        assert(states[0].deplete_suppressed(42, kFoliageStateEmpty, 250.0, uint8_t{1}));
        assert(FoliageRegrowthIndex::any_timed(states));
    }

    // 3. ActiveFoliageViews tracks only non-dormant views and sweeps cleanly.
    {
        ActiveFoliageViews active;
        assert(active.empty());

        active.activate(50);
        active.activate(10);
        active.activate(30);
        active.activate(10);  // idempotent
        assert(active.size() == 3);

        std::vector<uint64_t> visited;
        active.sweep([&](uint64_t actor) {
            visited.push_back(actor);
            // Suppose actor 10 and 50 completed their Dormancy close; 30 is still delivering.
            return actor == 30;
        });
        assert((visited == std::vector<uint64_t>{10, 30, 50}));
        assert(active.size() == 1 && active.contains(30));
        assert(!active.contains(10) && !active.contains(50));

        active.deactivate(30);
        assert(active.empty());

        active.activate(77);
        active.clear();
        assert(active.empty());
    }

    std::cout << "test_foliage_regrowth_index: all passed\n";
    return 0;
}
