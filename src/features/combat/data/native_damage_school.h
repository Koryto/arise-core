#pragma once

#include "abilities/npc_damage.h"

#include <optional>
#include <string>
#include <vector>

namespace aoc::combat {

struct NativeDamageSchool {
    abilities::NpcHitSchool school;
    std::string aspect;
};

// Reviewed bShouldUseItemTags weapon rows resolve damage aspect and source
// scaling independently, item GameplayTags before hit EventTags. Unknown
// item state is refused; an explicitly empty slot falls back to the hit.
// This is DamageMod's school, not the hit-only Miss/Block eligibility tags.
std::optional<NativeDamageSchool> item_damage_school(
    const std::vector<std::string>& hit_tags,
    const std::optional<std::vector<std::string>>& item_tags,
    double physical_power, double magical_power);

}  // namespace aoc::combat
