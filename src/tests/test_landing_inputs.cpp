// A fast combo chain logs what each hit's number was made of, not only the
// last one's (combat-20260929-001535.jsonl: 489 of 815 hits had no `inputs`).
//
// `DamageMath::last_scaled` is one thread_local. Four presses queue four
// landings before the first lands, so by the time the first is logged the
// global holds the fourth's inputs and `result == dmg` fails for the other
// three. The landing now carries its own inputs from the moment it is priced
// (`ImpactLanding::inputs`, `ImpactReads::inputs_of`).
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "abilities/damage_math.h"
#include "abilities/impact_landing.h"

#include <cassert>
#include <iostream>
#include <vector>

using namespace aoc::abilities;

int main() {
    const DamageCatalog damage;
    const AbilityCatalog abilities;
    const aoc::world::NpcStatCatalog npc_stats;
    const DamageMath math(damage, abilities, npc_stats);

    aoc::world::CharacterSnapshot state;
    state.identity.level = 10;
    state.sheet_stats.push_back({aoc::world::kPhysicalPowerStat, 120.0f});

    // Four combo steps, each with its own coefficient, priced the way the
    // server prices a press: through `scaled_damage`, then read back at once.
    const double coefficients[] = {0.5, 0.75, 1.0, 2.5};
    std::vector<ImpactLanding> queued;
    for (const double base : coefficients) {
        ImpactReads reads;
        reads.excludes_enemy = [](int) { return false; };
        reads.damage = [&](int, int) { return math.scaled_damage(nullptr, state, base, nullptr); };
        reads.inputs_of = [](int32_t dealt) { return DamageMath::inputs_just_priced(dealt); };
        reads.lands_bare = [](int, int) { return false; };
        for (const auto& landing : impact_landings(1, 0, {}, reads)) queued.push_back(landing);
    }
    assert(queued.size() == 4);

    // All four are still in flight: the global now describes only the last.
    assert(DamageMath::inputs_just_priced(queued[3].damage));
    assert(DamageMath::inputs_just_priced(queued[0].damage) == std::nullopt);

    // Each landing, on landing, still says what its own number was.
    for (size_t i = 0; i < queued.size(); ++i) {
        assert(queued[i].inputs.has_value());
        const auto& inputs = *queued[i].inputs;
        assert(inputs.result == queued[i].damage);
        assert(inputs.base == coefficients[i]);
        assert(inputs.power == 120.0);
    }
    assert(queued[0].damage == 60 && queued[3].damage == 300);

    // A number that is not what the pricing made (a held ability's rescaled
    // full charge) is not given the inputs of another.
    assert(DamageMath::inputs_just_priced(0) == std::nullopt);

    std::cout << "test_landing_inputs: ok\n";
    return 0;
}
