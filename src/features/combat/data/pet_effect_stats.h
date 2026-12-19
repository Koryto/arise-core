#pragma once

#include "stats/stat_sheet.h"
#include "world/pet_vessel.h"

#include <optional>
#include <string>
#include <vector>

namespace aoc::combat {

// A context for effects whose protected Owner is a summoned pet.
// This does not own the pet's health/mana pools. The caller refreshes their
// maxima from the same family sheet, rebuilt from the current owner revision.
struct PetEffectStatsInput {
    std::string kind;
    uint32_t level = 1;
    stats::StatSheetActorInput owner;
    std::vector<std::pair<uint64_t, float>> effects;
    std::vector<uint64_t> standing_effects;
    bool in_combat = false;
};

// Shipped Pet_Summoner_Parent slots 1/2, with Hunter/Mystic slot 2 overrides.
// Unknown families or missing owner/data fail instead of borrowing a player
// class list or treating the Cleric donor as the pet's creature owner.
std::optional<stats::StatSheet> pet_effect_stats(const stats::StatDesignData& design,
                                               PetEffectStatsInput input);

// Fill a new pet, then preserve current amounts and clamp when a maximum shrinks, as VitalPool does.
bool refresh_pet_pool_maxima(world::PetPools& pools, float max_health, float max_mana);

}  // namespace aoc::combat
