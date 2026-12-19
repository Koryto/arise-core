#include "features/combat/data/pet_effect_stats.h"
#include "world/pet_automation.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <utility>

namespace aoc::combat {

std::optional<stats::StatSheet> pet_effect_stats(const stats::StatDesignData& design,
                                               PetEffectStatsInput input) {
    // CL439850 Pet_Summoner_Parent.StatsComponent: unversioned indices 7/8
    // loaded from design/pet-rules.json (`base_stat_list` + `families[kind].stat_list`).
    // Native generator protocol-ref applies these slots in order.
    // docs/cleric-fixes.md, "Effects and pets".
    const auto& rules = world::pet_automation_detail::pet_rules();
    const auto fam_it = rules.stat_lists.find(std::string(input.kind));
    if (fam_it == rules.stat_lists.end() || rules.base_stat_list.empty()) return std::nullopt;
    const std::string& base = rules.base_stat_list;
    const std::string& family = fam_it->second;
    if (!input.owner.stat || !design.list_named(base) || !design.list_named(family))
        return std::nullopt;

    stats::StatSheetInput sheet;
    sheet.level = input.level;
    // The two proven pet overrides; do not append Player_Base or a class.
    // Definition bases still resolve through the existing StatSheet reader.
    sheet.lists = {base, family};
    sheet.effects = std::move(input.effects);
    sheet.standing_effects = std::move(input.standing_effects);
    sheet.in_combat = input.in_combat;
    sheet.creature_owner = std::move(input.owner);
    return stats::StatSheet(design, std::move(sheet));
}

bool refresh_pet_pool_maxima(world::PetPools& pools, float max_health, float max_mana) {
    if (!std::isfinite(max_health) || !(max_health > 0) || !std::isfinite(max_mana) || max_mana < 0)
        return false;
    const bool changed = pools.max_health != max_health || pools.max_mana != max_mana;
    const bool initialize = !(pools.max_health > 0);
    pools.health = initialize ? max_health : std::min(pools.health, max_health);
    pools.mana = initialize ? max_mana : std::min(pools.mana, max_mana);
    pools.max_health = max_health;
    pools.max_mana = max_mana;
    // A smaller gear-derived maximum is not a blow against the pet's regeneration clock.
    if (pools.health_seen >= 0) pools.health_seen = std::min(pools.health_seen, pools.health);
    return changed;
}

}  // namespace aoc::combat
