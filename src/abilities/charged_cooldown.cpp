#include "abilities/charged_cooldown.h"

#include <algorithm>

namespace aoc::abilities {

void ChargedCooldown::spend(int32_t ceiling) {
    if (maximum != ceiling) { maximum = ceiling; remaining = ceiling; spent = 0; }
    if (remaining > 0) ++spent;
    remaining = std::max(0, remaining - 1);
}

int32_t ChargedCooldown::shift(double delta, double now) {
    if (!running()) return 0;
    refill_at += delta;
    int32_t back = 0;
    for (double at = refill_at; at <= now && remaining + back < maximum; at += seconds) ++back;
    return back;
}

}  // namespace aoc::abilities
