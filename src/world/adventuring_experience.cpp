#include "world/adventuring_experience.h"

namespace aoc::world {

std::optional<int64_t> adventuring_experience_cap(const ExperienceCurve& curve) {
    if (curve.max_level() <= kAdventuringEarnedLevelCap) return std::nullopt;
    return curve.minimum_for(kAdventuringEarnedLevelCap + 1) - 1;
}

int64_t client_adventuring_experience(int64_t total) {
    const auto cap = adventuring_experience_cap(*adventuring_experience_curve());
    return cap ? std::min(total, *cap) : total;
}

}  // namespace aoc::world
