// A press while another cast is still playing.
//
// Retail never answers it: there is no reason-bearing RPC (the only
// server-to-client end is `ClientEndAbility(int32)`, client type layout),
// and `CastInProgress` is a client-local `EAbilityFailureType` out of
// `CanUseAbility` (protocol-ref). `HandleServerQueuedAbility` (protocol-ref)
// leaves the press queued and the component tick re-runs it. Develop mirrors
// that: the animation gate queues the first press behind the running cast,
// parks any further press (abilities/parked_trigger.h), and neither touches
// the running cast's clock.
//
// This pins the sequence the handler in game_server.cpp drives through those
// two types (it does not run a GameServer):
//   running cast -> 2nd press queues behind it -> 3rd press is parked, not
//   ended, not paid -> the parked press runs once the queue has started.
// Fixture: constructed by hand from the gate's own types (no capture).
#include "abilities/animation_gate.h"
#include "abilities/parked_trigger.h"
#include "protocol/emit/ability_trigger_codec.h"

#undef NDEBUG
#include <cassert>
#include <iostream>

using namespace aoc::abilities;
using namespace aoc::protocol::emit;
using namespace std::chrono_literals;

namespace {
AbilityTrigger press(uint64_t ability_id, int32_t instance) {
    AbilityTrigger out;
    out.ability_id = ability_id;
    out.client_instance_id = instance;
    return out;
}

// What the handler does with one press: ask the gate; a yes begins the
// animation (the only thing that moves the clock), a no parks the press.
struct Handler {
    AnimationState clock;
    ParkedTrigger parked;
    int paid = 0;

    // Returns true when the press ran (was paid and began).
    bool press_it(const AbilityTrigger& trigger, AnimationClock::time_point now, AnimationClock::duration plays) {
        parked.clear();   // use_ability empties the slot on every new trigger
        const auto verdict = admit(clock, now);
        if (!verdict.accepted) {
            parked.park(trigger);
            return false;
        }
        ++paid;
        clock = {verdict.start, verdict.start + plays};
        return true;
    }
};
}  // namespace

int main() {
    const auto t0 = AnimationClock::time_point{} + 1h;
    const uint64_t bless = 0x5429e5844709abcdULL;   // any record id

    // 1. A 2.0 s cast is under way (started 0.5 s ago).
    Handler h;
    assert(h.press_it(press(bless, 100), t0 - 500ms, 2000ms));
    const AnimationState running = h.clock;
    assert(running.started == t0 - 500ms && running.free_at == t0 + 1500ms);

    // 2. The same ability pressed again mid-cast: admitted, queued behind the
    //    cast, not restarted. The running cast's `started` is the clock of the
    //    first use; the new use's clock begins when the first one ends.
    assert(admit(running, t0).accepted && admit(running, t0).queued && admit(running, t0).start == running.free_at);
    // Asking is not doing: the gate is const, the clock does not move.
    assert(h.clock.started == running.started && h.clock.free_at == running.free_at);
    assert(h.press_it(press(bless, 101), t0, 2000ms));
    assert(h.clock.started == running.free_at);              // queued, begins when the first ends
    assert(h.clock.free_at == running.free_at + 2000ms);
    assert(h.paid == 2 && !h.parked.parked());

    // 3. A third press while the second still waits its turn: refused by the
    //    gate. Develop parks it (one slot) -- unpaid, unended, clock untouched.
    const AnimationState before = h.clock;
    assert(!h.press_it(press(bless, 102), t0 + 100ms, 2000ms));
    assert(h.paid == 2);   // a parked press is unpaid
    assert(h.parked.parked() && h.parked.instance() == 102);
    assert(h.clock.started == before.started && h.clock.free_at == before.free_at);

    // 4. While the queued use has not started the parked press stays parked.
    assert(!h.parked.take_if_admitted(h.clock, t0 + 1000ms));
    assert(h.parked.parked() && h.parked.instance() == 102);

    // 5. Once the queued use has begun (its start has passed) the combat tick
    //    takes the parked press and runs it through the remaining gates.
    const auto taken = h.parked.take_if_admitted(h.clock, h.clock.started + 1ms);
    assert(taken && taken->client_instance_id == 102 && taken->ability_id == bless);
    assert(!h.parked.parked());

    // 6. A fourth press displaces a still-parked third: only one slot, as in
    //    retail's single queued-trigger field; the caller ends the displaced
    //    instance (`use_ability`), so two presses are never both owed.
    Handler g;
    g.clock = {t0 + 300ms, t0 + 1300ms};
    assert(!g.press_it(press(bless, 200), t0, 2000ms));
    assert(g.parked.instance() == 200);
    const auto displaced = g.parked.instance();
    assert(!g.press_it(press(bless, 201), t0 + 10ms, 2000ms));
    assert(displaced == 200 && g.parked.instance() == 201);

    std::cout << "test_press_during_cast: ok\n";
    return 0;
}
