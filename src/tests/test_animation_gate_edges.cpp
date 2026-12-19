// Exact-value edges of the gate: the default `queued` of a refusal, the
// kMaxAnimationWait boundary, the 250 ms hold grace at the end of a busy
// window, and a hold that names a different ability than the one triggered.
#include "abilities/animation_gate.h"
#undef NDEBUG
#include <cassert>
#include <chrono>
#include <iostream>
#include <cstdint>

using namespace aoc::abilities;
using namespace std::chrono_literals;

int main() {
    const auto t0 = AnimationClock::time_point{} + 1h;   // any absolute moment
    const uint64_t guard = 0x621f69885678;               // General_Guard
    const uint64_t dagger = 0x5429e58447090000;         // WeaponCombo_Melee_DW_Daggers

    // A refused use is `{}`: the default member initialiser of `queued` is
    // false, so "refused" and "waiting its turn" are different answers and the
    // caller can tell them apart without looking at `accepted`.
    {
        const AnimationState second{t0 + 400ms, t0 + 800ms};   // one already queued
        const auto refused = admit(second, t0 + 100ms);
        assert(!refused.accepted);
        assert(!refused.queued);
        assert(refused.start == AnimationClock::time_point{});

        const AnimationAdmission none{};
        assert(!none.accepted);
        assert(!none.queued);
    }

    // A use that is running queues only while its free_at is within
    // kMaxAnimationWait of now. The wait is itself the limit, so a free_at
    // exactly kMaxAnimationWait out still queues and one millisecond further
    // out is a drifted clock that starts the use at once.
    {
        const auto wait = kMaxAnimationWait;                  // 3000 ms
        const AnimationState at_limit{t0, t0 + wait};
        const auto still_a_queue = admit(at_limit, t0);
        assert(still_a_queue.accepted);
        assert(still_a_queue.queued);
        assert(still_a_queue.start == t0 + wait);

        const AnimationState past_limit{t0, t0 + wait + 1ms};
        const auto drifted = admit(past_limit, t0);
        assert(drifted.accepted);
        assert(!drifted.queued);
        assert(drifted.start == t0);

        // The same boundary, with the caller supplying the wait: a use that
        // ends 2 ms out is past a 1 ms wait and runs now.
        const auto short_wait = admit(AnimationState{t0, t0 + 2ms}, t0, 1ms);
        assert(short_wait.accepted && !short_wait.queued && short_wait.start == t0);
    }

    // The first hold of a held ability lasts kHoldGrace, 250 ms, and the grace
    // is what "the key came up" means: the last millisecond before it still
    // renews, the millisecond at it does not. A `least` shorter than the grace
    // cannot shorten it; a longer one is honoured.
    {
        const auto first = renew(HeldAbility{}, guard, t0);
        assert(first.ability_id == guard);
        assert(first.until == t0 + 250ms);
        assert(renews_hold(first, guard, t0 + 249ms));
        assert(!renews_hold(first, guard, t0 + 250ms));

        const auto shortened = renew(HeldAbility{}, guard, t0, 10ms);
        assert(shortened.until == t0 + 250ms);
        const auto lengthened = renew(HeldAbility{}, guard, t0, 251ms);
        assert(lengthened.until == t0 + 251ms);
    }

    // A swing pushes the hold out by the grace measured from the swing's end,
    // so a trigger exactly on that end is outside the hold again: 400 ms of
    // swing plus the 250 ms grace ends the hold at 650 ms, not a moment later.
    {
        const auto hold = busy_until(renew(HeldAbility{}, guard, t0),
                                     t0 + 400ms + kHoldGrace);
        assert(hold.ability_id == guard);
        assert(hold.until == t0 + 400ms + kHoldGrace);
        assert(renews_hold(hold, guard, t0 + 400ms + 249ms));
        assert(!renews_hold(hold, guard, t0 + 400ms + 250ms));
    }

    // The hold itself has to name the ability: a Guard hold still standing
    // does not own a swing made during the block, and a lapsed hold left in
    // the active array does not own anything once the field is cleared.
    {
        const HeldAbility held{guard, t0 + 1s};
        assert(held_by(held, guard));                 // the hold names it
        assert(!held_by(held, dagger));               // some other ability's hold
        assert(!held_by(HeldAbility{}, guard));       // nothing is held at all
        assert(!held_by(HeldAbility{}, 0));           // the field alone is not enough
    }

    std::cout << "animation gate edges: refusal queues nothing, a 3000 ms wait "
                 "still queues, the hold grace is 250 ms\n";
    return 0;
}
