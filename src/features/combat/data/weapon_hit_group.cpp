#include "features/combat/data/weapon_hit_group.h"

#include <cmath>
#include <limits>

namespace aoc::combat {

uint64_t weapon_hit_primary(const std::vector<WeaponHitTarget>& admitted,
    uint64_t selected, const std::array<double, 3>& caster) {
    for (const auto& target : admitted)
        if (target.actor && target.actor == selected) return selected;
    double nearest = std::numeric_limits<double>::infinity();
    uint64_t primary = 0;
    for (const auto& target : admitted) {
        if (!target.actor) continue;
        const double dx = target.at[0] - caster[0], dy = target.at[1] - caster[1], dz = target.at[2] - caster[2];
        const double distance = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (distance < nearest) {
            nearest = distance;
            primary = target.actor;
        }
    }
    return primary;
}

}  // namespace aoc::combat
