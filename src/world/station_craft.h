#pragma once
// What a 943 ServerStartCraft at an outpost's crafting station takes and
// makes (docs/trading.md "M6 as built"; design generator
// sections 2-4): a pure decision over the design data, the request and the
// player's inventory, so test_station_craft can hold it to the captured
// crafts without a server.
//
// The starter recipe takes the outpost's certificate x1 (GeneralResources),
// 12 ore, 12 plants and 5 animals (three TagResources entries, each named by
// the recipe's two tags: harvesting type and biome, Riverlands at the
// artisan outposts and Anvils at the starter villages,
// TradeCatalog::tag_costs_at) and a 100-copper fee, and makes the outpost's crate
// straight onto the back (equipment slot 53). The client picks the stacks by
// item record and rarity band; the server finds them in the backpack and
// the worn resource bags, and takes them.
//
// What the craft makes: retail's crate is not the certificate's quality.
// An Uncommon certificate (6) with quality-1 materials made a quality-2
// crate (tank170313 pkt520), all quality 1 made 1 (CoA pkt1123): the quality
// is world/crate_quality.h's, a position between the rarity floors by the
// mean rarity band of the four entries (each entry its stacks'
// count-weighted mean band), which fits those two Market packs and the three
// other captured ones. The crate's origin is the certificate's node,
// as retail's crafted crates carry it (CoA pkt1119 and pkt1123), or the
// outpost's.
//
// `requires_materials` false (config/trade.json's default, for testing):
// only the certificate is needed; each stack the 943 names is taken if it
// is held, of an item its cost takes, and skipped otherwise, and the crate's
// quality is the rule's over what was taken.
//
// Every 943 is one crate, whatever its Quantity (docs/crafting.md "C0 as
// built"): a FastCrafting station makes one unit a 943, and the client asks
// for the next itself once the first is made -- which "Only one crate may
// be carried." then refuses.
#include "items/inventory.h"
#include "protocol/emit/crafting_codec.h"
#include "world/crate_quality.h"
#include "world/trade_catalog.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <functional>
#include <map>
#include <string>
#include <variant>
#include <vector>

