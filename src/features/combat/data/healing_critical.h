#pragma once

#include <cstdint>
#include <memory>

namespace aoc::combat {

struct HealingCritical {
    uint8_t flags = 0;
    double multiplier = 1;
};

// FAbilityHitRecordBase's ForceRoll wins over ForceCant. Otherwise the
// native cache requires an elemental/healing tag and a Health stat mod.
bool healing_critical_eligible(bool force_roll, bool force_cant, bool tagged_health);

// CL439850 protocol-ref: the rate and the random word are quantized before
// comparison. Supplying the native 15-bit word keeps boundary tests exact.
bool healing_critical_roll(float rate, uint16_t word);

// Owned by the effect engine and used on its event-loop thread. One draw
// per eligible target/hit, including each new tick; never cached on effects.
class HealingCriticalRoller {
public:
    HealingCriticalRoller();
    explicit HealingCriticalRoller(uint32_t seed);
    ~HealingCriticalRoller();
    HealingCriticalRoller(const HealingCriticalRoller& other);
    HealingCriticalRoller& operator=(const HealingCriticalRoller& other);
    uint16_t draw();
private:
    // MSVC's mt19937 is 5 KB. Keep that state off callers' stacks while
    // retaining this instance's seed, sequence and value-copy semantics.
    struct State;
    std::unique_ptr<State> rolls_;
};

}  // namespace aoc::combat
