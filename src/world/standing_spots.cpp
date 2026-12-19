#include "world/standing_spots.h"

namespace aoc::world {

void StandingSpots::add(uint64_t instance, double x_cm, double y_cm) {
    spots_.emplace(instance, std::make_pair(x_cm, y_cm));
}

bool StandingSpots::stands(uint64_t instance, double x_cm, double y_cm) const {
    const auto [first, last] = spots_.equal_range(instance);
    for (auto it = first; it != last; ++it)
        if (gap_cm(it->second.first, it->second.second, x_cm, y_cm) <= kMatchCm) return true;
    return false;
}

}  // namespace aoc::world
