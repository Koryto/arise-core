// Unit tests for aoc::abilities::NpcChaseGoalResolver.
#ifdef NDEBUG
#undef NDEBUG
#endif

#include "abilities/npc_chase_goal_resolver.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <memory>

int main() {
    using namespace aoc::abilities;
    using namespace aoc::world;

    // Build a GoblinSeer-shaped plan: chase arrival 1600 cm, EnergyBolt (2400 cm, silenced),
    // Flee (400 cm, non-damaging), and Bludgeon (240 cm, melee usable).
    NpcCombatPlan plan;
    NpcPlannedRotation planned;

    auto add_opt = [&](const char* name, double within, bool has_damage) {
        NpcPlanOption opt;
        opt.ability = name;
        opt.within_cm = within;
        plan.options.push_back(opt);

        NpcSwing swing;
        swing.ability = name;
        if (has_damage) swing.landings.emplace_back();
        planned.swings.push_back(std::move(swing));
    };

    add_opt("GoblinShaman_Flee", 400.0, false);
    add_opt("GoblinSeer_EnergyBolt", 2400.0, true);
    add_opt("GoblinShaman_Bludgeon", 240.0, true);

    // 1. Not silenced -> no narrowing (stays at 1600 cm).
    {
        const auto narrowed = NpcChaseGoalResolver::narrowed_arrival_edge_cm(
            plan, planned, 1600.0, [](const NpcPlanOption&) { return false; });
        assert(!narrowed.has_value());
    }

    // 2. Silenced (EnergyBolt disabled, Bludgeon usable) -> narrows to 240 * 0.8 = 192 cm,
    //    ignoring non-damaging Flee (400 cm).
    {
        const auto narrowed = NpcChaseGoalResolver::narrowed_arrival_edge_cm(
            plan, planned, 1600.0,
            [](const NpcPlanOption& opt) { return opt.ability == "GoblinSeer_EnergyBolt"; });
        assert(narrowed.has_value());
        assert(std::abs(*narrowed - 192.0) < 1e-6);
    }

    // 3. Melee mob (chase arrival 160 cm) -> never narrowed.
    {
        const auto narrowed = NpcChaseGoalResolver::narrowed_arrival_edge_cm(
            plan, planned, 160.0,
            [](const NpcPlanOption& opt) { return opt.ability == "GoblinSeer_EnergyBolt"; });
        assert(!narrowed.has_value());
    }

    // 4. All options disabled -> no usable melee option, returns nullopt.
    {
        const auto narrowed = NpcChaseGoalResolver::narrowed_arrival_edge_cm(
            plan, planned, 1600.0, [](const NpcPlanOption&) { return true; });
        assert(!narrowed.has_value());
    }

    std::puts("test_npc_chase_goal_resolver: ok");
    return 0;
}
