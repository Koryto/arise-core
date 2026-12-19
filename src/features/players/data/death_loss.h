#pragma once
// What a player's death takes from the bags: docs/player-death-ashes.md, rules R3, R4 and R5, as a plan. A pure decision over a plain view of the character's items
// (an InventorySnapshot and what the rules need to know of each item), with the dice handed in: no clock, no I/O, no server. The plan names what is destroyed, what is
// put in the ash pile and what Glint leaves the bags and drops into the pile; applying it is the caller's.
//
// Three steps, in this order. Every rule is the owner's; the readings that are this emulator's own are marked "emulator policy".
//   1. Materials (R4): per (item, quality), T = what the backpack and the worn resource bags hold across every stack, split ones included. floor(T / 4) is destroyed and
//      floor(T / 4) goes to the pile; the rest is kept, so under 4 of an item loses nothing. A material is an item whose InventoryFilter is Material
//      (items/item_definition_catalog.h:21) and whose record name starts Resource_ and holds no "Certificate" (the owner, 2026-11-01: a commodity certificate is an item),
//      glint, quest items and cargo left out. For everyone, corrupted included.
//   2. Glint (R3): matches R4 by default -- `glint_destroy_percent` % (default 25, AOC_GLINT_DEATH_DESTROY_PERCENT) is destroyed (`floor(held * destroy_pct / 100)`
//      in Dull Glint T1 units), `glint_drop_percent` % (default 25, AOC_GLINT_DEATH_DROP_PERCENT, clamped to `100 - destroy_pct`) drops into the ash pile split into
//      Glint tier stacks from `glint_tiers` (highest tier first, respecting each tier's stack limit), and the rest (50 % by default) stays in the bags via
//      `world::plan_glint_payment` (with `glint_exact` as the no-change fallback when the bags lack room for change).
//      Glint is the item of a Glint tier (Certificate_T*_Glint, tag item.resource.cert: world/glint_fee.h:32, docs/crafting.md:4036-4037).
//   3. Corrupted (R5): a character with Corruption_Tier above 0 additionally drops RandIntRange(min, max) entries to the pile, min and max by tier, handed in as the
//      range the loaded stat design gives (pvp::corruption_rules::item_drop_range).
//      An entry is one whole stack, counted once (emulator policy: the owner's "items" read as inventory entries, not units), picked uniformly from the backpack, the
//      worn resource bags and the worn gear, as steps 1 and 2 left them. Never untradeable, quest or cargo items, never glint. If fewer entries qualify than the count,
//      all of them drop.
#include "features/pvp/data/corruption_rules.h"
#include "items/creature_loot.h"
#include "items/inventory.h"
#include "items/item_definition_catalog.h"
#include "world/glint_fee.h"

#include <cstdint>
#include <functional>
#include <random>
#include <vector>

