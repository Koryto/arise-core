#pragma once
// What one scaled damage number was made of: the record's coefficient, the
// caster's power, the share left after the target's mitigation and the level
// difference's factor. `result == max(1, round(base * power * mitigation * level * mult))`.
#include <cstdint>

namespace aoc::abilities {

struct ScaledInputs {
    double base = 0, power = 0, mitigation = 1, level = 1;
    int32_t result = 0;
    double mult = 1;  // the caster's DamageMult stat mods; 1 when none
    uint64_t caster = 0, target = 0;
};

}  // namespace aoc::abilities
