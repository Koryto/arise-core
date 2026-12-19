#pragma once
// What a Glint payment takes from the bags and what comes back, for a commodity crate's Glint fee (docs/trading.md "Packing a node's commodity crates") and for a
// Glint-priced purchase (GameServer::buy_with_glint, docs/trading.md "TaxVouchers"): retail's payment rule read over the stacks a player holds, as the takes of ONE
// stored step in the order retail's Removes arrive, and the change to grant in that step. The rule, the three captured payments that fix it and their cites are
// `GlintPayment`'s (below), the one place they are written. A pure decision over the inventory and a Glint tier table, so test_glint_fee holds it
// to the captures without a server.
//
// What the captures show of the stacks: the change is a new stack in a worn resource bag (Kal Torhum's at cell 9 of the bag its fee's stacks were in, Miraleth's in
// another bag), granted by the same store as the takes (a crate pack's EquipmentService::craft_equipped, `beside`; a purchase's EquipmentService::craft_items, as an
// output), which places it as it places every resource.
//
// INFERRED, not captured: which stack the covering item comes off when its tier is held in several (the first with an item left, in the order the bags are read:
// the backpack, then the worn bags cell by cell). The change never joins a stack held, by the rule itself: rule 2 reaches a tier only when every tier below it was
// taken whole, so no stack of a change tier is left.
#include "items/creature_loot.h"
#include "items/inventory.h"
#include "items/loot_tables.h"
#include "world/station_craft.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::world {

/// The rule of paying in Glint, for a Glint-priced purchase (docs/trading.md "TaxVouchers") and for a commodity
/// crate's Glint fee (docs/trading.md "Packing a node's commodity crates"): which items cover a price and what comes
/// back. plan_glint_payment (below) reads it over the stacks a player holds, for both. This is the one
/// place the rule's text and its cites are kept.
///
/// Glint is a tiered currency, Certificate_Glint_CurrencyTier, a tier worth `rate` (10) of the one below
/// (items/creature_loot.h GlintTier): a T2 is worth 10 T1, a T3 100. The price is in Dull Glint, the lowest tier.
/// Retail took Certificate_T1_Glint x5 for a TaxVoucher (buy_1_tax_cert f598) and two T2 stacks, 10 T2, for twenty
/// (buy_taxvouchers_20 f789), and sent a 266 of -5 / -100 on the tier.
///
/// Which items it takes is the rule three commodity crate fees show (design generator/):
///   1. from the highest tier worth no more than what is left, going down, take as many as are held and fit;
///   2. if anything is left, take one item of the smallest tier that still has one: it is worth more than the rest;
///   3. the overshoot comes back as change, in the tiers below that item (items::split_glint).
/// Kal Torhum, T2 x10 (one stack) and T1 x5 for 87: T2 8, T1 5, then one T2, and T1 x8 back
/// (Inventory__aoc_inventory_CRAFT_item_Commodity_CRATE.txt:25-37). Joeva, T2 x8 and T1 x9 for 88: T2 8, T1 8, no
/// change (transport_crates__aoc_tank_crates_20260203_170313.txt:34-39). Miraleth, T2 x4, T1 x7 and T3 x6 for 87: T2 4,
/// T1 7, then one T3, and T2 x6 back (crate_creation__aoc_tank_crates_20260205_204032.txt:35-47). The two vendor
/// captures, f598 and f789, paid exactly and agree with it (what else those buyers held is not in the sources).
/// INFERRED, not captured: that a vendor purchase takes by it too, and which tier covers when two have an item left
/// (each capture had one candidate; the smallest is taken).
struct GlintPayment {
    std::vector<uint64_t> take;        // items taken per tier, the lowest first; the covering item counts in its tier
    std::optional<size_t> cover_tier;  // the tier of the covering item (rule 2); none when the items paid exactly
    uint64_t change = 0;               // Dull Glint given back: less than the covering item is worth
    /// `held`: items held per tier; `rates[i]`: tier i's worth in tier i-1 (rates[0] is unused). Nothing when the
    /// bags do not cover `cost`.
    static std::optional<GlintPayment> plan(const std::vector<uint64_t>& held, const std::vector<uint32_t>& rates, uint64_t cost);
};

struct GlintFeePayment {
    /// In retail's order of Removes: the rule's takes from the highest tier down (within a tier in the order of the stacks held), then the covering item alone,
    /// which may come off a stack already taken from. A take is how many of that stack, and never more than the stack holds once the takes before it are made.
    std::vector<StationCraftTake> takes;
    /// What comes back, highest tier first, each at its tier's default quality: the overshoot split over the tiers below the covering item. Empty when the
    /// items paid the fee exactly.
    std::vector<items::RolledItem> change;
    /// What the takes are worth, in Dull Glint (T1 units): the fee and the overshoot that comes back.
    uint64_t paid = 0;
};

/// The items of `inventory` (the backpack, then the worn resource bags) that pay `fee` Dull Glint, by `GlintPayment`'s rule; `tiers` is a Glint tier table,
/// lowest tier first: the loot catalog's (CreatureLootCatalog::glint_tiers) for a crate's fee, the story catalog's (StoryQuestCatalog::glint_tiers) for a purchase,
/// the same six tiers. Nothing when the bags do not hold the fee. A fee of 0 takes nothing.
std::optional<GlintFeePayment> plan_glint_payment(const items::InventorySnapshot& inventory, const std::vector<items::GlintTier>& tiers, uint64_t fee);

/// The payment of `fee` that gives nothing back: GlintPayment's rule 1 alone, the highest tier first, cut to what the items pay exactly. It destroys less than `fee` when the
/// bags' items cannot make `fee` without an overshoot (`paid` says how much it does destroy), and nothing at all when not one item can be taken without one. Never has
/// `change`, so it needs no room: the payment of a fee whose change has none (docs/player-death-ashes.md, R3). A fee of 0 takes nothing.
std::optional<GlintFeePayment> plan_glint_payment_exact(const items::InventorySnapshot& inventory, const std::vector<items::GlintTier>& tiers, uint64_t fee);

/// How many Dull Glint (T1 units) the bags hold, each item worth its tier's units: what a refusal says the bags hold. Nothing is held in a table with no tiers.
uint64_t glint_held(const items::InventorySnapshot& inventory, const std::vector<items::GlintTier>& tiers);

/// `taken`, the inventory with every cost of a pack taken, with the Glint fee's `takes` put back into the cells `before` held those stacks in: where the materials'
/// Removes lead to, ahead of the Glint's own (a Remove a take, `StorageEventReplies::removals`). A stack the materials took from as well is given back only what the
/// Glint took of it. A pure snapshot function, so a node crate's pack (StationCraft::finish_crate) and a harbour's (GameServer::settle_harbour_craft) stage the same events.
items::InventorySnapshot with_takes_put_back(const items::InventorySnapshot& before, items::InventorySnapshot taken, const std::vector<StationCraftTake>& takes);

}  // namespace aoc::world
