// A bot's fight, one pass at a time (net/bot_fight.h, `fight_step`): when it
// walks, what it presses and in which order, what it skips, and every way a
// fight ends.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "net/bot_fight.h"

#include <cassert>
#include <cmath>
#include <iostream>

namespace {
using namespace aoc::net;
using Kind = BotFightAction::Kind;

BotSense sensing(double distance_cm, bool alive = true) {
    BotSense sense;
    BotSense::Target target;
    target.name = "gm-3";
    target.alive = alive;
    target.x = distance_cm;
    target.distance_cm = distance_cm;
    sense.target = target;
    return sense;
}
BotFight plan(double reach_cm = 0) {
    BotFight fight;
    fight.target = "nearest";
    fight.rotation = {"Mage_Fireball", "Mage_Frostbolt"};
    fight.reach_cm = reach_cm;
    return fight;
}
}  // namespace

int main() {
    {   // standing: presses the rotation in order, never two presses within the gap, and locks its target
        auto fight = plan();
        auto first = fight_step(fight, sensing(900), 0.2);
        assert(first.kind == Kind::Press && first.ability == "Mage_Fireball" && first.target == "gm-3");
        assert(fight.locked == "gm-3" && fight_target_word(fight) == "gm-3");
        assert(fight_step(fight, sensing(900), 0.2).kind == Kind::Wait);    // 0.2 s after the press
        auto second = fight_step(fight, sensing(900), 0.2);                 // 0.4 s after
        assert(second.kind == Kind::Press && second.ability == "Mage_Frostbolt");
        assert(fight.presses == 2);
    }
    {   // an ability on cooldown is passed over; the same one is not pressed twice within a second
        auto fight = plan();
        auto sense = sensing(900);
        sense.not_ready = {"mage_fireball"};                                // names compare without case
        assert(fight_step(fight, sense, 0.2).ability == "Mage_Frostbolt");
        assert(fight_step(fight, sense, 0.5).kind == Kind::Wait);           // Frostbolt 0.5 s ago, Fireball not ready
        assert(fight_step(fight, sense, 0.6).ability == "Mage_Frostbolt");  // 1.1 s after its last press
    }
    {   // a use still playing: nothing is pressed
        auto fight = plan();
        auto sense = sensing(900);
        sense.casting = true;
        assert(fight_step(fight, sense, 0.2).kind == Kind::Wait && fight.presses == 0);
    }
    {   // out of reach: walks at its speed, stops a little inside the reach, then presses
        auto fight = plan(300);
        auto walk = fight_step(fight, sensing(1000), 0.2);
        assert(walk.kind == Kind::Walk && walk.x == 1000 && std::abs(walk.step_cm - 120.0) < 1e-9);   // 600 cm/s * 0.2 s
        auto last = fight_step(fight, sensing(310), 0.2);
        assert(last.kind == Kind::Walk && std::abs(last.step_cm - 70.0) < 1e-9);                       // to 240 cm, not past
        assert(fight_step(fight, sensing(240), 0.2).kind == Kind::Press);
    }
    {   // the ways it ends
        auto fight = plan();
        assert(fight_step(fight, std::nullopt, 0.2).reason == "bot_gone");
        fight = plan();
        BotSense nothing;
        assert(fight_step(fight, nothing, 0.2).reason == "no_target");
        fight = plan();
        fight_step(fight, sensing(900), 0.2);
        assert(fight_step(fight, nothing, 0.2).reason == "target_gone");    // it had one, and it is gone
        assert(fight_step(fight, sensing(900, false), 0.2).reason == "target_dead");
        auto dead = sensing(900);
        dead.dead = true;
        assert(fight_step(fight, dead, 0.2).reason == "bot_dead");
        auto untouchable = sensing(900);
        untouchable.target->untouchable = true;
        assert(fight_step(fight, untouchable, 0.2).reason == "target_untouchable");
        fight = plan();
        fight.limit_s = 1.0;
        assert(fight_step(fight, sensing(900), 1.5).reason == "timeout");
    }
    {   // a heal entry is skipped above its threshold, pressed on self once below it, enemy abilities unaffected
        auto fight = plan();
        fight.rotation = {RotationAbility("Mage_Fireball"), RotationAbility("Cleric_Mend", 50.0)};
        auto sense = sensing(900);
        sense.self_hp_pct = 80;
        auto first = fight_step(fight, sense, 0.2);
        assert(first.ability == "Mage_Fireball");                             // full health: the heal is skipped
        sense.self_hp_pct = 40;
        auto second = fight_step(fight, sense, 0.6);
        assert(second.kind == Kind::Press && second.ability == "Cleric_Mend" && second.target == "self");
    }
    {   // basic attack fills in once the whole rotation is on cooldown
        auto fight = plan();
        fight.basic_attack = "Mage_Staff_Strike";
        auto sense = sensing(900);
        sense.not_ready = {"mage_fireball", "mage_frostbolt"};
        auto hit = fight_step(fight, sense, 0.2);
        assert(hit.kind == Kind::Press && hit.ability == "Mage_Staff_Strike" && hit.target == "gm-3");
        assert(fight_step(fight, sense, 0.6).kind == Kind::Wait);             // basic attack's own gap
        assert(fight_step(fight, sense, 0.6).ability == "Mage_Staff_Strike"); // 1.1 s after its last press
    }
    std::cout << "test_bot_fight: all passed\n";
    return 0;
}