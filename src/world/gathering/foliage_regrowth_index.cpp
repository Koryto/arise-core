#include "world/gathering/foliage_regrowth_index.h"
#include "world/gathering/foliage_cells.h"

#include <algorithm>

namespace aoc::world {

void FoliageRegrowthIndex::track(uint64_t actor_id) {
    tracked_actors_.insert(actor_id);
}

void FoliageRegrowthIndex::untrack(uint64_t actor_id) {
    tracked_actors_.erase(actor_id);
}

bool FoliageRegrowthIndex::contains(uint64_t actor_id) const {
    return tracked_actors_.count(actor_id) != 0;
}

bool FoliageRegrowthIndex::any_timed(const std::vector<FoliageComponentState>& states) {
    return std::any_of(states.begin(), states.end(),
                       [](const FoliageComponentState& state) { return state.timed(); });
}

void ActiveFoliageViews::activate(uint64_t actor_id) {
    active_actors_.insert(actor_id);
}

void ActiveFoliageViews::deactivate(uint64_t actor_id) {
    active_actors_.erase(actor_id);
}

bool ActiveFoliageViews::contains(uint64_t actor_id) const {
    return active_actors_.count(actor_id) != 0;
}

}  // namespace aoc::world
