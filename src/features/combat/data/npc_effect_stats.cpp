#include "features/combat/data/native_damage_context.h"
#include "world/npc_stats.h"

#include <utility>

namespace aoc::combat {

std::optional<stats::StatSheet> npc_effect_stats(const stats::StatDesignData& design,
        const world::NpcStatCatalog& catalog, const world::NpcCombatant& npc,
        std::chrono::steady_clock::time_point now) {
    const auto* distribution = catalog.find(npc.archetype);
    if (!distribution && !npc.monster_definition) return std::nullopt;
    stats::StatSheetInput input;
    input.level = npc.level;
    input.elite_rank = npc.elite_rank;
    input.lists = world::NpcStatCatalog::chain(world::stat_scaling_for(npc.monster_definition));
    input.stat_distribution = npc.monster_definition ? npc.monster_definition->weights : distribution->weights;
    // NpcCombatWorld.effect_stats already sums these held entries. Feeding
    // that map as well would apply every modifier twice, and would also
    // mistake native multiplying/complement modifiers for additive totals.
    for (const auto& effect : npc.status.effects) {
        if (effect.removed || (effect.expires.time_since_epoch().count() && effect.expires <= now)) continue;
        input.standing_effects.push_back(effect.record);
        for (const auto& [name, amount] : effect.moved)
            if (const auto* definition = design.definition_named(name))
                input.effects.emplace_back(definition->id, amount);
    }
    return stats::StatSheet(design, std::move(input));
}

}  // namespace aoc::combat
