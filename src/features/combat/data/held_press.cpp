// A press of a held ability's next charge inside its own hold; see held_press.h.
#include "features/combat/data/held_press.h"

namespace aoc::combat {

bool presses_again(const HeldUse& held, uint64_t ability_id, int32_t instance, bool spare_charge,
                   aoc::abilities::AnimationClock::time_point now) {
    if (!ability_id || held.ability_id != ability_id || instance == held.instance || !spare_charge) return false;
    return held.fills_at.time_since_epoch().count() != 0 && now >= held.fills_at;
}

}  // namespace aoc::combat
