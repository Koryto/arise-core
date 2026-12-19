#pragma once
// Item durability: which items have it, when one is broken, and the wear a
// player's death costs (docs/durability.md). Pure: no clock, no store, no
// wire -- the game server reads, stores (EquipmentService::set_equipped_
// durabilities) and replicates (302 ClientUpdateItemDurability) around it.
// The bodies are in durability.cpp (library aoc_items).
//
// What retail does, and where it is seen (docs/durability.md has the tables):
//
//   * A gathering tool loses its interaction's own DurabilityLossFormula on
//     every completed harvest (six tree captures of one axe; World Gather's
//     pickaxe, axe, sickle and bow captures); the formula is evaluated by the
//     server, not here.
//   * Worn gear loses UniversalDurabilityLoss -- GetItemMaxDurability() times
//     0.10 (non-combatant), 0.01 (combatant, caravan, siege, guild or node
//     war) or 0.20 (corrupted), never below 1 -- at the player's death, and
//     only then (four death captures carry the 302; none in 89 combat
//     captures). Every worn item in EEquipSlot 1..21 that has durability,
//     nothing else. The death 302s name slots 5, 6, 15, 19 and 20 only, and
//     the tank's death leaves its tools (26-38), crowbar and lure untouched;
//     the rest of 1..21 is INFERRED from the web's "all equipped items take
//     a durability hit".
//   * The loss is taken in whole points: a Volcrist of MaxDurability 53 at
//     20% (10.6) went 53 -> 43 -> 33.
//   * A broken item (durability 0) stays where it is worn: the two repair
//     captures address broken pants and shoes in equipment slots 5 and 6.
#include "items/inventory.h"
#include "items/item_definition_catalog.h"

#include <chrono>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace aoc::items {

/// The item's MaxDurability at its own quality (the stat ItemCreationRules
/// creates a durable item full at). Nothing for an item whose definition
/// carries no MaxDurability -- ItemCreationRules::non_durable creates those
/// at durability 0 with nothing to wear or repair -- for an unknown item and
/// for one with no creation state.
std::optional<float> max_durability(const ItemDefinitionCatalog& definitions, const ItemInstance& item);

/// The durability an item is made with at `quality` -- full for a durable
/// item, 0 for one with no MaxDurability, as `ItemCreationRules::create`
/// makes it -- and 0 for an unknown item or one that cannot be made. What a
/// reward preview shows for the item it would hand over: the item handed over
/// is made by the same rules.
float created_durability(const ItemDefinitionCatalog& definitions, uint64_t item_id, uint32_t quality);

/// A durable item worn down to nothing. A non-durable item sits at 0 from
/// its creation and is never broken.
bool is_broken(const ItemDefinitionCatalog& definitions, const ItemInstance& item);

/// The equip slots a death wears: EEquipSlot 1 (Helmet) to 21 (ToolBelt) --
/// the armour, the jewellery, the four weapon slots and the artisan
/// clothing. Retail's death 302s name slots 5, 6 (Legs, Feet), 15
/// (Primary), 19 and 20 (Shirt, Undergarment); the rest of 1..21 is
/// INFERRED from "all equipped items take a durability hit". The bags
/// (23-25), the gathering tools (26-38), the crate (53) and the cosmetics
/// and lure (70-81) are in none of them: the tank's death 302 names only its
/// shirt and pants while it wore every tool (captures.zip
/// unstuck_death_dying, pkts 2067 and 2083).
bool death_wears_slot(EquipSlot slot);

/// The rate a death wears by when the design's UniversalDurabilityLoss cannot
/// be evaluated (net/durability_service.cpp settle_death_wear_unguarded): the
/// non-combatant's 10%, `nonCombatantDurabilityLoss = 0.1` in the equation
/// (design/stat-equations.json:1443). Nobody here is flagged combatant,
/// corrupted or in an event (docs/durability.md "A death"), so the equation's
/// other rates (0.01 combatant and events, 0.20 corrupted) are not carried
/// anywhere else; the equation itself has them.
inline constexpr double kDeathWearFallbackRate = 0.1;

/// UniversalDurabilityLoss: `max_durability * rate`, never below 1.0.
double universal_durability_loss(double max_durability, double rate);

/// What a death takes off, in the whole points retail takes: the
/// formula's value rounded down (10.6 took 10; 1.1 takes 1). Nothing for a
/// value that is not a finite positive number.
float whole_points(double loss);

/// Whether a death still owes its wear (net/durability_service.cpp settle_death_wear):
/// the character is dead and the death at `died_at` is not the one already
/// settled (`settled_for`, ClientState::death_wear_for). Every keepalive asks
/// while the character lies dead, and revive_player once more; only the
/// first ask of each death wears.
bool death_wear_due(bool dead, std::chrono::steady_clock::time_point died_at,
                    const std::optional<std::chrono::steady_clock::time_point>& settled_for);

/// One item's durability before and after a change: a death's wear, a repair,
/// a GM's set. Worn items address `slot` (the 302's equip slot); backpack items
/// set `in_backpack` and address `backpack_slot` (the 302's backpack slot, #1425).
struct DurabilityChange {
    EquipSlot slot = EquipSlot::Helmet;
    std::string id;
    float before = 0.0f, after = 0.0f;
    bool in_backpack = false;
    uint32_t backpack_slot = 0;
    bool operator==(const DurabilityChange&) const = default;
};

/// The wear a death puts on `inventory`'s worn items: every item in a slot
/// `death_wears_slot` names that is durable and not already broken, less
/// `loss(item, its max)` in whole points, never below 0. `loss` is the
/// design's UniversalDurabilityLoss for that item (the server evaluates it
/// through the character's sheet); a loss under one whole point wears
/// nothing. In slot order.
std::vector<DurabilityChange> plan_death_wear(
        const ItemDefinitionCatalog& definitions, const InventorySnapshot& inventory,
        const std::function<double(const ItemInstance& item, float max_durability)>& loss);

/// A repair of the worn or backpack items `ids` names, each back to its own
/// MaxDurability (the repair captures: pants and shoes to 11.0, their max;
/// backpack repair #1425). An id not in equipment or backpack, an item with no
/// durability and one already at its max are left out and named in `skipped`
/// with the reason. In the order `ids` gives.
std::vector<DurabilityChange> plan_repair(const ItemDefinitionCatalog& definitions,
                                          const InventorySnapshot& inventory,
                                          const std::vector<std::string>& ids,
                                          std::vector<std::string>* skipped = nullptr);

}  // namespace aoc::items
