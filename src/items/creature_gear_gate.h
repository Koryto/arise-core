#pragma once
// Which creatures roll the generic gear and recipe sub-tables under BaseLoot_*
// (BaseLoot_{Melee,Ranged,Caster}_<BIOME>_{Gear,Recipe}; docs/mob-drops.md
// "Beasts drop no gear").
//
// A project rule, not retail data (Legatum, 2026-10-13: "in the retail version
// only humanoids dropped. Skeletons, Minos, Humans, Goblins ... some cases for
// bosses"). The client's CacheDB gives every beast the same BaseLoot_* root as
// a humanoid, and the Lance Feb 7 captures hold a Verran Bat and a Slate Wolf
// dropping gear, so retail at that build did roll it for beasts. This gate is
// the team's call on top of the data: a beast, bird, saurian, vermin, plant or
// ooze skips the generic BaseLoot_*_Gear and BaseLoot_*_Recipe sub-tables while
// keeping its own tables (bones, hides, venom glands, glint) AND keeping
// BaseLoot_*_Reagent so all five Biome Essences and biome Emblems still roll
// (#1755). A humanoid, undead, arcana, ancient, bandit, cultist or goblin rolls
// every BaseLoot_* branch as the data says; so does any boss or named rare spawn.
#include "items/creature_loot.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::items {

/// Whether `table_name` is a generic gear or recipe sub-table under `BaseLoot_*`
/// (`BaseLoot_*_Gear` or `BaseLoot_*_Recipe`). Returns false for the `BaseLoot_*`
/// roots, biome dispatchers, and `BaseLoot_*_Reagent` branches (Biome Essences
/// and Emblems) so beasts keep rolling biome reagents (#1755).
bool is_generic_gear_branch(std::string_view table_name);

/// The families that roll the generic gear and recipe branches: their gameplay
/// tags and every child tag ("character.humanoid.minotaur.battlePriest" is a
/// humanoid, "character.arcana.*" covers constructs, golems, elementals and
/// hoarders, #1949).
inline constexpr std::array<std::string_view, 10> kGearDroppingFamilies = {
    "character.humanoid", "character.undead", "character.arcana", "character.ancient",
    "affiliation.bandit", "affiliation.cultist", "affiliation.flamecultist",
    "affiliation.goblinTribe", "affiliation.pirate", "affiliation.void"};

/// Whether a creature rolls the generic gear and recipe branches: a boss
/// placement, a named rare spawn or boss Blueprint (its class name says
/// RareSpawn or Boss), or one tagged into a gear-dropping family.
bool drops_generic_gear(const std::vector<std::string>& tags, std::string_view class_name, bool boss);

/// Sub-table skip predicate for `roll_creature_loot` / `LootRoller`: when
/// `drops` is false, skips `BaseLoot_*_Gear` and `BaseLoot_*_Recipe` while
/// allowing `BaseLoot_*_Reagent` (Biome Essences and Emblems) to roll; when
/// `drops` is true, returns an empty predicate so every retail branch rolls.
LootRoller::TableSkip generic_gear_skip(bool drops);

}  // namespace aoc::items
