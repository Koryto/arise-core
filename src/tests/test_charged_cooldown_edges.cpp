// Edge cases, limits, and sizing boundaries of ChargedCooldown (abilities/charged_cooldown.h).
#include "abilities/charged_cooldown.h"
#include <iostream>
#undef NDEBUG
#include <cassert>

using namespace aoc::abilities;

int main() {
    // Default-constructed fields start at zero, notably maximum == 0 so the first use sizes the pool (review of MR !39).
    {
        ChargedCooldown cd;
        assert(cd.remaining == 0);
        assert(cd.maximum == 0);
        assert(cd.seconds == 0.0f);
        assert(cd.window_start == 0.0);
        assert(cd.refill_at == 0.0);
        assert(cd.due_at == 0.0);
        assert(cd.spent == 0);
    }

    // Sizing to zero ceiling leaves pool empty and spent count at zero.
    {
        ChargedCooldown cd;
        cd.spend(0);
        assert(cd.maximum == 0);
        assert(cd.remaining == 0);
        assert(cd.spent == 0);
        cd.spend(0);
        assert(cd.maximum == 0);
        assert(cd.remaining == 0);
        assert(cd.spent == 0);

        // Transitioning from a non-zero pool to ceiling 0 resets maximum, remaining, and spent.
        ChargedCooldown sized;
        sized.spend(2);
        assert(sized.maximum == 2 && sized.remaining == 1 && sized.spent == 1);
        sized.spend(0);
        assert(sized.maximum == 0);
        assert(sized.remaining == 0);
        assert(sized.spent == 0);
    }

    // Negative ceiling resets spent to zero and clamps remaining to zero via std::max.
    {
        ChargedCooldown cd;
        cd.spend(-1);
        assert(cd.maximum == -1);
        assert(cd.remaining == 0);
        assert(cd.spent == 0);
        cd.spend(-1);
        assert(cd.maximum == -1);
        assert(cd.remaining == 0);
        assert(cd.spent == 0);
    }

    // Reducing pool ceiling resets spent and initializes remaining to ceiling - 1.
    {
        ChargedCooldown cd;
        cd.spend(4);
        cd.spend(4);
        assert(cd.maximum == 4 && cd.remaining == 2 && cd.spent == 2);
        cd.spend(2);
        assert(cd.maximum == 2 && cd.remaining == 1 && cd.spent == 1);

        // Downsizing an exhausted pool resets spent and refills to new ceiling minus one.
        ChargedCooldown exhausted;
        exhausted.spend(3);
        exhausted.spend(3);
        exhausted.spend(3);
        exhausted.spend(3);
        assert(exhausted.maximum == 3 && exhausted.remaining == 0 && exhausted.spent == 3);
        exhausted.spend(1);
        assert(exhausted.maximum == 1 && exhausted.remaining == 0 && exhausted.spent == 1);

        // Cascading downsizing resets pool at each new lower ceiling.
        ChargedCooldown cascade;
        cascade.spend(5);
        assert(cascade.maximum == 5 && cascade.remaining == 4 && cascade.spent == 1);
        cascade.spend(3);
        assert(cascade.maximum == 3 && cascade.remaining == 2 && cascade.spent == 1);
        cascade.spend(1);
        assert(cascade.maximum == 1 && cascade.remaining == 0 && cascade.spent == 1);
    }

    // Boundary checks: matching ceiling preserves spent, while ceiling + 1 and ceiling - 1 resize and reset spent.
    {
        ChargedCooldown cd;
        cd.spend(2);
        assert(cd.maximum == 2 && cd.remaining == 1 && cd.spent == 1);
        // Tie: ceiling == maximum (2 == 2) does not resize, accumulates spent.
        cd.spend(2);
        assert(cd.maximum == 2 && cd.remaining == 0 && cd.spent == 2);
        // Off-by-one above: ceiling == maximum + 1 (3 != 2) triggers resize.
        cd.spend(3);
        assert(cd.maximum == 3 && cd.remaining == 2 && cd.spent == 1);
        // Off-by-one below: ceiling == maximum - 1 (2 != 3) triggers resize.
        cd.spend(2);
        assert(cd.maximum == 2 && cd.remaining == 1 && cd.spent == 1);
    }

    // Repeated spends on an exhausted pool neither decrease remaining below zero nor increment spent.
    {
        ChargedCooldown cd;
        cd.spend(2);
        cd.spend(2);
        assert(cd.maximum == 2 && cd.remaining == 0 && cd.spent == 2);
        cd.spend(2);
        cd.spend(2);
        cd.spend(2);
        assert(cd.maximum == 2 && cd.remaining == 0 && cd.spent == 2);
    }

    // Negative remaining values are clamped to zero by std::max and do not increment spent.
    {
        ChargedCooldown cd;
        cd.spend(3);
        assert(cd.maximum == 3 && cd.remaining == 2 && cd.spent == 1);
        cd.remaining = -1;
        cd.spend(3);
        assert(cd.remaining == 0 && cd.spent == 1);
        cd.remaining = -5;
        cd.spend(3);
        assert(cd.remaining == 0 && cd.spent == 1);
    }

    // Metadata and timing fields (seconds, window_start, refill_at, due_at) are never modified by spend().
    {
        ChargedCooldown cd;
        cd.seconds = 8.0f;
        cd.window_start = 1789385397.638; // Mage_Firebolt start (docs/cooldown-clock.md)
        cd.refill_at = 1789385405.638;    // Mage_Firebolt end (docs/cooldown-clock.md)
        cd.due_at = 1789385399.0;

        cd.spend(3);
        assert(cd.maximum == 3 && cd.remaining == 2 && cd.spent == 1);
        assert(cd.seconds == 8.0f);
        assert(cd.window_start == 1789385397.638);
        assert(cd.refill_at == 1789385405.638);
        assert(cd.due_at == 1789385399.0);

        cd.spend(3);
        assert(cd.maximum == 3 && cd.remaining == 1 && cd.spent == 2);
        assert(cd.seconds == 8.0f);
        assert(cd.window_start == 1789385397.638);
        assert(cd.refill_at == 1789385405.638);
        assert(cd.due_at == 1789385399.0);

        cd.spend(5);
        assert(cd.maximum == 5 && cd.remaining == 4 && cd.spent == 1);
        assert(cd.seconds == 8.0f);
        assert(cd.window_start == 1789385397.638);
        assert(cd.refill_at == 1789385405.638);
        assert(cd.due_at == 1789385399.0);
    }

    // Single-charge abilities accumulate spent across multiple refill-spend cycles without pool reset.
    {
        ChargedCooldown cd;
        cd.spend(1);
        assert(cd.maximum == 1 && cd.remaining == 0 && cd.spent == 1);

        cd.remaining += 1;
        cd.spend(1);
        assert(cd.maximum == 1 && cd.remaining == 0 && cd.spent == 2);

        cd.remaining += 1;
        cd.spend(1);
        assert(cd.maximum == 1 && cd.remaining == 0 && cd.spent == 3);

        cd.remaining += 1;
        cd.spend(1);
        assert(cd.maximum == 1 && cd.remaining == 0 && cd.spent == 4);

        cd.spend(1);
        assert(cd.maximum == 1 && cd.remaining == 0 && cd.spent == 4);
    }

    // Multi-charge pools accumulate spent through partial refills and handle remaining exceeding maximum.
    {
        ChargedCooldown cd;
        cd.spend(4);
        cd.spend(4);
        cd.spend(4);
        cd.spend(4);
        assert(cd.maximum == 4 && cd.remaining == 0 && cd.spent == 4);
        cd.spend(4);
        assert(cd.maximum == 4 && cd.remaining == 0 && cd.spent == 4);

        cd.remaining += 2;
        cd.spend(4);
        assert(cd.maximum == 4 && cd.remaining == 1 && cd.spent == 5);
        cd.spend(4);
        assert(cd.maximum == 4 && cd.remaining == 0 && cd.spent == 6);
        cd.spend(4);
        assert(cd.maximum == 4 && cd.remaining == 0 && cd.spent == 6);

        // When remaining is set above maximum, spend decrements it without resetting pool.
        cd.remaining = 6;
        cd.spend(4);
        assert(cd.maximum == 4 && cd.remaining == 5 && cd.spent == 7);
    }

    // Stepping through a 5-charge pool verifies exact remaining decrements and spent increments to exhaustion.
    {
        ChargedCooldown cd;
        cd.spend(5);
        assert(cd.maximum == 5 && cd.remaining == 4 && cd.spent == 1);
        cd.spend(5);
        assert(cd.maximum == 5 && cd.remaining == 3 && cd.spent == 2);
        cd.spend(5);
        assert(cd.maximum == 5 && cd.remaining == 2 && cd.spent == 3);
        cd.spend(5);
        assert(cd.maximum == 5 && cd.remaining == 1 && cd.spent == 4);
        cd.spend(5);
        assert(cd.maximum == 5 && cd.remaining == 0 && cd.spent == 5);
        cd.spend(5);
        assert(cd.maximum == 5 && cd.remaining == 0 && cd.spent == 5);
    }

    // Copying a ChargedCooldown produces an independent instance with identical fields.
    {
        ChargedCooldown cd;
        cd.seconds = 30.0f;                 // Mage_Blink duration (docs/cooldown-clock.md)
        cd.window_start = 1789385362.836;   // Mage_Blink start (docs/cooldown-clock.md)
        cd.refill_at = 1789385392.836;      // Mage_Blink end (docs/cooldown-clock.md)
        cd.due_at = 0.0;
        cd.spend(1);
        assert(cd.maximum == 1 && cd.remaining == 0 && cd.spent == 1);

        ChargedCooldown copy = cd;
        assert(copy.maximum == 1);
        assert(copy.remaining == 0);
        assert(copy.spent == 1);
        assert(copy.seconds == 30.0f);
        assert(copy.window_start == 1789385362.836);
        assert(copy.refill_at == 1789385392.836);
        assert(copy.due_at == 0.0);

        copy.spend(3);
        assert(copy.maximum == 3 && copy.remaining == 2 && copy.spent == 1);
        assert(cd.maximum == 1 && cd.remaining == 0 && cd.spent == 1);
        assert(cd.seconds == 30.0f);
        assert(cd.window_start == 1789385362.836);
        assert(cd.refill_at == 1789385392.836);
        assert(cd.due_at == 0.0);
    }

    std::cout << "test_charged_cooldown_edges: ok\n";
    return 0;
}
