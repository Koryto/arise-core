#include "features/freeholds/data/plant_growth.h"

#include "features/freeholds/data/freehold_plant_catalog.h"
#include "world/gathering/gathering.h"

#include <cmath>
#include <cstddef>
#include <limits>
#include <stdexcept>

namespace aoc::freeholds {

namespace {

// The stage a plant `elapsed` seconds old stands in, and the elapsed time at which that stage ends (infinity for the last).
struct Position {
    size_t index = 0;
    double ends_at = 0;
};

Position position_at(const GrowthTimeline& timeline, double planted_at, double now) {
    if (timeline.stages.empty()) throw std::invalid_argument("empty growth timeline");
    // Before planting, or not a number: the start. Written as "elapsed is above zero", so NaN lands here too.
    const double elapsed = now - planted_at;
    const double age = elapsed > 0 ? elapsed : 0.0;
    double ends = 0;
    for (size_t i = 0; i + 1 < timeline.stages.size(); ++i) {
        ends += timeline.stages[i].seconds;
        if (age < ends) return {i, ends};
    }
    return {timeline.stages.size() - 1, std::numeric_limits<double>::infinity()};
}

}  // namespace

std::optional<GrowthTimeline> PlantGrowth::timeline_of(const FreeholdPlantable& plant, const aoc::world::GatheringCatalog& gathering) {
    const auto* def = gathering.gatherable_actor_def(plant.actor_def_id);
    if (!def || !def->foliage_data_id) return std::nullopt;
    const auto* foliage = gathering.foliage_data(*def->foliage_data_id);
    if (!foliage) return std::nullopt;

    GrowthTimeline timeline;
    for (uint32_t state = plant.min_state; state <= plant.max_state; ++state) {
        const auto record = foliage->states.find(state);
        if (record == foliage->states.end()) return std::nullopt;
        const auto* found = gathering.foliage_state(record->second);
        if (!found) return std::nullopt;
        // A state the plant leaves must last: a lifecycle that is zero, negative or not a number is a state with no end or no length.
        const double seconds = found->lifecycle_duration;
        if (state < plant.max_state && !(std::isfinite(seconds) && seconds > 0)) return std::nullopt;
        timeline.stages.push_back({state, seconds});
    }
    return timeline;
}

uint32_t PlantGrowth::stage_at(const GrowthTimeline& timeline, double planted_at, double now) {
    return timeline.stages[position_at(timeline, planted_at, now).index].state;
}

std::optional<double> PlantGrowth::next_change_at(const GrowthTimeline& timeline, double planted_at, double now) {
    const Position position = position_at(timeline, planted_at, now);
    if (std::isinf(position.ends_at)) return std::nullopt;
    return planted_at + position.ends_at;
}

double PlantGrowth::lifespan_after_harvest(const FreeholdPlantable& plant) {
    // Written as "above the floor", so a time that is not a number lands on the floor too (the retail comparison, `<= 3.0`, would keep it).
    return plant.mesh_lifetime_s > kMinLifespanSeconds ? plant.mesh_lifetime_s : kMinLifespanSeconds;
}

}  // namespace aoc::freeholds