namespace aoc::players {

/// Default percentage of held Glint destroyed on death (R3, AOC_GLINT_DEATH_DESTROY_PERCENT).
inline constexpr uint32_t kDefaultGlintDestroyPercent = 25;
/// Default percentage of held Glint dropped into the ash pile on death (R3, AOC_GLINT_DEATH_DROP_PERCENT).
inline constexpr uint32_t kDefaultGlintDropPercent = 25;

/// What the loss rules need to know of one item. Built by death_item_traits from the item catalog, or by hand in a test.
struct DeathItemTraits {
    bool material = false;     ///< InventoryFilter::Material (items/item_definition_catalog.h:21, :105-107) and a Resource_* record name with no "Certificate" in it.
    bool untradeable = false;  ///< FItemRecordBase.Tradeable is false (ItemDefinition::untradeable, design/untradeable-items.json).
    bool quest = false;        ///< A quest item (ItemDefinition::quest_item, design/quest-items.json).
    bool cargo = false;        ///< A crate (items::is_crate): carried on the back or carrying a CrateGuid, as the trade settle sees one.
    uint32_t max_stack = 0;    ///< ItemDefinition::max_stack_size (0 = no split limit known).
};

using DeathTraitsOf = std::function<DeathItemTraits(const items::ItemInstance&)>;

/// The traits of `item` by `definitions`. An item the catalog does not know has none (so it is no material, and nothing marks it as one never to drop).
DeathItemTraits death_item_traits(const items::ItemDefinitionCatalog& definitions, const items::ItemInstance& item);

/// Some of one stack: `item` is the instance as held, with `quantity` set to how many go. One stack can appear in `destroyed` and in `to_pile`, and twice in
/// `to_pile` (its pile share of step 1 and the rest of it as a corrupted drop); for each instance id the quantities of the whole plan add up to at most what it holds.
struct DeathStack {
    bool worn = false;  ///< On the body: worn gear goes to the pile whole, a stack of the bags is taken from by instance.
    items::ItemInstance item;
};

struct DeathLossPlan {
    std::vector<DeathStack> destroyed;                    ///< Step 1: the materials' 25 %.
    std::vector<DeathStack> to_pile;                      ///< Step 1: the materials' other 25 %, then step 3's entries.
    std::optional<world::GlintFeePayment> glint;          ///< Step 2: Glint leaving the bags (`glint_lost + glint_piled`, with change returning the kept share).
    std::optional<world::GlintFeePayment> glint_exact;    ///< Step 2 fallback when bags lack room for `glint->change`: takes whole items <= `glint_lost + glint_piled` with no change.
    std::vector<items::ItemInstance> glint_to_pile;       ///< Step 2: `glint_piled` split into tier stacks (highest tier first, within max_stack) for the pile; `id` is empty for the caller to mint.
    std::vector<items::ItemInstance> glint_exact_to_pile; ///< Step 2 fallback: `glint_exact_piled` split into tier stacks when `glint_exact` is used (never exceeds what `glint_exact` took).
    uint64_t glint_lost = 0;                              ///< Dull Glint destroyed: floor(held * destroy_pct / 100).
    uint64_t glint_piled = 0;                             ///< Dull Glint dropped into the ash pile: floor(held * drop_pct / 100).
    uint64_t glint_exact_lost = 0;                        ///< Destroyed Dull Glint under `glint_exact` fallback (`glint_exact_lost + glint_exact_piled == glint_exact->paid`).
    uint64_t glint_exact_piled = 0;                       ///< Piled Dull Glint under `glint_exact` fallback (`<= glint_piled`).
};

/// The plan for a death: `corrupted_drop` is the range of entries the dying character's Corruption_Tier drops (pvp::corruption_rules::item_drop_range; max 0 is a tier that
/// drops none), `glint_tiers` the Glint tier table (items::CreatureLootCatalog::glint_tiers), `traits` tells what each item is, `dice` draws the corrupted count and the
/// picks (std::mt19937_64's output is the same on every compiler; `dice() % n` is the pick, so a seed gives the same plan everywhere), `glint_destroy_percent` (clamped
/// to 0..100) is the percentage of held Glint destroyed, and `glint_drop_percent` (clamped to `0..(100 - destroy_pct)`) is the percentage dropped into the ash pile;
/// the remainder stays in the bags. A range with max 0 draws nothing.
/// Does not change `inventory`.
DeathLossPlan plan_death_loss(const items::InventorySnapshot& inventory, const pvp::corruption_rules::ItemDropRange& corrupted_drop,
                              const std::vector<items::GlintTier>& glint_tiers, const DeathTraitsOf& traits, std::mt19937_64& dice,
                              uint32_t glint_destroy_percent = kDefaultGlintDestroyPercent,
                              uint32_t glint_drop_percent = kDefaultGlintDropPercent);

/// Whether the death of General_Unstuck's hit (the player's own way out of a stuck place, GameServer::settle_unstuck) takes nothing of the bags and lays no pile
/// (emulator policy, docs/player-death-ashes.md "Deaths that cost nothing"). It does only for a character who is not in combat and holds no Corruption: one who is,
/// is not stuck but leaving a cost behind, and that death pays as a real one does. `player.kill` is not asked: a GM's kill is always free.
bool unstuck_death_costs_nothing(bool in_combat, bool holds_corruption);

}  // namespace aoc::players
