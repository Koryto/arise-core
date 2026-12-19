#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace aoc::combat {

struct WeaponHitTarget {
    uint64_t actor = 0;
    std::array<double, 3> at{};
};

// WeaponCombo_TargetCountScaling uses the selected actor only when it is
// admitted to this hit. Native146A3D2C0 chooses the closest actual actor by
// XYZ double distance, retaining the first array member on equal distance.
uint64_t weapon_hit_primary(const std::vector<WeaponHitTarget>& admitted,
    uint64_t selected, const std::array<double, 3>& caster);

}  // namespace aoc::combat
