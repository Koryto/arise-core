// Which swing a creature throws next, and how a throw is counted
// (abilities/npc_swing_cycle.h), through the same three functions the combat
// tick calls -- with a rotation built by hand, so that what is pinned is the
// rule and not the design data's numbers (`test_npc_attack_catalog` drives the
// real Cyclops through the same functions).
//
// The rule is the StateTree's: a timer's own ability ahead of the plain cycle,
// once its cooldown has cleared on the fight's clock; a fresh fight waits the
// threshold out before a first use rather than opening with one; one timer arms
// the cooldown of its whole group; and a timer's turn never costs the plain
// cycle an entry (docs/open-defects.md, "A creature's special ability came
// round every fourth swing instead of on its StateTree timer").
#undef NDEBUG
#include "abilities/npc_swing_cycle.h"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <string>

using aoc::abilities::count_throw;
using aoc::abilities::next_swing;
using aoc::abilities::NextSwing;
using aoc::abilities::NpcRotation;
using aoc::abilities::NpcSwing;
using aoc::abilities::swing_in_flight;
using aoc::world::NpcAggro;
using aoc::world::NpcFight;
using Clock = std::chrono::steady_clock;

namespace {

NpcSwing swing_named(const std::string& name) {
    NpcSwing swing;
    swing.ability = name;
    swing.reach_cm = 200;
    return swing;
}

NpcRotation::NpcTimerRotation timer_of(const std::string& id, double seconds, std::vector<std::string> names) {
    NpcRotation::NpcTimerRotation built;
    built.task_identifier = id;
    built.threshold_seconds = seconds;
    for (const auto& name : names) built.swings.push_back(swing_named(name));
    return built;
}

// A goblin's two plain swings, and a Cyclops-shaped pair of timers: "T1" arms
// one special ability at 10 s, "T2" two at 25 s.
NpcRotation rotation() {
    NpcRotation out;
    out.swings = {swing_named("Right"), swing_named("Left")};
    out.timers = {timer_of("T1", 10.0, {"Stomp"}), timer_of("T2", 25.0, {"Quake", "Roar"})};
    return out;
}

Clock::time_point after(Clock::time_point start, double seconds) {
    return start + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds));
}

// One throw the way the tick makes it: pick, and count what began.
std::string throw_at(NpcFight& fight, const NpcRotation& rotation, Clock::time_point now) {
    const auto next = next_swing(fight, rotation, now);
    assert(next.throwable && next.swing);
    const std::string name = next.swing->ability;
    count_throw(fight, next, now);
    assert(swing_in_flight(fight, rotation).ability == name);   // read back the way a running use is
    return name;
}

}  // namespace

