#pragma once

#include <optional>
#include <string>
#include <vector>

namespace aoc::abilities { class WeaponAttackCatalog; struct AbilityDefinition; }
namespace aoc::world { struct CharacterSnapshot; }

namespace aoc::combat {

// Native CheckForItemTag reads the current exact main-hand slot, without
// AbilityLoadout's empty-hand fallback. Unread differs from known-empty.
std::optional<std::vector<std::string>> current_item_gameplay_tags(
    const world::CharacterSnapshot& caster, const abilities::WeaponAttackCatalog& weapons);

bool reviewed_item_hit(const abilities::AbilityDefinition* ability);

}  // namespace aoc::combat
