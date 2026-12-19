// A connection's confirmed uses and projectile launches
// (`abilities/ability_history.h`): what `Ranger_Dash`'s activation
// requirement asks of its caster -- when they last fired, which ability they
// used last and which they are using now.
#include "abilities/ability_history.h"
#undef NDEBUG
#include <cassert>
#include <cmath>
#include <iostream>

using namespace aoc::abilities;
using namespace std::chrono_literals;

namespace {
// A montage that launches one projectile half a second in, and has no
// length of its own (so a use ends on its gate, `free_at`).
AbilityTiming one_launch() {
    AbilityTiming timing;
    AbilityEvent fire;
    fire.at = 0.5f;
    fire.montage = 0.5f;
    timing.fires.push_back(fire);
    return timing;
}
}  // namespace

int main() {
    const auto t0 = AbilityHistory::Clock::time_point{} + 1h;   // any absolute moment
    const uint64_t arrow = 0x5429e4e4fe4920a0ULL;                // an arrow shot
    const uint64_t dash = 0x5429e4e4fe4920aeULL;                 // Ranger_Dash
    const auto timing = one_launch();

    // Nothing confirmed yet: no last ability, none in use, never fired.
    {
        AbilityHistory history;
        assert(history.last_ability() == 0);
        assert(history.using_ability(t0) == 0);
        assert(std::isinf(history.seconds_since_projectile_fire(t0)));
    }

    // A confirmed use: last and current from its start, in use until its
    // gate, and its launch counted only once its moment has come.
    {
        AbilityHistory history;
        history.confirm(arrow, t0, t0 + 1s, &timing, 0, 1.0, 0.0, false);
        assert(history.last_ability() == arrow);
        assert(history.using_ability(t0 + 100ms) == arrow);
        history.advance(t0 + 400ms);
        assert(std::isinf(history.seconds_since_projectile_fire(t0 + 400ms)));
        history.advance(t0 + 600ms);
        assert(std::abs(history.seconds_since_projectile_fire(t0 + 600ms) - 0.1) < 1e-9);
        assert(history.using_ability(t0 + 1100ms) == 0);        // past its gate
        assert(history.last_ability() == arrow);                // still the last one
    }

    // A use that ends before its launch: the launch never counts, and it is
    // no longer in use.
    {
        AbilityHistory history;
        history.confirm(arrow, t0, t0 + 1s, &timing, 0, 1.0, 0.0, false);
        history.end(arrow, t0 + 300ms);
        history.advance(t0 + 600ms);
        assert(std::isinf(history.seconds_since_projectile_fire(t0 + 600ms)));
        assert(history.using_ability(t0 + 400ms) == 0);
        assert(history.last_ability() == arrow);
    }

    // Ending one use leaves another's launch alone: a Dash confirmed over an
    // arrow still in flight ends, and the arrow's launch still counts.
    {
        AbilityHistory history;
        history.confirm(arrow, t0, t0 + 1s, &timing, 0, 1.0, 0.0, false);
        history.confirm(dash, t0 + 100ms, t0 + 900ms, nullptr, 0, 1.0, 0.0, false);
        assert(history.using_ability(t0 + 200ms) == dash);
        history.end(dash, t0 + 300ms);
        history.advance(t0 + 600ms);
        assert(std::abs(history.seconds_since_projectile_fire(t0 + 600ms) - 0.1) < 1e-9);
        assert(history.last_ability() == dash);
    }

    // A held use stays in use past its gate until it ends.
    {
        AbilityHistory history;
        history.confirm(dash, t0, t0 + 1s, nullptr, 0, 1.0, 0.0, true);
        assert(history.using_ability(t0 + 5s) == dash);
        history.end(dash, t0 + 6s);
        assert(history.using_ability(t0 + 6s) == 0);
    }

    // The caster dies: nothing is in use and nothing still to come launches.
    {
        AbilityHistory history;
        history.confirm(arrow, t0, t0 + 1s, &timing, 0, 1.0, 0.0, false);
        history.cancel();
        history.advance(t0 + 600ms);
        assert(std::isinf(history.seconds_since_projectile_fire(t0 + 600ms)));
        assert(history.using_ability(t0 + 100ms) == 0);
    }

    // A cast completed early (Divine Infusion, abilities/cast_progress.h):
    // the rest of the use moves sooner -- its time in use and its launch
    // still to come -- and never into the past.
    {
        AbilityHistory history;
        history.confirm(arrow, t0, t0 + 1s, &timing, 0, 1.0, 0.0, false);
        history.shift(arrow, -300ms, t0 + 100ms);
        assert(history.using_ability(t0 + 650ms) == arrow);
        assert(history.using_ability(t0 + 750ms) == 0);          // its gate came 300 ms sooner
        history.advance(t0 + 150ms);
        assert(std::isinf(history.seconds_since_projectile_fire(t0 + 150ms)));
        history.advance(t0 + 300ms);                             // the launch, 0.5 s -> 0.2 s
        assert(std::abs(history.seconds_since_projectile_fire(t0 + 300ms) - 0.1) < 1e-9);
        // Another ability's history is not this one's to move.
        AbilityHistory other;
        other.confirm(arrow, t0, t0 + 1s, &timing, 0, 1.0, 0.0, false);
        other.shift(dash, -300ms, t0 + 100ms);
        assert(other.using_ability(t0 + 750ms) == arrow);
        // Moved by more than is left, it lands on `now`, not before it.
        AbilityHistory past;
        past.confirm(arrow, t0, t0 + 1s, &timing, 0, 1.0, 0.0, false);
        past.shift(arrow, -5s, t0 + 100ms);
        past.advance(t0 + 100ms);
        assert(std::abs(past.seconds_since_projectile_fire(t0 + 100ms)) < 1e-9);
        assert(past.using_ability(t0 + 150ms) == 0);
    }

    // A reset forgets everything, the last ability and the last launch too.
    {
        AbilityHistory history;
        history.confirm(arrow, t0, t0 + 1s, &timing, 0, 1.0, 0.0, false);
        history.advance(t0 + 600ms);
        history.reset();
        assert(history.last_ability() == 0);
        assert(std::isinf(history.seconds_since_projectile_fire(t0 + 700ms)));
    }

    std::cout << "test_ability_history: ok\n";
    return 0;
}
