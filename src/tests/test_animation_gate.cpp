// Whether a held attack key may swing thirty-five times a second.
#include "abilities/animation_gate.h"
#undef NDEBUG
#include <cassert>
#include <iostream>
#include <vector>

using namespace aoc::abilities;
using namespace std::chrono_literals;

int main() {
    const auto t0 = AnimationClock::time_point{} + 1h;   // any absolute moment
    const auto gate = 400ms;                             // a dagger's opening step

    // A character that is not animating starts at once and waits for nothing.
    {
        const auto verdict = admit({}, t0);
        assert(verdict.accepted && !verdict.queued && verdict.start == t0);
    }

    // One use running: the next queues behind it rather than being refused.
    // That buffered swing is what keeps a combo from dropping a step when the
    // player presses slightly early.
    {
        AnimationState running{t0, t0 + gate};
        const auto verdict = admit(running, t0 + 100ms);
        assert(verdict.accepted && verdict.queued && verdict.start == t0 + gate);
    }

    // A second one is refused. This is the whole fix: the server used to
    // accept it and push the queue further out, so a key held down applied
    // damage every time the client sent a frame -- measured at 17 ms apart,
    // while the log reported each use starting 1569 ms late.
    {
        AnimationState queued{t0 + gate, t0 + gate + gate};   // starts in the future
        assert(!admit(queued, t0 + 100ms).accepted);
        assert(!admit(queued, t0 + gate - 1ms).accepted);
        // ...right up to the moment the queued use actually begins.
        assert(admit(queued, t0 + gate).accepted);
    }

    // Holding the key through a whole swing yields one use per gate, not one
    // per packet. Ticking every 17 ms the way the client sends:
    {
        AnimationState state{};
        std::vector<AnimationClock::time_point> starts;
        int triggers = 0;
        for (int tick = 0; tick <= 1000 / 17; ++tick) {
            ++triggers;
            const auto verdict = admit(state, t0 + tick * 17ms);
            if (!verdict.accepted) continue;
            starts.push_back(verdict.start);
            state.started = verdict.start;
            state.free_at = verdict.start + gate;
        }
        // What matters is the spacing, not the count: every accepted use
        // begins exactly one gate after the one before it, whatever rate the
        // triggers arrive at. The first two are the opening swing and the
        // swing buffered behind it, which is why a second of a 400 ms gate
        // holds four rather than three.
        assert(starts.size() == 4);
        for (size_t i = 1; i < starts.size(); ++i)
            assert(starts[i] - starts[i - 1] == gate);
        assert(starts.front() == t0);
        std::cout << "animation gate: " << triggers << " triggers in a second become "
                  << starts.size() << " uses, one every "
                  << std::chrono::duration_cast<std::chrono::milliseconds>(gate).count()
                  << " ms\n";
    }

    // A held ability -- the block -- is recognised by its repeats, which is
    // all the hold is for. It refuses nothing: an attack during a block goes
    // through, because the client will not be talked out of offering one.
    {
        const uint64_t guard = 0x621f69885678;      // General_Guard
        const uint64_t dagger = 0x5429e58447090000; // WeaponCombo_Melee_DW_Daggers
        HeldAbility held{guard, t0 + kHoldGrace};

        // The block's own repeats say the key is still down. Treating one as
        // a fresh use is what made the block flicker: the gate refused it as
        // "one already queued" and the refusal cancelled the player's block.
        assert(renews_hold(held, guard, t0));
        assert(renews_hold(held, guard, t0 + kHoldGrace - 1ms));
        assert(!renews_hold(held, guard, t0 + kHoldGrace));   // the key came up
        assert(!renews_hold(held, dagger, t0));               // a different ability
        assert(!renews_hold({}, guard, t0));                  // nothing held yet

        // A repeat 150 ms into the grace has 100 ms of hold left, and that
        // is what "pressed while its hold still stands (N ms left)" reports.
        // Read after `renew` it is the grace again, 250, for any press with
        // less left -- the order `handle_ability_trigger` must keep.
        assert(hold_left(held, t0 + 150ms) == 100ms);
        assert(hold_left(renew(held, guard, t0 + 150ms), t0 + 150ms) == kHoldGrace);

        // Holding for a second: one use, and every repeat after it absorbed.
        // The first hold spans the block's own animation -- 1.2023 s for
        // `CM_M_ABLT_Shield_Block_Notify_Montage` -- because the client sends
        // nothing at all while that plays.
        const auto block_animation = 1202ms;
        {
            HeldAbility hold{};
            size_t uses = 0, renewals = 0;
            auto last_end = AnimationClock::time_point{};
            for (int tick = 0; tick <= 1000 / 17; ++tick) {
                const auto at = t0 + tick * 17ms;
                const bool again = renews_hold(hold, guard, at);
                if (again) ++renewals; else ++uses;
                hold = renew(hold, guard, at, again ? kHoldGrace : block_animation);
                // The end never comes back towards us, which is the property
                // that keeps a hold alive across the animation's silence.
                assert(hold.until >= last_end);
                last_end = hold.until;
            }
            assert(uses == 1 && renewals == 58);
            assert(hold.until >= t0 + block_animation);
            assert(hold.until == t0 + 58 * 17ms + kHoldGrace);
        }

        // A swing inside a block: the client stops repeating the block's
        // trigger while the swing animates, and the hold has to outlast it.
        // Measured gaps of 187, 246, 264 and 670 ms all exceed the grace.
        {
            const auto swing_ends = t0 + 400ms;
            auto hold = renew({}, guard, t0, kHoldGrace);
            assert(!renews_hold(hold, guard, t0 + 670ms));   // the gap wins
            hold = busy_until(hold, swing_ends + kHoldGrace);
            assert(renews_hold(hold, guard, t0 + 640ms));    // the swing covers it
            // It only ever pushes the end out, never pulls it in.
            assert(busy_until(hold, t0).until == hold.until);
            assert(busy_until({}, t0 + 1s).ability_id == 0);  // nothing held
        }

        // The measured gap: a block starts and the client goes quiet for
        // 620 ms. Only the animation-long first hold still recognises a
        // repeat after it.
        assert(renews_hold(renew({}, guard, t0, block_animation), guard, t0 + 620ms));
        assert(!renews_hold(renew({}, guard, t0), guard, t0 + 620ms));

        // Let go: the key came up on this hold, so the next trigger of the
        // same ability is a press, however soon it comes. The live log's
        // Guard: pressed as instance 2, let go 154 ms later, pressed again as
        // instance 3 at 764 ms -- inside the block's 1.2 s first hold, which
        // read it as a repeat and answered nothing.
        {
            const auto pressed = renew({}, guard, t0, block_animation);
            assert(renews_hold(pressed, guard, t0 + 764ms));      // what it did
            const auto released = let_go(pressed, guard, t0 + 154ms);
            assert(released.ability_id == guard && released.until == t0 + 154ms);
            assert(!renews_hold(released, guard, t0 + 764ms));    // a press now
            assert(!renews_hold(released, guard, t0 + 155ms));
            // Only this ability's hold, and only one still standing.
            assert(let_go(pressed, dagger, t0 + 154ms).until == pressed.until);
            assert(let_go(pressed, guard, pressed.until + 1ms).until == pressed.until);
            assert(let_go({}, guard, t0).ability_id == 0);
        }
    }

    // A free_at further out than the wait allows is a drifted clock, not a
    // queue: the use starts now rather than stalling the fight.
    {
        AnimationState stale{t0, t0 + 10s};
        const auto verdict = admit(stale, t0 + 1ms);
        assert(verdict.accepted && !verdict.queued && verdict.start == t0 + 1ms);
    }

    return 0;
}