int main() {
    const auto start = Clock::now();
    const auto plain = rotation();

    {
        // A fresh fight does not open with its special. A timer's clock is
        // unset until first asked, and unset means now -- `TaskStartTime`
        // defaults to the tree's own zero -- so the first asks find every
        // cooldown just begun and the plain cycle is thrown; deleting that
        // reading made a fresh goblin throw its special at once
        // (a43b9733).
        NpcFight fight;
        const auto first = next_swing(fight, plain, start);
        assert(first.throwable && !first.timer && first.swing->ability == "Right");
        assert(fight.timer_since.at("T1") == start && fight.timer_since.at("T2") == start);
        // Asking again is not throwing: nothing is counted, the same swing is next.
        assert(next_swing(fight, plain, start).swing == first.swing);
        assert(fight.plain_swings == 0 && fight.current_timer.empty());
        // The clocks are the first ask's, not the latest's.
        assert(!next_swing(fight, plain, after(start, 9.9)).timer);
        assert(fight.timer_since.at("T1") == start);
        // Ready at the threshold itself, not before it.
        const auto ready = next_swing(fight, plain, after(start, 10.0));
        assert(ready.timer && ready.timer->task_identifier == "T1" && ready.swing->ability == "Stomp");
        assert(ready.throwable);
    }

    {
        // The plain cycle alternates, and a timer's turn is not one of its
        // entries: Right, Left, then the special when it is ready, then
        // Right again -- not Left, as if the special had been a third.
        NpcFight fight;
        auto now = start;
        assert(throw_at(fight, plain, now) == "Right");
        now = after(now, 1.0);
        assert(throw_at(fight, plain, now) == "Left");
        now = after(start, 10.5);
        assert(fight.plain_swings == 2);
        assert(throw_at(fight, plain, now) == "Stomp");
        assert(fight.plain_swings == 2 && fight.timer_uses.at("T1") == 1 && fight.current_timer == "T1");
        assert(fight.timer_since.at("T1") == now);   // one throw arms the group's cooldown afresh
        now = after(now, 1.0);
        assert(throw_at(fight, plain, now) == "Right");
        assert(fight.plain_swings == 3 && fight.current_timer.empty());
        assert(throw_at(fight, plain, after(now, 1.0)) == "Left");
        // Its own cooldown starts again from the throw, not from the fight:
        // ten seconds after the special it is ready once more, not before.
        assert(!next_swing(fight, plain, after(start, 20.4)).timer);
        assert(next_swing(fight, plain, after(start, 20.5)).timer);
    }

    {
        // Two timers ready together: the first in the rotation's own order
        // wins -- the tree tries its special states in order
        // (`TrySelectChildrenInOrder`) -- and the other is still ready for the
        // next throw. A group's abilities cycle on that group's own count.
        NpcFight fight;
        assert(!next_swing(fight, plain, start).timer);   // both clocks start
        auto now = after(start, 30.0);                    // and are both past their thresholds
        assert(throw_at(fight, plain, now) == "Stomp");   // T1 first
        assert(throw_at(fight, plain, now) == "Quake");   // then T2, not T1 again: its clock was reset
        assert(fight.timer_uses.at("T1") == 1 && fight.timer_uses.at("T2") == 1);
        assert(throw_at(fight, plain, now) == "Right");   // both cooling: the plain cycle
        now = after(now, 26.0);                           // both ready again
        assert(throw_at(fight, plain, now) == "Stomp");
        assert(throw_at(fight, plain, now) == "Roar");    // T2's second ability
        assert(throw_at(fight, plain, now) == "Left");
        now = after(now, 26.0);
        assert(throw_at(fight, plain, now) == "Stomp");
        assert(throw_at(fight, plain, now) == "Quake");   // and its third is its first again
        assert(fight.plain_swings == 2);
    }

    {
        // A class whose every ability is under a timer -- 77 of the 232 the
        // reading finds one in: nothing to throw while they cool, and the
        // first timer's own first swing stands in for its reach, so the
        // creature still closes on its target meanwhile.
        NpcRotation timers_only;
        timers_only.timers = {timer_of("T1", 5.0, {"Charge", "Slam"})};
        NpcFight fight;
        const auto cooling = next_swing(fight, timers_only, start);
        assert(!cooling.throwable && !cooling.timer && cooling.swing && cooling.swing->ability == "Charge");
        assert(cooling.swing->reach_cm == 200);
        assert(!next_swing(fight, timers_only, after(start, 4.9)).throwable);
        assert(throw_at(fight, timers_only, after(start, 5.0)) == "Charge");
        assert(fight.plain_swings == 0);
        // Cooling again after the throw, and then the group's next ability.
        assert(!next_swing(fight, timers_only, after(start, 9.9)).throwable);
        assert(throw_at(fight, timers_only, after(start, 10.0)) == "Slam");
        assert(throw_at(fight, timers_only, after(start, 15.0)) == "Charge");
        assert(fight.timer_uses.at("T1") == 3);
    }

    {
        // A rotation with only plain swings has no timer to ask, and the read
        // back of a running use is the one before the count.
        NpcRotation goblin;
        goblin.swings = {swing_named("Right"), swing_named("Left")};
        NpcFight fight;
        for (int round = 0; round < 5; ++round)
            assert(throw_at(fight, goblin, after(start, round)) == (round % 2 ? "Left" : "Right"));
        assert(swing_in_flight(fight, goblin).ability == "Right");   // the fifth
    }

    {
        // Forgotten with the rest of the fight: the next one begins with every
        // clock unset and every count at zero, the way a fresh combat's own
        // StateTree would.
        NpcAggro aggro;
        constexpr uint64_t kCyclops = 0x5000;
        auto& fight = aggro.fight(kCyclops);
        assert(throw_at(fight, plain, start) == "Right");
        assert(throw_at(fight, plain, after(start, 11.0)) == "Stomp");
        assert(!fight.timer_since.empty() && fight.plain_swings == 1 && fight.current_timer == "T1");
        aggro.forget(kCyclops);
        auto& again = aggro.fight(kCyclops);
        assert(again.timer_since.empty() && again.timer_uses.empty() && again.plain_swings == 0 &&
               again.current_timer.empty());
        assert(throw_at(again, plain, after(start, 12.0)) == "Right");   // and not its special at once
    }

    std::printf("npc swing cycle: a fresh fight opens with its plain swing, a timer's turn is thrown "
                "ahead of it once its clock has run and costs the plain cycle nothing, one throw "
                "arms a group's cooldown, and a class of timers alone stands until one is ready\n");
    return 0;
}
