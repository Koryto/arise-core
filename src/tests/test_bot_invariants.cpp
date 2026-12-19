// The rules every character must keep (net/bot_invariants.h): what
// `check_state` calls a break, and when `BotInvariants` says one -- on the
// second check running, once, and again when it clears.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "net/bot_invariants.h"

#include <algorithm>
#include <cassert>
#include <iostream>

namespace {
bool has(const std::vector<aoc::net::InvariantBreak>& found, const std::string& rule) {
    return std::any_of(found.begin(), found.end(), [&](const auto& one) { return one.rule == rule; });
}
aoc::net::WorldState sound() {
    aoc::net::WorldState state;
    state.name = "Ann";
    state.hp = {900, 1000};
    state.mana = {400, 400};
    state.stamina = {0, 100};
    state.cooldowns.push_back({"Mage_Fireball", 2.0, 0, 1});
    state.effects.push_back({"Burning", 2, 4.0, "Bea"});
    state.effects.push_back({"Aura", 1, std::nullopt, "Ann"});   // one that does not run out
    state.casting = aoc::net::WorldState::Casting{"Mage_Fireball", 7, 0.4};
    return state;
}
}  // namespace

int main() {
    using namespace aoc::net;

    assert(check_state(sound()).empty());

    {   // pools
        auto state = sound();
        state.hp.current = 1200;
        state.mana.current = -5;
        const auto found = check_state(state);
        assert(has(found, "hp_over_max") && has(found, "mana_negative") && found.size() == 2);
        state = sound();
        state.hp.current = 1000.3;   // rounding is not a break
        assert(check_state(state).empty());
    }
    {   // life and death
        auto state = sound();
        state.dead = true;
        assert(has(check_state(state), "dead_with_health"));
        state.hp.current = 0;
        assert(check_state(state).empty());
        state.dead = false;
        assert(has(check_state(state), "alive_without_health"));
        state.god = true;   // a god at zero is `!god`'s business
        assert(check_state(state).empty());
    }
    {   // effects, cooldowns, the use playing
        auto state = sound();
        state.effects[0].remaining_s = -0.5;   // the expiry tick has not run yet
        assert(check_state(state).empty());
        state.effects[0].remaining_s = -3.0;
        state.effects[1].stacks = 0;
        state.cooldowns[0].charges = 2;
        state.casting->elapsed_s = 90;
        state.resources["Momentum"] = -4;
        const auto found = check_state(state);
        assert(has(found, "effect_overdue:Burning") && has(found, "effect_no_stacks:Aura"));
        assert(has(found, "charges_out_of_range:Mage_Fireball") && has(found, "use_never_ends:Mage_Fireball"));
        assert(has(found, "resource_negative:Momentum") && found.size() == 5);
    }
    {   // said on the second check running, once, and when it clears
        BotInvariants watch;
        auto state = sound();
        state.hp.current = 1200;
        assert(watch.check("Ann", state).empty());                // first sighting
        const auto said = watch.check("Ann", state);
        assert(said.size() == 1 && said[0] == "[Invariant] Ann hp_over_max: 1200.0 of 1000.0");
        assert(watch.check("Ann", state).empty());                // not again
        assert(watch.summary() == "[Invariants] checks=3 breaks=1 open=1: Ann hp_over_max");
        const auto cleared = watch.check("Ann", sound());
        assert(cleared.size() == 1 && cleared[0] == "[Invariant] Ann hp_over_max cleared");
        assert(watch.breaks() == 1 && watch.checks() == 4);

        // Seen once and gone: never said.
        assert(watch.check("Ann", state).empty());
        assert(watch.check("Ann", sound()).empty());
        assert(watch.check("Ann", state).empty());
        assert(watch.breaks() == 1);

        // A character gone takes its open breaks with it.
        watch.check("Bea", state);
        watch.check("Bea", state);
        assert(watch.breaks() == 2);
        watch.forget("Bea");
        assert(watch.summary().find("open=0") != std::string::npos);
    }

    std::cout << "test_bot_invariants: all passed\n";
    return 0;
}