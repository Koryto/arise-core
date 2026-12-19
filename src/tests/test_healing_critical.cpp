#include "features/combat/data/healing_critical.h"

#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <limits>

int main() {
    using aoc::combat::healing_critical_eligible;
    using aoc::combat::healing_critical_roll;
    using aoc::combat::HealingCriticalRoller;
    // A large inline mt19937 overflowed test_effect_engine's 1 MiB
    // Windows stack before main. Keep ownership small, rather than
    // increasing the executable's stack or changing the RNG algorithm.
    static_assert(sizeof(HealingCriticalRoller) <= 2 * sizeof(void*));
    {
        HealingCriticalRoller original;
        auto copied = original;
        for (int i = 0; i < 64; ++i) {
            const auto word = original.draw();
            assert(word <= 32767 && copied.draw() == word);
        }
        // Copying preserves the current sequence, with independent state.
        // Advancing a third copy must not consume either live sequence.
        auto expected = original;
        auto advanced = original;
        for (int i = 0; i < 31; ++i) (void)advanced.draw();
        for (int i = 0; i < 64; ++i) assert(original.draw() == expected.draw());
        copied = original;
        for (int i = 0; i < 64; ++i) assert(copied.draw() == original.draw());
        copied = copied;
        auto self_assigned = copied;
        for (int i = 0; i < 64; ++i) assert(copied.draw() == self_assigned.draw());
    }
    // Native force-roll means roll at the selected rate, not guaranteed
    // critical. It wins even when ForceCant is also set (146116BB7).
    assert(!healing_critical_eligible(false, false, false));
    assert(healing_critical_eligible(false, false, true));
    assert(!healing_critical_eligible(false, true, true));
    assert(healing_critical_eligible(true, true, false));
    assert(!healing_critical_roll(0.0f, 0));
    assert(!healing_critical_roll(-0.1f, 0));
    assert(!healing_critical_roll(std::numeric_limits<float>::quiet_NaN(), 0));

    // Independently pinned conversion boundaries from 14613B620:
    // rate*2000+.5 uses nearest-even then >>1; random*1000/32767 truncates.
    assert(!healing_critical_roll(0.0004999f, 0));
    assert(healing_critical_roll(0.0005f, 0));
    assert(healing_critical_roll(0.001f, 32));   // random bucket 0 < 1
    assert(!healing_critical_roll(0.001f, 33));  // random bucket 1 == 1
    assert(healing_critical_roll(0.0015f, 65));  // random bucket 1 < 2
    assert(!healing_critical_roll(0.0015f, 66)); // random bucket 2 == 2
    assert(healing_critical_roll(0.5f, 16383));
    assert(!healing_critical_roll(0.5f, 16384));
    assert(healing_critical_roll(1.0f, 32767)); // endpoint caps at 999
    assert(healing_critical_roll(0.5f, 0x8000)); // native input masks to 15 bits
}