namespace aoc::world {

struct StationCraftTake {
    std::string instance_id;
    uint64_t item = 0;
    uint32_t quantity = 0;   // how many of the stack
    uint32_t quality = 0;
    bool certificate = false;
};

struct StationCraftPlan {
    /// In retail's order of Removes: the tag resources as the 943 names
    /// them, then the certificate.
    std::vector<StationCraftTake> takes;
    uint32_t crate_quality = 1;
    uint64_t origin_node = 0;
    const TradeOutpost* outpost = nullptr;
    /// With the materials not required: what the 943 named and was not taken,
    /// and why, for the log.
    std::vector<std::string> skipped;
};

struct StationCraftRefusal {
    std::string callout;   // what the player is told
    std::string why;       // what the log says
};

using StationCraftOutcome = std::variant<StationCraftPlan, StationCraftRefusal>;

/// An item's rarity band (EItemRarity: 0 Common ... 6 Artifact) at a quality.
using RarityOf = std::function<uint8_t(uint64_t item, uint32_t quality)>;
/// An item's name, for a callout.
using NameOf = std::function<std::string(uint64_t item)>;

/// "ore" for "harvesting.type.ore": what a player calls a tag cost.
inline std::string tag_cost_word(const TradeCommodityCategory& category) {
    const auto& tag = category.tags.empty() ? category.name : category.tags.front();
    const auto dot = tag.rfind('.');
    return dot == std::string::npos ? tag : tag.substr(dot + 1);
}

namespace detail {

inline std::string with_record(const std::string& text, uint64_t record) {
    char hex[24];
    std::snprintf(hex, sizeof hex, "%#llx", static_cast<unsigned long long>(record));
    return text + hex;
}

/// Every stack the player holds of an item, where the craft may take it
/// from: the backpack, then the worn resource bags.
inline std::vector<const items::ItemInstance*> held_stacks(const items::InventorySnapshot& inventory, uint64_t item) {
    std::vector<const items::ItemInstance*> out;
    for (const auto& [slot, stack] : inventory.backpack)
        if (stack.variant.item_id == item) out.push_back(&stack);
    for (const auto bag : items::kResourceBagSlots)
        for (const auto& [slot, stack] : inventory.resource_bag(bag))
            if (stack.variant.item_id == item) out.push_back(&stack);
    return out;
}

inline uint32_t quality_of(const items::ItemInstance& stack) { return stack.creation ? stack.creation->quality : 0; }

/// Takes `count` of `item` at rarity band `rarity` out of what is left of
/// the stacks (`left`, by instance). Nothing when the player holds less.
inline std::optional<std::vector<StationCraftTake>> take(const items::InventorySnapshot& inventory, uint64_t item,
                                                         uint8_t rarity, uint32_t count, const RarityOf& rarity_of,
                                                         std::map<std::string, uint32_t>& left, bool certificate) {
    std::vector<StationCraftTake> out;
    uint32_t need = count;
    for (const auto* stack : held_stacks(inventory, item)) {
        if (!need) break;
        if (rarity_of(item, quality_of(*stack)) != rarity) continue;
        auto it = left.try_emplace(stack->id, stack->quantity).first;
        if (!it->second) continue;
        const uint32_t n = std::min(need, it->second);
        it->second -= n;
        need -= n;
        out.push_back({stack->id, item, n, quality_of(*stack), certificate});
    }
    if (need) {
        for (const auto& taken : out) left[taken.instance_id] += taken.quantity;  // give back
        return std::nullopt;
    }
    return out;
}

/// One entry's band (world/crate_quality.h): the count-weighted mean rarity band of the stacks taken for it. `take` chose each stack by the band the
/// 943 named, so `rarity_of` here reads the band back the way `take` read it.
inline EntryBand band_of_takes(const std::vector<StationCraftTake>& takes, const RarityOf& rarity_of) {
    std::vector<BandedItems> stacks;
    stacks.reserve(takes.size());
    for (const auto& taken : takes) stacks.push_back({rarity_of(taken.item, taken.quality), taken.quantity});
    return entry_band(stacks);
}


/// What a commodity crate's 943 names of a recipe, apart from where it is packed: the one certificate (item, name and count the 943 must name) and the tag
/// costs (12 ore, 12 plants, 5 animals of the station's region). The starter crate's come from the outpost, the node and harbour crates' from the recipe.
struct CrateTakesSpec {
    uint64_t certificate = 0;
    const std::string& certificate_name;
    uint32_t certificate_count = 1;
    const std::vector<TradeCommodityCategory>& categories;
};

/// What the certificate and the tag costs take and make: the takes in retail's order of Removes (the tag resources, then the certificate), the stack the
/// certificate came from, the crate's quality and, with the materials not required, what the 943 named and was not taken.
struct CrateTakes {
    std::vector<StationCraftTake> takes;
    std::string certificate_id;
    uint32_t crate_quality = 1;
    std::vector<std::string> skipped;
};

using CrateTakesOutcome = std::variant<CrateTakes, StationCraftRefusal>;

/// The part of plan_station_craft and plan_crate_craft that is the same: the certificate check and take, the tag-cost loop, the certificate appended last
/// and the crate's quality (crate_takes.cpp). The caller's own checks (station, recipe, a crate on the back) come before it, the crate's origin after.
CrateTakesOutcome plan_crate_takes(const CrateTakesSpec& spec, const protocol::emit::StartCraft& craft,
                                   const items::InventorySnapshot& inventory, bool requires_materials,
                                   const RarityOf& rarity_of, const NameOf& name_of);

}  // namespace detail

inline StationCraftOutcome plan_station_craft(const TradeCatalog& catalog, const TradeOutpost& at, StationKind kind,
                                              const protocol::emit::StartCraft& craft,
                                              const items::InventorySnapshot& inventory, bool requires_materials,
                                              const RarityOf& rarity_of, const NameOf& name_of) {
    const auto& crafting = catalog.crafting();
    const auto* station_class = crafting.station_class(kind);
    // A Crate Packing station packs construction crates by its definition's
    // recipes (world/recipe_craft.h; the server routes its 943 there): a 943
    // of one here is a routing mistake, refused rather than misread.
    if (!station_class || !station_class->starter_crates)
        return StationCraftRefusal{"This station packs construction crates, not commodity crates.",
                                   detail::with_record("a 943 at a construction crate packer reached the starter "
                                                       "crate's planner (plan_recipe_craft packs those): recipe ",
                                                       craft.recipe)};
    if (craft.recipe != at.recipe) {
        const auto* other = catalog.outpost_by_recipe(craft.recipe);
        if (other)
            return StationCraftRefusal{"This station packs the " + at.crate_name + " only.",
                                       "the 943 names " + other->display_name + "'s recipe at " + at.display_name +
                                           "'s station"};
        return StationCraftRefusal{"This recipe cannot be packed here yet.",
                                   detail::with_record("the 943 names a recipe this station has not: ", craft.recipe)};
    }
    if (inventory.equipment.contains(items::EquipSlot::CargoHold))
        return StationCraftRefusal{"Only one crate may be carried.", "a crate is on the back already"};

    // The outpost's own tag costs: an Anvils village's recipe takes Anvils commodities, a Riverlands outpost's Riverlands ones.
    auto taken = detail::plan_crate_takes({at.certificate, at.certificate_name, crafting.certificate_count, catalog.tag_costs_at(at)}, craft,
                                          inventory, requires_materials, rarity_of, name_of);
    if (const auto* refusal = std::get_if<StationCraftRefusal>(&taken)) return *refusal;
    auto& done = std::get<detail::CrateTakes>(taken);
    StationCraftPlan plan;
    plan.outpost = &at;
    plan.takes = std::move(done.takes);
    plan.skipped = std::move(done.skipped);
    plan.crate_quality = done.crate_quality;
    // The crate's origin: the node the certificate names, else the outpost's.
    plan.origin_node = at.node;
    for (const auto* stack : detail::held_stacks(inventory, at.certificate))
        if (stack->id == done.certificate_id && stack->crate && stack->crate->node_purchased_from)
            plan.origin_node = stack->crate->node_purchased_from;
    return plan;
}

}  // namespace aoc::world
