#include "features/crafting/net/station_craft.h"
#include "features/crafting/net/processing_jobs.h"
#include "net/character/actionbar_placement.h"
#include "protocol/emit/crafting_codec.h"
#include "protocol/emit/guid_hex.h"
#include "util/money_text.h"
#include "items/stack_size_rule.h"
#include "items/store_refusal.h"
#include "world/artisan_rating.h"
#include "world/crafting_catalog.h"
#include "world/crafting_recipes.h"
#include "world/crate_craft.h"
#include "world/recipe_craft.h"
#include "features/crafting/data/reward_selection.h"
#include "features/crafting/data/output_capacity.h"
#include "util/random_hex.h"

#include "storage/postgres/connection.h"
#include "features/anticheat/data/rules.h"
#include "features/anticheat/data/suspect.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <random>
#include <set>
#include <tuple>
#include <vector>

namespace aoc::net {

using aoc::items::Container;
using aoc::items::InventorySession;
using aoc::items::InventorySnapshot;
using aoc::protocol::emit::CraftingStationCodec;
using aoc::world::CraftingCost;
using aoc::world::CraftingRecipe;

namespace {

// Every stack the character owns, backpack first, then each worn bag in slot
// order: the order stacks are consumed in.
std::vector<std::pair<Container, const std::map<uint32_t, aoc::items::ItemInstance>*>> containers(
    const InventorySnapshot& inventory) {
    std::vector<std::pair<Container, const std::map<uint32_t, aoc::items::ItemInstance>*>> out;
    out.emplace_back(Container::backpack(), &inventory.backpack);
    for (const auto bag : aoc::items::kResourceBagSlots)
        out.emplace_back(Container::resource_bag(bag), &inventory.resource_bag(bag));
    return out;
}

// ---- What a refused plot craft or commodity crate pack tells the player (IStationCraftSink::refuse_craft). The words are the world's own stations' -- the starting places' (crafting_stations.inl,
// ---- world/recipe_craft.h) and the harbours' (harbours.inl) -- so a node's station answers as they do; retail's are NOT IN THE SOURCES (no capture shows a refusal, docs/crafting-wire.md "Rules").
// ---- One named constant a sentence, the line it copies beside it; "Your bags could not be read." and "This recipe cannot be crafted here." are StationCraft's, for ProcessingJobs as well. ----

constexpr const char* kCalloutWindowClosed = "The station's window is closed.";   // crafting_stations.inl:722: the 943 names no station of ours (here: the actor is no station, or is none any more at the end)
constexpr const char* kCalloutTooFar = "You are too far from the station.";   // crafting_stations.inl:755, harbours.inl:677
constexpr const char* kCalloutWalkedAway = "You walked away from the station; nothing was packed.";   // harbours.inl:776 (a profession station's says "crafted": kCalloutWalkedAwayCrafted)
constexpr const char* kCalloutWalkedAwayCrafted = "You walked away from the station; nothing was crafted.";   // crafting_stations.inl:827 and :1150
// Our own words: no station of the world gates a craft by certification, and retail's text for ECanCraftResult::Failed_Certification (client type layout) is NOT IN THE SOURCES.
constexpr const char* kCalloutCertification = "Your certification is too low for that recipe.";
constexpr const char* kCalloutCraftRunning = "A craft is under way already.";   // crafting_stations.inl:761, harbours.inl:681
constexpr const char* kCalloutUnreadable = "The craft could not be read.";   // crafting_stations.inl:709 and :763, harbours.inl:682; here also a Quantity or a selection count that no craft takes
constexpr const char* kCalloutBagsUnreadAtEnd = "Your bags could not be read; nothing was packed.";   // harbours.inl:787 and :790 (a profession station's says "crafted": kCalloutBagsUnreadWhenDue)
constexpr const char* kCalloutBagsUnreadWhenDue = "Your bags could not be read; nothing was crafted.";   // crafting_stations.inl:840 and :844
constexpr const char* kCalloutPurseUnread = "Your purse could not be read; nothing was crafted.";   // crafting_stations.inl:779 and :1103, harbours.inl:708: the stored wallet was not read this session (a fee in Glint is paid from the bags, harbours.inl:698-705, and waits for none)
constexpr const char* kCalloutNotHere = "This recipe cannot be packed here yet.";   // world/station_craft.h:169, world/harbour_crate_craft.h:30: a recipe the station has not
constexpr const char* kCalloutNoRoom = "Your bags have no room for it; nothing was crafted.";   // crafting_stations.inl:1222 (settle_fast_craft), the words the user chose for the node pack (2026-10-17)
constexpr const char* kCalloutNotPacked = "The station could not pack the crate.";   // harbours.inl:842 and :848, crafting_stations.inl:870
constexpr const char* kCalloutNotMade = "This station does not make that.";   // world/recipe_craft.h:287, processing_jobs.inl:296: a recipe the station has not
constexpr const char* kCalloutWarehouse = "Materials from the warehouse are not taken here.";   // world/recipe_craft.h:390
constexpr const char* kCalloutCraftsNothing = "This station crafts nothing.";   // crafting_stations.inl:746: a processing station this server runs no processing at
constexpr const char* kCalloutNotCrafted = "The station could not make it; nothing was crafted.";   // crafting_stations.inl:1216 and :1223
constexpr const char* kCalloutOneCrate = "Only one crate may be carried.";   // world/recipe_craft.h:324, world/crate_craft.h:47, crafting_stations.inl:1220: a crate recipe while one is on the back
// A purse tier's name in a refusal: design/harbours.json "currency_names" (:5810), the name VendorCatalog::currency_name gives a vendor's "Not enough Node Currency: it costs N." (vendors.inl:596). The one purse tier
// of design/commodity-crates.json is Node_Currency_Tier.
constexpr const char* kPurseCurrencyName = "Node Currency";

/// The refusal of a fee that cannot be paid, in the harbour's pack's words (Glint: harbours.inl:702, copper: harbours.inl:713) and a vendor's for a purse tier (vendors.inl:596, "the fee is" for "it costs"). `fee` is above 0.
std::string short_of_fee(const aoc::commodity_crates::FeeTier& tier, int64_t fee) {
    using aoc::commodity_crates::FeeTier;
    switch (tier.kind) {
    case FeeTier::Kind::Copper:
        return StationCraft::short_of_copper(fee);
    case FeeTier::Kind::Currency:
        return fmt::format("Not enough {}: the fee is {}.", kPurseCurrencyName, fee);
    case FeeTier::Kind::Glint:
        return fmt::format("Not enough Glint: the fee is {}.", fee);
    }
    return kCalloutNotPacked;   // a fee tier of a kind this server cannot name
}

/// Why a Quantity is no number of units a craft is asked for, if it is none: outside 1..kMaxQuantity. `plan` and a crafting station's 943 (`begin`) refuse it in these words.
std::optional<std::string> quantity_refusal(int32_t quantity) {
    if (quantity >= 1 && quantity <= StationCraft::kMaxQuantity) return std::nullopt;
    return fmt::format("quantity {} is outside 1..{}", quantity, StationCraft::kMaxQuantity);
}

// The plot path's request from the whole 943 (protocol/emit/crafting_codec.h StartCraft): the same wire, read by
// the reader that models TagResources. Field for field what CraftingStationCodec::read_start_craft gives.
std::vector<aoc::protocol::emit::CraftResourceSelection> plot_selections(
    const std::vector<aoc::protocol::emit::StationCraftResourceSelection>& whole) {
    std::vector<aoc::protocol::emit::CraftResourceSelection> out;
    for (const auto& selection : whole) {
        aoc::protocol::emit::CraftResourceSelection entry;
        entry.record_id = selection.item;
        for (const auto& cost : selection.costs) entry.rarities.push_back({cost.rarity, cost.count, cost.from_warehouse});
        out.push_back(std::move(entry));
    }
    return out;
}
aoc::protocol::emit::StartCraftRequest plot_request(const aoc::protocol::emit::StartCraft& whole) {
    aoc::protocol::emit::StartCraftRequest out;
    if (whole.station) out.station = *whole.station;
    if (whole.transaction) out.transaction_id = aoc::protocol::emit::GuidHex::format(*whole.transaction);
    out.recipe = whole.recipe;
    if (whole.sub_recipe) out.sub_recipe = whole.sub_recipe;
    out.quantity = static_cast<int32_t>(whole.quantity);
    out.general = plot_selections(whole.general);
    for (const auto& tag : whole.tags) out.tags.push_back({plot_selections(tag.resources), tag.tags});
    out.auto_select = whole.auto_select;
    out.use_exact_items = whole.use_exact;
    return out;
}

/// Whether `recipe` makes a crate: an output carried on the back (items::carried_on_back, equip slot 53).
bool makes_crate(const aoc::items::ItemDefinitionCatalog& definitions, const CraftingRecipe& recipe) {
    return std::any_of(recipe.outputs.begin(), recipe.outputs.end(),
                       [&](const auto& output) { return aoc::items::carried_on_back(definitions, output.item); });
}

/// Whether `item` is a commodity crate: an ItemTypeTag under Item.Crate.Commodity (design/commodity-crates.json's categories: Starter, Market, Node, Citizen, Guild, Harbor, Smugglers). A construction crate carries
/// none (Crate_Construction_*: no ItemTypeTags in design/item-definitions.json).
bool commodity_crate(const aoc::items::ItemDefinitionCatalog& definitions, uint64_t item) {
    try {
        const auto& tags = definitions.at(item).item_type_tags;
        return std::any_of(tags.begin(), tags.end(), [](const std::string& tag) { return aoc::items::tag_matches(tag, "Item.Crate.Commodity"); });
    } catch (const std::invalid_argument&) {
        return false;
    }
}

// Artisan_Crafting_<Prof>_Quality on the crafter's sheet (world::crafting_quality_bonus): 0 at rating 0, 3 at 316
// (design/stat-curves.json CraftingQuality). A recipe of no crafting profession takes none. The made item is
// world::crafted_quality of the base and this, as the craft window cuts the formula's sum.
double crafting_quality_bonus(IStationCraftSink& sink, const std::string& character_id, const CraftingRecipe& recipe) {
    const auto profession = aoc::world::crafting_profession_name(recipe.profession);
    if (profession.empty()) return 0;
    const auto design = sink.stat_design();
    if (!design) return 0;
    auto input = sink.sheet_input(character_id);
    if (!input) return 0;
    return aoc::world::crafting_quality_bonus(*design, std::move(*input), profession);
}

}  // namespace

std::string shown_item_name(const aoc::items::ItemDefinitionCatalog& definitions, uint64_t item) {
    try {
        const auto& definition = definitions.at(item);
        return definition.display_name.empty() ? definition.name : definition.display_name;
    } catch (const std::exception&) {
        return fmt::format("{:#x}", item);
    }
}

std::string StationCraft::short_of_copper(int64_t fee) {
    return "Not enough copper: the fee is " + aoc::util::money_text(static_cast<uint64_t>(fee)) + ".";
}

PlanResult StationCraft::plan(const aoc::world::CraftingRecipeCatalog& recipes,
                              const aoc::items::ItemDefinitionCatalog& definitions,
                              const InventorySnapshot& inventory, uint64_t copper,
                              const aoc::protocol::emit::StartCraftRequest& request, const aoc::protocol::emit::RuntimeTaxDetails& tax,
                              const std::function<double()>& uniform) {
    return plan_selected(recipes, definitions, inventory, copper, request, tax, uniform, nullptr);
}

std::vector<std::vector<size_t>> StationCraft::main_output_scenarios(std::span<const aoc::world::CraftRewardSelection> outputs) {
    using Service = aoc::items::EquipmentService;
    if (outputs.size() > Service::kMaxCapacityOutputs) throw std::invalid_argument("Too many capacity outputs");
    struct Reward { uint32_t index; std::optional<uint32_t> weight; std::vector<size_t> outputs; };
    struct Group { aoc::world::CraftRewardSelection context; std::vector<Reward> rewards; };
    std::vector<Group> groups;
    std::vector<std::vector<size_t>> scenarios(1);
    // Mirror the execution selector's grouping, NOT its draws. Zero-weight rewards are unreachable.
    for (size_t i = 0; i < outputs.size(); ++i) {
        const auto& output = outputs[i];
        if (output.selection.empty() || output.selection == "All") { scenarios[0].push_back(i); continue; }
        if ((output.selection != "PureRandom" && output.selection != "PerElementWeightedRandom") ||
            (output.number_to_select != 0 && output.number_to_select != 1))
            throw std::invalid_argument("Unsupported recipe reward selection");
        auto group = std::find_if(groups.begin(), groups.end(), [&](const Group& g) {
            return g.context.reward_group == output.reward_group &&
                (!output.reward_group.empty() || g.context.selection == output.selection);
        });
        if (group == groups.end()) { groups.push_back({output, {}}); group = groups.end() - 1; }
        if (group->context.selection != output.selection || group->context.number_to_select != output.number_to_select)
            throw std::invalid_argument("Inconsistent recipe reward container");
        const auto index = output.reward_group.empty() ? static_cast<uint32_t>(i) : output.reward_index;
        auto reward = std::find_if(group->rewards.begin(), group->rewards.end(), [&](const Reward& r) { return r.index == index; });
        if (reward == group->rewards.end()) group->rewards.push_back({index, output.weight, {i}});
        else {
            if (reward->weight != output.weight) throw std::invalid_argument("Inconsistent recipe reward weight");
            reward->outputs.push_back(i);
        }
    }
    size_t work = 0;
    for (const auto& group : groups) {
        std::vector<std::vector<size_t>> next;
        for (const auto& reward : group.rewards) {
            if (group.context.selection == "PerElementWeightedRandom") {
                if (!reward.weight) throw std::invalid_argument("Recipe reward weight is missing");
                if (!*reward.weight) continue;
            }
            for (const auto& scenario : scenarios) {
                const auto size = scenario.size() + reward.outputs.size();
                if (next.size() >= Service::kMaxCapacityOutputs || size > Service::kMaxCapacityPlacements - work)
                    throw std::invalid_argument("MAIN scenario work limit exceeded");
                work += size;
                auto combined = scenario;
                combined.insert(combined.end(), reward.outputs.begin(), reward.outputs.end());
                next.push_back(std::move(combined));
            }
        }
        if (next.empty()) throw std::invalid_argument("Recipe reward weights have no positive total");
        scenarios = std::move(next);
    }
    return scenarios;
}

constexpr const char* kOneOutputOnly = "Only one output item is modelled at a crafting station";

PlanResult StationCraft::preflight(const aoc::world::CraftingRecipeCatalog& recipes,
        const aoc::items::ItemDefinitionCatalog& definitions, const InventorySnapshot& inventory, uint64_t copper,
        const aoc::protocol::emit::StartCraftRequest& request, const aoc::protocol::emit::RuntimeTaxDetails& tax,
        const std::function<std::optional<std::string>(const CraftPlan&)>& check) {
    try {
        const auto* recipe = recipes.find(request.recipe);
        if (!recipe) return {std::nullopt, kCalloutNotMade, fmt::format("unknown recipe {:#x}", request.recipe)};   // the planner's own refusal (recipe_craft.h:287)
        std::vector<aoc::world::CraftRewardSelection> selections;
        for (const auto& output : recipe->outputs)
            selections.push_back({output.selection, output.reward_group, output.reward_index, output.weight, output.number_to_select});
        PlanResult witness;
        for (const auto& selected : main_output_scenarios(selections)) {
            for (const auto index : selected) {
                const auto& output = recipe->outputs[index];
                if (!output.quantity || !*output.quantity || request.quantity <= 0 ||
                    static_cast<uint64_t>(*output.quantity) * static_cast<uint64_t>(request.quantity) > UINT32_MAX)
                    throw std::invalid_argument("Invalid or overflowing MAIN output quantity");
            }
            auto planned = plan_selected(recipes, definitions, inventory, copper, request, tax, {}, &selected);
            if (!planned.plan) return planned;
            if (const auto why = check(*planned.plan))
                // A recipe of several outputs is not what a crafting station makes (recipe_craft.h:300): told as that, not as a full bag.
                return {std::nullopt, *why == kOneOutputOnly ? kCalloutNotCraftable : kCalloutNoRoom, *why};
            if (!witness.plan) witness = std::move(planned);
        }
        return witness;
    } catch (const std::invalid_argument& ex) {
        // Not a capacity answer: a recipe this preflight cannot enumerate or plan (a Quantity or an output count no craft takes, a reward
        // selection it does not model). Told as `plan` tells it -- the words it had before the preflight stood in front of it -- and where
        // `plan` makes it, the recipe cannot be crafted here, which is no full bag.
        const auto planned = plan_selected(recipes, definitions, inventory, copper, request, tax, [] { return 0.0; }, nullptr);   // no draw of its own: only its refusal is read
        if (!planned.plan) return planned;
        return {std::nullopt, kCalloutNotCraftable, ex.what()};
    }
}

PlanResult StationCraft::plan_selected(const aoc::world::CraftingRecipeCatalog& recipes,
        const aoc::items::ItemDefinitionCatalog& definitions, const InventorySnapshot& inventory, uint64_t copper,
        const aoc::protocol::emit::StartCraftRequest& request, const aoc::protocol::emit::RuntimeTaxDetails& tax,
        const std::function<double()>& uniform, const std::vector<size_t>* preselected) {
    // Every refusal carries what the player is told and why, for the log: the words of the world's own stations for the same reason (world/recipe_craft.h, the line beside each).
    auto refuse = [](std::string callout, std::string why) { return PlanResult{std::nullopt, std::move(callout), std::move(why)}; };
    // One unit's copper at this station: the client's cost function, u + RoundToInt(max(u x TaxPercent + FlatRateAmount, 0)), in double (CraftingCodec::unit_fee, protocol-ref, docs/crafting.md:63). The catalog reads
    // a cost whole, 0..INT32_MAX (crafting_recipe_catalog.cpp `whole`), so it is a fee as it stands.
    const auto fee_per_unit = [&tax](int64_t value) {
        return static_cast<int64_t>(aoc::protocol::emit::CraftingCodec::unit_fee(static_cast<uint64_t>(value), tax));
    };
    const auto* recipe = recipes.find(request.recipe);
    if (!recipe) return refuse(kCalloutNotMade, fmt::format("unknown recipe {:#x}", request.recipe));   // recipe_craft.h:287
    // One of the two costs per recipe (none of the 4274 exported has both); the second would overwrite the first's tier.
    // What this server does not model, or has bad data for, is "cannot be crafted here" (recipe_craft.h:300).
    if (recipe->standard_currency && recipe->currency) return refuse(kCalloutNotCraftable, "both a standard and a formula currency cost");
    if (request.sub_recipe) return refuse(kCalloutNotCraftable, "sub-recipes are not modelled");
    if (const auto outside = quantity_refusal(request.quantity)) return refuse(kCalloutUnreadable, *outside);
    const auto units = static_cast<uint32_t>(request.quantity);
    // The export gives no output to the Survey kits (ArcaneEngineering_T1..T3_Survey_*, "outputs": [] in design/crafting-recipes.json): what they
    // make is not in it, and none is invented.
    if (recipe->outputs.empty()) return refuse(kCalloutNotCraftable, fmt::format("{} lists no output in design/crafting-recipes.json", recipe->name));
    for (const auto& output : recipe->outputs)
        if (!output.quantity) return refuse(kCalloutNotCraftable, fmt::format("{}: an output quantity that is a formula, not a plain integer", recipe->name));
    // A crate goes onto the back, and one is carried at a time: the starting places' planner's rule (world/recipe_craft.h:319-324), asked before any cost, so a player short of materials who carries a crate is
    // told about the crate. The client asks the same before it sends a 943 (CanPlayerCraft wants EquipmentContainer slot 53 empty for an item.crate.small output), so this answers a 943 sent before the client saw
    // the back fill: the second unit of a Quantity above 1, sent when the first crate's Add arrives (docs/crafting.md:1235-1244), or a crate picked up within the craft's 5 s.
    // A commodity crate is not made here at all, asked first: a trader prices one by its quality and its origin (commodity_crates::price_crate: the rarity of the quality, the road from NodeGuidPurchasedFrom), and retail's
    // packers give it both from what went in -- the outposts' starter pack its quality from the materials' bands and its origin from the certificate (world/station_craft.h plan_station_craft), a node's pack its own
    // (begin_crate) -- where this planner makes every crate at quality 0, which is no rarity (Rarity_1_Common's floor is 1), stamped with the station's node. So the four starter crates a plot
    // CraftingStation_Commodity_Starter lists are refused as they were before the crate fix, until a starter pack at a plot station is captured. A construction crate is no commodity crate: its vendor's sell
    // chain reads no quality (price_chain_crate).
    for (const auto& output : recipe->outputs)
        if (aoc::items::carried_on_back(definitions, output.item) && commodity_crate(definitions, output.item))
            return refuse(kCalloutNotCraftable, fmt::format("{} makes {}, a commodity crate, which this planner cannot price (its quality and origin are the packer's)", recipe->name,
                                                            shown_item_name(definitions, output.item)));
    if (makes_crate(definitions, *recipe) && inventory.equipment.contains(aoc::items::EquipSlot::CargoHold))
        return refuse(kCalloutOneCrate, recipe->name + ": a crate is on the back already");

    // What the recipe asks for, general costs by item (two entries for one item add up) and tag costs by their
    // tags: any item whose ItemTypeTags or RecipeFilterTags carry every one of them (world/recipe_craft.h `counts_for`).
    std::map<uint64_t, std::pair<uint32_t, uint8_t>> general;  // item -> quantity, min rarity
    struct TagCost { std::set<std::string> tags; uint32_t quantity; uint8_t min_rarity; uint64_t filled = 0; };
    std::vector<TagCost> by_tags;
    for (const auto& cost : recipe->costs) {
        if (cost.kind == CraftingCost::Kind::Tag) {
            if (cost.tags.empty()) return refuse(kCalloutNotCraftable, "a tag cost the export gives no tags for");
            by_tags.push_back({{cost.tags.begin(), cost.tags.end()}, cost.quantity, cost.min_rarity});
            continue;
        }
        // Scribe_T2/T3_Scroll_LeatherworkingXP, Carpentry_T3_Caravan_Armor_Acacia and the Scribe enchanting scrolls carry a cost whose "item" is null.
        if (!cost.item) return refuse(kCalloutNotCraftable, fmt::format("{}: a cost of {} the export names no item for", recipe->name, cost.quantity));
        if (cost.kind != CraftingCost::Kind::General) continue;
        auto& entry = general[cost.item];
        entry.first += cost.quantity;
        entry.second = std::max(entry.second, cost.min_rarity);
    }

    // The 943's selection: item -> (rarity, count) entries of request.general in request order, what the general costs are taken from; an item named for a tag cost (below) is a key too, with no counts of its own: its entries are in
    // `tag_shares`. A count of 0 or less is refused here where the world's stations skip it (recipe_craft.h:388, :443): no document, capture or commit says why they skip it and
    // no captured 943 has one, so this flow keeps its refusal.
    std::map<uint64_t, std::vector<std::pair<uint8_t, uint64_t>>> chosen;
    for (const auto& selection : request.general)
        for (const auto& entry : selection.rarities) {
            if (entry.from_warehouse) return refuse(kCalloutWarehouse, "bFromWarehouse is not modelled");   // recipe_craft.h:390
            if (entry.count <= 0) return refuse(kCalloutUnreadable, "a selection with a non-positive count");
            if (entry.rarity > aoc::world::recipe_detail::kMaxMaterialRarity)
                return refuse(kCalloutUnreadable, fmt::format("a selection with invalid rarity {}", entry.rarity));
            chosen[selection.record_id].emplace_back(entry.rarity, static_cast<uint64_t>(entry.count));
        }
    // The 943's TagResources: each entry names its cost's tags and the stacks that fill it.
    std::set<uint64_t> tagged;  // the items chosen for a tag cost: the recipe names no item for them
    std::map<uint64_t, std::vector<std::tuple<uint8_t, uint64_t, size_t>>> tag_shares;  // item -> (rarity, share, the tag cost's index in by_tags) of each entry a tag cost names it in, in the 943's order: each cost's units' worth shared out entry by entry (below), beside the units' worth of a general cost of the same item
    const auto tag_word = [](const std::set<std::string>& tags) {
        std::string out;
        for (const auto& tag : tags) out += (out.empty() ? "" : " + ") + tag;
        return out;
    };
    for (const auto& selection : request.tags) {
        const std::set<std::string> wanted(selection.tags.begin(), selection.tags.end());
        const auto cost = std::find_if(by_tags.begin(), by_tags.end(), [&](const TagCost& c) { return c.tags == wanted; });
        if (cost == by_tags.end())   // recipe_craft.h:366
            return refuse("The recipe does not take these materials.", fmt::format("a tag selection names {}, which the recipe has no cost for", tag_word(wanted)));
        for (const auto& resource : selection.resources) {
            const aoc::items::ItemDefinition* item = nullptr;
            try {
                item = &definitions.at(resource.record_id);
            } catch (const std::invalid_argument&) {
                return refuse(kCalloutNotCraftable, fmt::format("the tag selection names item {:#x}, which no definition has", resource.record_id));   // an item the catalog has no definition of: bad data, as in the take walk below
            }
            const auto carries = [&](const std::string& tag) {
                return std::any_of(item->item_type_tags.begin(), item->item_type_tags.end(),
                                   [&](const std::string& has) { return aoc::items::tag_matches(has, tag); }) ||
                       std::any_of(item->recipe_filter_tags.begin(), item->recipe_filter_tags.end(),
                                   [&](const std::string& has) { return aoc::items::tag_matches(has, tag); });
            };
            for (const auto& tag : cost->tags)  // as UE matches a tag container: equal, or a child tag
                if (!carries(tag))
                    return refuse(shown_item_name(definitions, resource.record_id) + " does not count as " + tag_word(cost->tags) + " here.",   // recipe_craft.h:377
                                  fmt::format("item {:#x} does not carry {}", resource.record_id, tag));
            for (const auto& entry : resource.rarities) {
                if (entry.from_warehouse) return refuse(kCalloutWarehouse, "bFromWarehouse is not modelled");   // recipe_craft.h:390
                if (entry.count <= 0) return refuse(kCalloutUnreadable, "a selection with a non-positive count");
                if (entry.rarity > aoc::world::recipe_detail::kMaxMaterialRarity)
                    return refuse(kCalloutUnreadable, fmt::format("a selection with invalid rarity {}", entry.rarity));
                if (entry.rarity < cost->min_rarity)   // recipe_craft.h:392
                    return refuse(shown_item_name(definitions, resource.record_id) + " must be " + aoc::world::recipe_detail::rarity_name(cost->min_rarity) + " or better.",
                                  fmt::format("item {:#x} at rarity {} is below the recipe's minimum {}", resource.record_id,
                                              entry.rarity, cost->min_rarity));
                chosen.try_emplace(resource.record_id);   // a key and no counts: the entry's share is in `tag_shares` (below)
                // A tag cost takes its units' worth and no more, whatever the 943 names beyond it (world/recipe_craft.h:414-415, :437, :443-444; docs/crafting.md:1980-1982), and takes it in the order the 943 names
                // the items, as the world's stations walk their entries (recipe_craft.h:439-444): this entry's share is what the entries before it left of the cost, so a stack beyond that is taken in part,
                // and it is taken at this entry's own rarity, so an item named at two rarities gives each its share in the order named. `filled` is what the entries so far named, for the refusal below.
                const uint64_t worth = static_cast<uint64_t>(cost->quantity) * units;
                tag_shares[resource.record_id].emplace_back(entry.rarity, std::min<uint64_t>(static_cast<uint64_t>(entry.count), worth > cost->filled ? worth - cost->filled : 0),
                                                            static_cast<size_t>(cost - by_tags.begin()));
                cost->filled += static_cast<uint64_t>(entry.count);
            }
            tagged.insert(resource.record_id);
        }
    }
    // Naming at least the units' worth fills a tag cost, as it does a general cost below and every cost at the world's stations (recipe_craft.h:404-407): `begin` plans one unit whatever the 943's Quantity, and
    // a 943 may carry one unit's counts or N units' (docs/crafting.md:1980-1982).
    for (const auto& cost : by_tags) {
        const uint64_t need = static_cast<uint64_t>(cost.quantity) * units;
        if (cost.filled < need)   // recipe_craft.h:405, :407
            return refuse(fmt::format("The recipe takes {} {}.", need, tag_word(cost.tags)),
                          fmt::format("{}: selected {}, the recipe needs {}", tag_word(cost.tags), cost.filled, need));
    }
    for (const auto& [item, rarities] : chosen) {
        if (tagged.contains(item)) continue;
        const auto wanted = general.find(item);
        if (wanted == general.end())   // recipe_craft.h:350
            return refuse("The recipe does not take " + shown_item_name(definitions, item) + ".",
                          fmt::format("the selection names item {:#x}, which the recipe lacks", item));
        uint64_t sum = 0;
        for (const auto& [rarity, count] : rarities) {
            if (rarity < wanted->second.second)   // recipe_craft.h:392
                return refuse(shown_item_name(definitions, item) + " must be " + aoc::world::recipe_detail::rarity_name(wanted->second.second) + " or better.",
                              fmt::format("item {:#x} at rarity {} is below the recipe's minimum {}", item, rarity, wanted->second.second));
            sum += count;
        }
        // Naming at least the units' worth is enough, as at the world's stations (recipe_craft.h:404-405): a FastCraft 943 for N units may carry one unit's counts or N units' (docs/crafting.md:1980-1982, no 943
        // with a Quantity above 1 is captured). What is taken is the units' worth and no more (below).
        const uint64_t need = static_cast<uint64_t>(wanted->second.first) * units;
        if (sum < need)   // recipe_craft.h:405, :407
            return refuse(fmt::format("The recipe takes {} {}.", need, shown_item_name(definitions, item)),
                          fmt::format("item {:#x}: selected {}, the recipe needs {}", item, sum, need));
    }
    for (const auto& [item, wanted] : general)
        if (!chosen.contains(item))   // recipe_craft.h:407
            return refuse(fmt::format("The recipe takes {} {}.", wanted.first * units, shown_item_name(definitions, item)),
                          fmt::format("item {:#x} is not selected", item));

    CraftPlan out;
    out.recipe = recipe;
    out.quantity = request.quantity;
    std::map<std::string, uint32_t> used;  // stack id -> quantity already claimed, so no stack counts twice
    // A units' worth of each cost is taken whatever the 943 names beyond it (recipe_craft.h:414-415, :437, :443-444), in this walk's order: by item, a general cost's shares in the 943's entry order, then the tag
    // costs' shares of the item in the order the 943 names them, each at its entry's own rarity (the world's stations take each entry's costs in the 943's order, :439-444). `still` is what the general costs have yet
    // to take of an item.
    // `line` is the cost line the share pays, for the quality (below): a tag cost is its index in by_tags, a general cost by_tags.size() + its place in `general`.
    struct Named { uint64_t item; uint8_t rarity; uint64_t share; size_t line; };
    std::vector<Named> walk;
    std::map<uint64_t, uint64_t> still;
    for (const auto& [item, wanted] : general) still[item] = static_cast<uint64_t>(wanted.first) * units;
    for (const auto& [item, rarities] : chosen) {
        for (const auto& [rarity, count] : rarities) {
            const auto share = std::min(count, still[item]);
            still[item] -= share;
            walk.push_back({item, rarity, share, by_tags.size() + static_cast<size_t>(std::distance(general.begin(), general.find(item)))});   // an item no general cost names has still = 0, so no share: its line is never read
        }
        if (const auto shares = tag_shares.find(item); shares != tag_shares.end())   // a tag cost's share of the item, its units' worth shared out in the 943's order (above)
            for (const auto& [rarity, share, line] : shares->second) walk.push_back({item, rarity, share, line});
    }
    // What was taken of each cost line, as (the curve floor of the band taken, quantity), for a processing output (world::craft_base_quality, retail's protocol-ref), and as (rarity tier, quantity), for a
    // crafting profession's (below). A fixed (reagent) cost weighs nothing.
    std::vector<std::vector<std::pair<uint32_t, uint32_t>>> lines(by_tags.size() + general.size());
    std::vector<std::vector<std::pair<uint8_t, uint32_t>>> tiers(lines.size());
    try {
        for (const auto& [item, rarity, count, line] : walk) {
            const auto share = static_cast<uint32_t>(count);
            uint32_t remaining = share;
            if (!remaining) continue;   // the units' worth is taken already
            for (const auto& [where, stacks] : containers(inventory))
                for (const auto& [slot, stack] : *stacks) {
                    if (!remaining) break;
                    if (stack.variant.item_id != item) continue;
                    const uint32_t quality = stack.creation ? stack.creation->quality : 0;
                    if (definitions.rarity(item, quality) != rarity) continue;
                    const auto take = std::min(remaining, stack.quantity - used[stack.id]);
                    if (!take) continue;
                    used[stack.id] += take;
                    remaining -= take;
                    out.takes.push_back({where, slot, take, stack.id});
                    const auto input = definitions.all().find(item);
                    lines[line].emplace_back(aoc::world::curve_floor(input != definitions.all().end() ? input->second.quality_thresholds : std::nullopt, rarity), take);
                    tiers[line].emplace_back(rarity, take);
                }
            if (remaining)   // recipe_craft.h:448
                return refuse(fmt::format("You do not carry {} {}.", share, shown_item_name(definitions, item)),
                              fmt::format("short of item {:#x} at rarity {} by {}", item, rarity, remaining));
        }
        out.reagent_takes_begin = out.takes.size();
        for (const auto& cost : recipe->costs) {
            if (cost.kind != CraftingCost::Kind::Fixed) continue;
            uint32_t remaining = cost.quantity * units;
            for (const auto& [where, stacks] : containers(inventory))
                for (const auto& [slot, stack] : *stacks) {
                    if (!remaining) break;
                    if (stack.variant.item_id != cost.item) continue;
                    const uint32_t quality = stack.creation ? stack.creation->quality : 0;
                    // The reagent's Rarity is a minimum, applied to the stack's displayed rarity
                    // (docs/crafting.md:2084-2085; FCraftingPrimaryResourceCost, SDK/client type layout).
                    if (definitions.rarity(cost.item, quality) < cost.rarity) continue;
                    const auto take = std::min(remaining, stack.quantity - used[stack.id]);
                    if (!take) continue;
                    remaining -= take;
                    if (!cost.consume) continue;  // checked, not taken
                    used[stack.id] += take;
                    out.takes.push_back({where, slot, take, stack.id});
                }
            if (remaining)   // recipe_craft.h:422
                return refuse(fmt::format("You do not carry {} {}.", cost.quantity * units, shown_item_name(definitions, cost.item)),
                              fmt::format("short of reagent {:#x} by {}", cost.item, remaining));
        }
    } catch (const std::invalid_argument& ex) {
        return refuse(kCalloutNotCraftable, ex.what());   // an item the catalog has no definition of, or a bad quality: bad data
    }

    if (recipe->has_standard_currency_cost && !recipe->standard_currency)
        return refuse(kCalloutNotCraftable, "StandardCurrencyCost is not a plain integer");
    if (recipe->standard_currency) {
        // Processing recipes (737, none with a currency_cost): the client's cost function per unit, rounding and not floor (lumbermill 23 -> 25, x10 = -250; NOTES.md of the processing captures;
        // 42e7a3c3's 25 charges fit one discount only under rounding, design generator; docs/crafting-wire.md "Server").
        out.copper_cost = fee_per_unit(*recipe->standard_currency) * request.quantity;
        out.surcharge = out.copper_cost - static_cast<int64_t>(*recipe->standard_currency) * request.quantity;
        out.currency_tier = CraftingStationCodec::kStandardCurrencyTier;
        if (copper < static_cast<uint64_t>(out.copper_cost))   // recipe_craft.h:505
            return refuse(short_of_copper(out.copper_cost), fmt::format("copper {} is short of the cost {}", copper, out.copper_cost));
    }
    if (recipe->currency) {
        // Only copper is charged here: a fee in another tier (a crate recipe's Glint or Node_Currency) is taken by begin_crate / finish_crate, which know how, and
        // is refused by anything else rather than charged as copper.
        if (recipe->currency->tier != CraftingStationCodec::kStandardCurrencyTier)
            return refuse(kCalloutNotCraftable, fmt::format("a currency cost in the tier {:#x}, which is not copper", recipe->currency->tier));
        // A base equal to the value is that one cost: the 136 crate recipes carry BaseCurrencyCost = CurrencyCostValue (Crate_Construction_T1: 225 and "225", design/crafting-recipes.json), the 3384 others
        // a base of 0, and retail charged one 225 before the tax for a construction crate -- 247 at Winstead's 0x3dcccccc (lumber pkt990), 338 at Bonfire Trade Outpost's 0.5 (metal pkt942) -- not 450. A base that is
        // neither is a cost this server does not know how to read, and stays refused.
        if (!recipe->currency->value || (recipe->currency->base != 0 && recipe->currency->base != *recipe->currency->value))
            return refuse(kCalloutNotCraftable, fmt::format("currency formula \"{}\" (base {}) is not a plain integer", recipe->currency->formula,
                                                            recipe->currency->base));
        // Inference (docs/crafting-wire.md, "Recipe export"): the station tax on the formula, charged as a processing job's fee is, by the client's cost function (CraftingCodec::unit_fee: it has one,
        // docs/crafting.md:63, and V13 pins it for processing, design generator; the one crafting-station charge there, row 36, is a discounted character's and decides nothing).
        // 50 -> 55 fits the carriage capture, the tank's 2500 -> 2750 does not (retail 2700, a discount: docs/crafting-wire.md "Server").
        out.currency_tier = recipe->currency->tier;
        out.copper_cost = fee_per_unit(*recipe->currency->value) * request.quantity;  // per unit, as retail's -250 for 10 x 25
        out.surcharge = out.copper_cost - static_cast<int64_t>(*recipe->currency->value) * request.quantity;
        if (copper < static_cast<uint64_t>(out.copper_cost))   // recipe_craft.h:505
            return refuse(short_of_copper(out.copper_cost), fmt::format("copper {} is short of the cost {}", copper, out.copper_cost));
    }

    // The output's quality is the world stations' base quality. A processing output's: world::craft_base_quality, the ceiling of the mean over the cost lines of each line's count-weighted curve floor
    // (retail's protocol-ref; docs/crafting.md "Crafted quality"). A crafting profession's: world::crafted_base_quality, its own quality curve at the lines' mean rarity tier, as the client's craft window
    // shows it (#1846). A surplus the 943 names weighs nothing (only what was taken is in `lines`). No cost line taken from: no quality, the creation default (no crafting recipe that
    // can be crafted has no general or tag cost: the one with fixed costs alone, Scribe_T3_EnchantingScroll_PerfectSuccess, names no item for three of them).
    const bool crafted = aoc::world::crafting_profession(recipe->profession);
    const bool weighed = std::any_of(lines.begin(), lines.end(), [](const auto& line) { return !line.empty(); });
    std::vector<aoc::world::CraftRewardSelection> selections;
    for (const auto& output : recipe->outputs)
        selections.push_back({output.selection, output.reward_group, output.reward_index,
                              output.weight, output.number_to_select});
    std::optional<std::mt19937_64> rng;
    const auto draw = [&]() {
        if (uniform) return uniform();
        if (!rng) rng.emplace(aoc::util::random_seed64());
        return std::uniform_real_distribution<double>(0.0, 1.0)(*rng);
    };
    std::vector<size_t> selected;
    try {
        selected = preselected ? *preselected : aoc::world::select_craft_outputs(selections, draw);
    } catch (const std::invalid_argument& ex) {
        return refuse(kCalloutNotCraftable, ex.what());   // the reward groups of the export do not select (a recipe the catalog cannot read): bad data
    }
    if (selected.empty()) return refuse(kCalloutNotCraftable, "a recipe with no selected output");
    for (const auto index : selected) {
        const auto& output = recipe->outputs[index];
        CraftPlan::Output planned{output.item, *output.quantity * units, std::nullopt};
        if (weighed) {
            const auto made = definitions.all().find(output.item);
            planned.quality = made != definitions.all().end() && crafted
                                  ? aoc::world::crafted_base_quality(tiers, made->second.quality_thresholds, made->second.max_stack_size <= 1)
                                  : aoc::world::craft_base_quality(lines);
        }
        // A crate is made at quality 0 whatever goes in (world::kCrateQuality: retail's four construction packs, from quality-1 wood and quality-6 fragments alike), as the starting places' planner makes it
        // (world/recipe_craft.h:495-496), and goes onto the back (`finish`).
        if (aoc::items::carried_on_back(definitions, output.item)) {
            planned.crate = true;
            planned.quality = aoc::world::kCrateQuality;
        }
        out.outputs.push_back(planned);
    }
    out.output_item = out.outputs[0].item;
    out.output_quality = out.outputs[0].quality;
    return {std::move(out), {}, {}};
}

void StationCraft::start(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t end, size_t pos,
                         Clock::time_point now) {
    try {
        begin(cs, client_key, data, end, pos, now);
    } catch (const std::exception& ex) {  // the receive thread has nothing above this: a DatabaseError would end the process
        spdlog::warn("[Crafting] {}: 943 failed: {}", client_key, ex.what());
    }
}

void StationCraft::begin(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t end, size_t pos,
                         Clock::time_point now) {
    // The whole reader (protocol/emit/crafting_codec.h) models TagResources, which a commodity crate's 943 and
    // every recipe with a tag cost carry (236 of the 4274: the gathering tools, the ship parts, the banner pole;
    // #92); CraftingStationCodec::read_start_craft refuses them. The plot request is built from it.
    const auto whole = aoc::protocol::emit::CraftingCodec::read_start_craft(data, (end + 7) / 8, pos, end - pos);
    if (whole && crates_ && whole->station && crates_->pack_recipe(whole->recipe)) {
        begin_crate(cs, client_key, *whole, now);
        return;
    }
    // A connection with no character behind it has nobody to tell (crafting_stations.inl:704-705).
    const auto player = sink_.player(client_key);
    if (!player) return;
    if (!whole) {
        const std::string why = "undecodable 943";
        spdlog::warn("[Crafting] {}: {} refused", client_key, why);
        sink_.refuse_craft(cs, client_key, kCalloutUnreadable, why, true);   // crafting_stations.inl:707
        return;
    }
    // More entries than the wire may carry were refused as undecodable when CraftingStationCodec::read_start_craft read them (crafting_station_codec.cpp:49); told the same.
    if (whole->general.size() > aoc::protocol::emit::CraftItemStateCodec::kMaxGeneral ||
        whole->tags.size() > aoc::protocol::emit::CraftItemStateCodec::kMaxGeneral) {
        const auto why = fmt::format("undecodable 943: {} general and {} tag entries", whole->general.size(), whole->tags.size());
        spdlog::warn("[Crafting] {}: {} refused", client_key, why);
        sink_.refuse_craft(cs, client_key, kCalloutUnreadable, why, true);   // crafting_stations.inl:709
        return;
    }
    const auto request = plot_request(*whole);
    // Every refusal is told: the callout and a 174 (IStationCraftSink::refuse_craft), as the world's own stations tell theirs (crafting_stations.inl:604-630); the log line is ours. A processing station's
    // jobs are queued, and refused, by ProcessingJobs, without the 174.
    const auto refuse = [&](const std::string& callout, const std::string& why) {
        spdlog::warn("[Crafting] {}: 943 for {:#x} refused: {}", client_key, request.recipe, why);
        sink_.refuse_craft(cs, client_key, callout, why, true);
    };
    const auto station = sink_.station_for_actor(request.station);
    if (!station) return refuse(kCalloutWindowClosed, fmt::format("{:#x} is not a station", request.station.ObjectId));   // crafting_stations.inl:722
    // A dead player's 943 is refused without words, as the world's stations refuse it (crafting_stations.inl:724-727): a 174 alone, ending the craft bar the client began, and none at a processing
    // station, whose window holds no craft to interrupt (:733-735). Ahead of the reach and of the processing dispatch below, which queues the job.
    if (sink_.dead(cs, client_key, "craft", !station->processing)) return;
    if (reach_cm_ > 0 && !aoc::anticheat::within_reach(cs.position_current, station->at, reach_cm_)) {
        aoc::anticheat::report(aoc::anticheat::Kind::reach, client_key,
                               fmt::format("crafts at {} from beyond {:.0f} cm", station->class_path, reach_cm_));
        return refuse(kCalloutTooFar, fmt::format("the player is beyond {:.0f} cm of {}", reach_cm_, station->class_path));   // crafting_stations.inl:755
    }
    // ECanCraftResult::Failed_Certification (client type layout): a recipe
    // above the character's certification in its profession is not crafted. The client asks CanPlayerCraft before
    // it sends a 943 (design generator:111-113); the server holds the same line
    // for processing and crafting alike. Inference: by tier index, as the gathering gate compares -- the comparison
    // inside CanPlayerCraft is not protocol-analyzed.
    if (const auto* recipe = recipes_.find(request.recipe))
        if (const auto leveling = recipes_.leveling_type_of(*recipe)) {
            const int held = sink_.certification_tier(player->id, *leveling);
            if (recipe->certification_tier > held)
                return refuse(kCalloutCertification, fmt::format("{} ({:#x}) needs certification tier {}, the character holds {}", recipe->name,
                                                                  recipe->id, recipe->certification_tier, held));
        }
    if (station->processing) {
        if (processing_) processing_->queue(cs, client_key, *player, *station, request);
        else refuse(kCalloutCraftsNothing, fmt::format("no processing at {:#x}", request.station.ObjectId));   // crafting_stations.inl:746
        return;
    }
    if (cs.crafting.pending) return refuse(kCalloutCraftRunning, "a craft is already running");   // crafting_stations.inl:761
    // A 943 makes one unit whatever its Quantity: the Quantity is the number of units the client still has to make, and it sends the next 943 itself when the Add carrying this one's transaction arrives
    // (docs/crafting.md:1236-1245, protocol/emit/crafting_codec.h:45-49); the world's stations take it so (crafting_stations.inl:718-721, world/recipe_craft.h:47-49). The Quantity must still be a number of
    // units a craft is asked for (the world's stations check no range). What is planned now, kept to be made and planned again when it is due (`finish`) is a copy of the request that asks for one unit.
    if (const auto outside = quantity_refusal(request.quantity)) return refuse(kCalloutUnreadable, *outside);
    // A crate is made only where the station offers it (crate_not_listed): before the bags are read, as the world's stations refuse a recipe the station has not before they plan it (world/recipe_craft.h:287).
    if (const auto why = crate_not_listed(*station, request.recipe)) return refuse(kCalloutNotMade, *why);
    auto unit = request;
    unit.quantity = 1;
    std::optional<InventorySnapshot> inventory;
    try {
        inventory = sink_.inventory(player->id);
    } catch (const std::exception& ex) {
        return refuse(kCalloutBagsUnread, fmt::format("the inventory was not read: {}", ex.what()));   // crafting_stations.inl:768
    }
    if (!inventory) return refuse(kCalloutBagsUnread, "no stored inventory");   // crafting_stations.inl:772
    // A stored wallet that was not read this session reads as a purse of 0: whatever the fee, the craft is refused in the purse's words and not planned against it (crafting_stations.inl:778-780).
    if (!sink_.wallet_ready(player->id)) return refuse(kCalloutPurseUnread, "the stored wallet was not read this session");
    const auto planned = preflight(recipes_, definitions_, *inventory, sink_.copper(player->id), unit, sink_.station_tax(player->id, *station),
        [&](const CraftPlan& scenario) -> std::optional<std::string> {
            if (scenario.outputs.size() != 1)   // a count above 1 is made and granted whole (#436), as plan_selected has it
                return kOneOutputOnly;
            const auto& output = scenario.outputs[0];
            // The same line finish makes (fast_craft_output: a crate onto the back, anything else onto an equal stack held first),
            // without allocating the real crate's identity/origin.
            const std::vector<aoc::items::EquipmentService::CraftOutput> main{
                aoc::world::fast_craft_output(output.item, output.count, output.quality, output.crate, std::nullopt)};
            // finish grants only the main item, not this recipe's processing distribution; it takes the materials in that same step.
            return aoc::world::craft_output_capacity_refusal(inventory_, *inventory, player->class_name, main,
                nullptr, 1, scenario.output_quality, {}, session_takes(scenario));
        });
    if (!planned.plan) return refuse(planned.callout, planned.refusal);
    // One output entry only (recipe_craft.h:300); its count is the recipe's, granted whole (#436: ArcaneEngineering_T1_DeconstructionKit makes 6). A 943 makes one unit here (above), so `count` is the recipe's quantity x 1;
    // a count over the item's stack size is split into stacks by the store (EquipmentService::stage_craft -> plan_room), and a crate (a count of 1 in the export) fits slot 53 or the store throws, storing nothing.
    if (planned.plan->outputs.size() != 1)
        return refuse(kCalloutNotCraftable, fmt::format("{} outputs (only 1 is modelled at a crafting station)", planned.plan->outputs.size()));   // recipe_craft.h:300
    const auto& recipe = *planned.plan->recipe;
    // The station class against the recipe's profession is not validated (the station's
    // ProfessionId class default is not exported), so the profession is only logged.
    spdlog::info("[Crafting] {} starts {} ({:#x}) at {} (profession {:#x}), done in {} ms, cost {} copper{}{}", client_key,
                 recipe.name, recipe.id, station->class_path, recipe.profession, recipe.duration_ms,
                 planned.plan->copper_cost, planned.plan->outputs[0].crate ? ", a crate onto the back" : "",
                 request.quantity > 1 ? fmt::format("; the 943 asks for {}: one is made now, the client asks for the next", request.quantity) : std::string());
    cs.crafting.pending = CraftingState::Pending{std::move(unit), now + std::chrono::milliseconds(recipe.duration_ms)};
}

void StationCraft::interrupt(ClientState& cs, const std::string& client_key) {
    if (!cs.crafting.pending) return;
    spdlog::info("[Crafting] {}: craft of {:#x} interrupted", client_key, cs.crafting.pending->request.recipe);
    cs.crafting.pending.reset();
}

void StationCraft::finish_if_due(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                 Clock::time_point now) {
    if (!cs.crafting.pending || now < cs.crafting.pending->due) return;
    try {  // the keepalive pass has nothing above this: a failed store must not skip the rest of it
        finish(cs, addr, client_key);
    } catch (const std::exception& ex) {
        spdlog::warn("[Crafting] {}: craft failed: {}", client_key, ex.what());
    }
}

void StationCraft::finish(ClientState& cs, const sockaddr_in& addr, const std::string& client_key) {
    auto pending = std::move(*cs.crafting.pending);
    cs.crafting.pending.reset();  // whatever happens below, the job is over
    if (pending.crate) {
        finish_crate(cs, addr, client_key, *pending.crate);
        return;
    }
    const auto request = std::move(pending.request);
    const auto player = sink_.player(client_key);
    if (!player) return;
    // Told as begin's are: the callout and a 174, so the client's craft bar ends with the refusal (crafting_stations.inl:827-848 and :1214-1224).
    const auto refuse = [&](const std::string& callout, const std::string& why) {
        spdlog::warn("[Crafting] {}: craft of {:#x} refused at the end: {}", client_key, request.recipe, why);
        sink_.refuse_craft(cs, client_key, callout, why, true);
    };
    // The order is the world's stations' (crafting_stations.inl:822-836 and :1146-1157, harbours.inl:775-783): walked away, then dead, then the bags. The station is looked up first, as finish_crate does: the reach is
    // measured to it, and the actor may be no station any more.
    const auto station = sink_.station_for_actor(request.station);
    if (!station) return refuse(kCalloutWindowClosed, fmt::format("{:#x} is not a station any more", request.station.ObjectId));   // as finish_crate's
    // The reach is measured again: a craft is made where the player stands when it is due, not where the 943 was sent from. The world's stations stop a craft whose crafter walked off (crafting_stations.inl:823-824 and
    // :1146-1147, after retail's AFastCraftingActor::OnCrafterMovementUpdate, client type layout) at 10 m, or when the player's place is not known (:826 and :1149); this one draws the
    // line at reach_cm_, as `begin` and finish_crate measure it, and a pawn whose place is not known is within reach of nothing. No [Suspect] report, as finish_crate's: walking off is no cheat.
    if (reach_cm_ > 0 && !aoc::anticheat::within_reach(cs.position_current, station->at, reach_cm_)) return refuse(kCalloutWalkedAwayCrafted, "the player left the station");
    // A craft that is due while the player is dead is refused without words, a 174 alone ending the craft bar, after the walk-away check and ahead of the bags (crafting_stations.inl:832-835, harbours.inl:779-782).
    if (sink_.dead(cs, client_key, "finish a craft", true)) return;
    // The actor may stand for another station by now (a set swapped by a level change): a crate is still made only where the station offers it, asked before the bags as `begin` asks it.
    if (const auto why = crate_not_listed(*station, request.recipe)) return refuse(kCalloutNotMade, "when the craft was due, " + *why);
    std::optional<InventorySnapshot> before;
    try {
        before = sink_.inventory(player->id);
    } catch (const std::exception& ex) {
        return refuse(kCalloutBagsUnreadWhenDue, fmt::format("the inventory was not read when the craft was due: {}", ex.what()));   // crafting_stations.inl:840
    }
    if (!before) return refuse(kCalloutBagsUnreadWhenDue, "no stored inventory when the craft was due");   // crafting_stations.inl:844
    const auto copper = sink_.copper(player->id);
    const auto planned = plan(recipes_, definitions_, *before, copper, request, sink_.station_tax(player->id, *station), uniform_);
    if (!planned.plan) return refuse(planned.callout, "when the craft was due, " + planned.refusal);   // crafting_stations.inl:848
    const auto& craft = *planned.plan;
    // The costs taken, the output made, the fee and the treasury's share of it are ONE transaction: craft_items takes
    // and grants in one inventory save (the profession crafts' call) and sink_.store_with_copper puts economy.adjust and
    // the credit on that save's transaction. A craft is never free, never takes costs for nothing, and a full backpack,
    // a purse that cannot pay or a stack that is no longer there stores nothing at all. The room is counted with the
    // costs already taken, as for a profession craft. The copper moves by a delta, never as the absolute value read
    // above, so a second writer of the purse between the read and the write is not overwritten.
    const bool pays = craft.copper_cost != 0;
    const bool crate = craft.outputs[0].crate;
    // Artisan_Crafting_*_Quality raises the made item, not the XP band and not a crate (crafting_stations.inl:1043-1052).
    auto made_quality = craft.output_quality;
    if (!crate && made_quality && *made_quality > 0)
        *made_quality = aoc::world::crafted_quality(*made_quality, crafting_quality_bonus(sink_, player->id, *craft.recipe));
    std::vector<aoc::items::InventorySession::Take> takes;
    for (const auto& take : craft.takes) takes.push_back({take.expected_id, take.quantity});
    // The output goes onto an equal stack held first (`top_up`), as a world station's does (crafting_stations.inl
    // settle_fast_craft; inferred, docs/inventory-domain.md "Grants top up an equal stack").
    auto output = aoc::world::fast_craft_output(craft.output_item, craft.outputs[0].count, made_quality, crate, std::nullopt);
    if (crate) {
        // A crate goes onto the back or nowhere, never into the backpack (fast_craft_output: CargoHold, equip_only, onto no stack), with a CrateGuid of its own and the station's node as NodeGuidPurchasedFrom: retail's
        // Winstead pack (lumber pkt991: equipment slot 53, node 0x62d024b45678) and Bonfire Trade Outpost's (metal pkt943), the starting places' crafted crate (settle_fast_craft). The store places it in slot 53
        // or throws, storing nothing: a back that took a crate after the plan above is told as one ("Only one crate may be carried.", store_says_back_taken).
        output.origin = aoc::items::CrateOrigin{sink_.new_item_id(), static_cast<uint64_t>(station->node)};
    }
    const std::vector<aoc::items::EquipmentService::CraftOutput> outputs{output};
    std::optional<aoc::items::EquipmentService::CraftResult> made;
    const auto craft_it = [&] {
        made = inventory_.craft_items(player->id, player->class_name, backpack_capacity_, takes, outputs,
                                      [&] { return sink_.new_item_id(); }, sink_.now_ticks());
    };
    int64_t credited = 0;  // the treasury's share of the fee, stored with it
    try {
        if (pays)
            credited = sink_.store_with_copper(player->id, -static_cast<int64_t>(craft.copper_cost), craft_it,
                                               {station->node, craft.surcharge});
        else craft_it();
    } catch (const aoc::storage::pg::DatabaseError& ex) {
        // The charge or the save was refused: nothing was stored -- unless the connection died around the COMMIT.
        after_failed_store(cs, player->id, ex);
        // AR001: the stored purse no longer covers the fee, though the plan read the balance a moment ago (crafting_stations.inl:1213-1215); anything else is a craft the store could not make (:1224).
        if (ex.is(aoc::storage::pg::kInsufficientFunds))
            return refuse(short_of_copper(craft.copper_cost), fmt::format("the stored purse no longer covers the fee when the craft was due (AR001): {}", ex.what()));
        return refuse(kCalloutNotCrafted, fmt::format("the costs, the output and the {} copper could not be stored: {}", craft.copper_cost, ex.what()));
    } catch (const std::invalid_argument& ex) {
        // No room for the output, a crate's back taken, or a cost stack that is not there any more: nothing was taken or made (crafting_stations.inl:1220-1223).
        return refuse(store_says_back_taken(ex.what()) ? kCalloutOneCrate : aoc::items::store_says_no_room(ex.what()) ? kCalloutNoRoom : kCalloutNotCrafted, ex.what());
    }
    if (!made) return refuse(kCalloutNotCrafted, "the store did not run the craft");
    // The Removes are the change from what was held to the same without the output, the Add the change from there
    // to what is held now. The output is a new stack, or a share that joined a stack held: a `top_up` output's
    // (craft_items), or a quest item's -- a Scribe's treasure map -- onto a quest stack held. CraftResult::
    // without_made takes either back off wherever it is, so the Add, and the 943's transaction with it, is always
    // in the second batch.
    const auto taken = made->without_made();
    sink_.apply_inventory(player->id, made->inventory);
    // Retail's order (docs/crafting-wire.md, "Retail's reply"): the Removes, the currency
    // callout, the Add with the request's transaction guid, then the wallet. The first storage send the client did not get stops the ones after it, as finish_crate's and a harbour's pack do
    // (GameServer::settle_harbour_craft: `described`): the events are told between inventories that follow one another, so a client that missed one is not told the ones after it, and the
    // containers are marked to go out again whole instead. The 266 is no storage event: it always goes, its result only logged.
    bool sent = false;
    bool called = false;
    bool button_told = true;
    if (crate) {
        // A crate's craft is told as retail told Winstead's pack (lumber pkt989-991, docs/trading.md "What retail sent"), the way the starting places tell theirs (settle_fast_craft) and a node's pack its own
        // (finish_crate): the Removes and the Add are a craft's events -- the character their instigator, "Removed" and "Acquired" toasts, the Removes in the order the plan takes the stacks, a stack once -- then
        // the 266, then the crate's Add into slot 53 with the 943's transaction, inside the Drop Crate bracket (tell_crate_add). The 236 apply that carries the transaction ends the client's craft bar.
        std::vector<std::string> taken_ids;
        for (const auto& take : craft.takes)
            if (std::find(taken_ids.begin(), taken_ids.end(), take.expected_id) == taken_ids.end()) taken_ids.push_back(take.expected_id);
        sent = sink_.send_craft_events(cs, addr, client_key, made->before, taken, taken_ids, {}, "");
        called = !pays || sink_.send_currency_callout(cs, addr, client_key, craft.currency_tier, -craft.copper_cost);
        const auto told = tell_crate_add(cs, addr, client_key, player->id, [&] {
            return sent && sink_.send_craft_events(cs, addr, client_key, taken, made->inventory, {}, {made->made.front().id}, request.transaction_id);
        });
        sent = told.added;
        button_told = told.told;
    } else {
        sent = sink_.send_storage_change(cs, addr, client_key, made->before, taken, "", false);
        called = !pays || sink_.send_currency_callout(cs, addr, client_key, craft.currency_tier, -craft.copper_cost);
        if (sent) sent = sink_.send_storage_change(cs, addr, client_key, taken, made->inventory, request.transaction_id, true);
    }
    sink_.offer_wallet(cs, addr, client_key, sink_.copper(player->id));
    const auto xp_log = experience_.grant(
        client_key, experience_.amounts(client_key, player->id, *craft.recipe, craft.output_item, craft.output_quality, 1));
    if (!sent) cs.equipment_restore_sent = false;  // fall back to re-delivering the containers
    std::string onto_back;
    if (crate)
        if (const auto worn = made->inventory.equipment.find(aoc::items::EquipSlot::CargoHold); worn != made->inventory.equipment.end() && worn->second.crate)
            onto_back = fmt::format(", onto equipment slot {} (crate {}, node {:#x})", static_cast<int>(aoc::items::EquipSlot::CargoHold), worn->second.crate->crate_guid,
                                    worn->second.crate->node_purchased_from);
    spdlog::info("[Crafting] {} finished {} ({:#x}): output {:#x} quality {}{}, {} stacks taken, {} copper ({} to the treasury of {:#x}){}{}{}",
                 client_key, craft.recipe->name, craft.recipe->id, craft.output_item,
                 made_quality ? std::to_string(*made_quality) : "default", onto_back, craft.takes.size(),
                 craft.copper_cost, credited, static_cast<uint64_t>(station->node), xp_log,
                 called ? "" : " (the 266 callout could not be sent)", button_told ? "" : " (the Drop Crate button could not be sent)");
    // A crate on the back now: the traders' Sell Crate and the scaffolds' UseConstructionCrate see it (GameServer::sync_trader_sell_crate), as after the starting places' crafted crate -- so a town's own
    // scaffold takes the construction supplies its bench just made.
    if (crate) sink_.crate_onto_back(cs, client_key, made->inventory);
    // The Destinies' crafting tasks, what it made (as crafting_stations.inl does at a starting place's station).
    std::vector<std::tuple<uint64_t, uint32_t, uint32_t>> stacks;
    for (const auto& item : made->made) {
        const uint32_t quality = item.creation ? item.creation->quality : 0;
        sink_.items_made(client_key, "Craft", item.variant.item_id, item.quantity, quality);
        stacks.emplace_back(item.variant.item_id, item.quantity, quality);
    }
    sink_.outputs_made(client_key, "Craft", craft.recipe->id, stacks);
}


// ---- A commodity crate's pack (docs/trading.md "Packing a node's commodity crates") ----------------------------------------------------------------------

namespace {

/// The station that packs `recipe` is the one of its category's class (CraftingStation_Commodity_Market ...), standing in the recipe's own node: a recipe is
/// available at its node only (the recipe list's ERecipeUnavailableReason::Node, t74), and the crate is stamped with that node.
bool packs_here(const aoc::commodity_crates::CommodityCrateCatalog& crates, const aoc::commodity_crates::PackRecipe& recipe,
                const PlotActors::Station& station) {
    const auto station_class = crates.pack_station(recipe.category);
    return !station_class.empty() && !station.processing && station.class_path.find("/" + std::string(station_class) + ".") != std::string::npos &&
           static_cast<uint64_t>(station.node) == recipe.node;
}

}  // namespace

// What a commodity crate's pack pays in experience, as a plot craft's finish pays its own (`StationCraft::finish`): the recipe's xp entries evaluated for the crafter on the crate made -- its rarity and the recipe's
// certification tier are what the formula reads -- and granted through the sink; the log tail (", xp: ...", empty for none, or for a recipe the export does not list).
// INFERRED, not captured: retail follows the crate's Add with an XPTracker Adventuring update (design generator:43-44 and
// crate_guild_crate__aoc_fighter_crate_guild_crate_20260208_195522.txt:32-33), but both captures hold totals only, so the amount retail granted is NOT IN THE SOURCES. What is paid is the recipe's own
// xp entry: each of the 104 pack recipes carries one, type 1 (Adventuring), design/crafting-recipes.json:130640-130645. A harbour's pack pays the same, inferred a second time: no harbour pack was ever captured
// (GameServer::settle_harbour_craft, harbours.inl), and each of the 11 harbour recipes carries the same entry and formula (Recipe_Crate_HarborCommodity_ANV_AnvilsEast_T1_WispwhelkTackle, id at
// design/crafting-recipes.json:127587, its xp entry at :127647-127652; the other ten at :127720, :130421, :130494, :131148, :131221, :132170, :132243, :132316, :133849 and :133922).
// Throws nothing: a reward must never skip what follows a committed store (the caller's log line, the fallback that re-delivers the containers, a harbour's trader-sell sync). What the evaluation throws (the crate is in
// no item definition: ItemDefinitionCatalog::at) or the sink throws is a warning and no log tail; the awards are evaluated whole before the first is paid, so a throw there pays nothing.
std::string StationCraft::grant_crate_experience(const aoc::world::CrateRecipe& pack, const std::string& client_key, const std::string& character_id, uint32_t crate_quality) const {
    try {
        const auto* recipe = recipes_.find(pack.recipe);
        if (!recipe) return {};
        return experience_.grant(client_key, experience_.amounts(client_key, character_id, *recipe, pack.crate, crate_quality, 1));
    } catch (const std::exception& ex) {
        spdlog::warn("[Crafting] {}: no xp for {}: {}", client_key, pack.recipe_name, ex.what());
        return {};
    }
}

StationCraft::CratePackPlan StationCraft::plan_crate(const aoc::commodity_crates::PackRecipe& recipe, const InventorySnapshot& inventory,
                                                     const aoc::protocol::emit::StartCraft& request, const Station& station,
                                                     const IStationCraftSink::Player& player) const {
    using aoc::commodity_crates::FeeTier;
    const auto refuse = [](std::string callout, std::string why) { return CratePackPlan{std::nullopt, std::move(callout), std::move(why)}; };
    if (!packs_here(*crates_, recipe, station))
        return refuse(kCalloutNotHere, fmt::format("{} packs {} at node {:#x} only; this is {} of node {:#x}", crates_->pack_station(recipe.category), recipe.crate_name,
                                                   recipe.node, station.class_path, static_cast<uint64_t>(station.node)));
    const auto rarity_of = [this](uint64_t item, uint32_t quality) -> uint8_t {
        try {
            return definitions_.rarity(item, quality);
        } catch (const std::exception&) {
            return 0;
        }
    };
    const auto name_of = [this](uint64_t item) { return shown_item_name(definitions_, item); };
    // Materials are required: a pack takes what the recipe names, all of it (the harbours' requires_materials switch is a testing aid of theirs).
    auto outcome = aoc::world::plan_crate_craft(recipe, station.node, request, inventory, true, rarity_of, name_of);
    if (const auto* refusal = std::get_if<aoc::world::StationCraftRefusal>(&outcome)) return refuse(refusal->callout, refusal->why);
    CratePack pack;
    pack.plan = std::get<aoc::world::CrateCraftPlan>(std::move(outcome));
    pack.tier = crates_->fee_tier(recipe.fee_tier);
    if (!pack.tier) return refuse(kCalloutNotPacked, fmt::format("the fee tier {:#x} is not one this server pays", recipe.fee_tier));
    // The station's tax on the fee as the client charges a unit: fee + RoundToInt(max(fee x TaxPercent + FlatRateAmount, 0)), in double (CraftingCodec::unit_fee, the client's cost function protocol-ref, docs/crafting.md:63), over the whole tax
    // the sink reads for the station and this player (a citizen's NodeTaxModifier is in it): the rule of a harbour's pack (harbours.inl:623-628) and of a trade station's crate (crafting_stations.inl:777). A fee that does not fit a signed amount is no fee.
    if (recipe.fee > static_cast<uint64_t>(INT32_MAX)) return refuse(kCalloutNotPacked, "a fee that does not fit");
    pack.fee = static_cast<int64_t>(aoc::protocol::emit::CraftingCodec::unit_fee(recipe.fee, sink_.station_tax(player.id, station)));
    pack.surcharge = pack.fee - static_cast<int64_t>(recipe.fee);
    if (pack.fee <= 0) return refuse(kCalloutNotPacked, "a fee that is not above 0");
    switch (pack.tier->kind) {
    case FeeTier::Kind::Copper:
        // A wallet that was not read this session reads as a purse of 0: the pack is refused in the purse's words, not as a fee the purse is short of (harbours.inl:707-709, crafting_stations.inl:778-780: at the 943; the plan is made again when the pack is due, and is refused there in the same words).
        if (!sink_.wallet_ready(player.id)) return refuse(kCalloutPurseUnread, "the stored wallet was not read this session");
        if (sink_.copper(player.id) < static_cast<uint64_t>(pack.fee))
            return refuse(short_of_fee(*pack.tier, pack.fee), fmt::format("copper {} is short of the fee {}", sink_.copper(player.id), pack.fee));
        break;
    case FeeTier::Kind::Currency:
        // The purse tier's balance is read from the same stored wallet (the relay answers 0 before it is read): the same words.
        if (!sink_.wallet_ready(player.id)) return refuse(kCalloutPurseUnread, "the stored wallet was not read this session");
        if (sink_.currency_balance(player.id, pack.tier->currency) < static_cast<uint64_t>(pack.fee))
            return refuse(short_of_fee(*pack.tier, pack.fee), fmt::format("the purse holds {} of {:#x}, short of the fee {}", sink_.currency_balance(player.id, pack.tier->currency),
                                                                          pack.tier->currency, pack.fee));
        break;
    case FeeTier::Kind::Glint:
        // Paid from the bags, so no wallet is read and none is waited for (harbours.inl:698-705).
        // The rule retail's captured packs show, with change (world/glint_fee.h): the takes follow the materials', in the order of retail's Removes.
        pack.glint = aoc::world::plan_glint_payment(inventory, sink_.glint_tiers(), static_cast<uint64_t>(pack.fee));
        if (!pack.glint)
            return refuse(short_of_fee(*pack.tier, pack.fee), fmt::format("the fee {} Glint and the bags hold {}", pack.fee, aoc::world::glint_held(inventory, sink_.glint_tiers())));
        pack.plan.takes.insert(pack.plan.takes.end(), pack.glint->takes.begin(), pack.glint->takes.end());
        break;
    }
    // Room, asked now as the store asks it at the end (crate_pack_room_refusal, which a harbour's 943 asks as well): the dry run of the one store over the takes, the crate onto the back and a Glint fee's change beside it. A pack the
    // bags cannot hold is refused when the 943 comes, not after the player has waited the craft out for it; finish_crate asks again, from the bags as they are then.
    if (const auto no_room = crate_pack_room_refusal(inventory_, inventory, player.class_name, pack.plan.takes, pack.glint, recipe.crate, pack.plan.crate_quality))
        return refuse(no_room->callout, no_room->why);
    return {std::move(pack), {}, {}};
}

void StationCraft::after_failed_store(ClientState& cs, const std::string& character_id, const std::exception& failure) {
    if (sink_.nothing_committed(failure)) return;
    sink_.resync_inventory(character_id);
    cs.equipment_restore_sent = false;   // the containers go out again on the next heartbeat
}

void StationCraft::begin_crate(ClientState& cs, const std::string& client_key, const aoc::protocol::emit::StartCraft& request, Clock::time_point now) {
    const auto* pack = crates_->pack_recipe(request.recipe);
    const auto player = sink_.player(client_key);
    if (!pack || !player || !request.station) return;
    // Every refusal is told: the callout and a 174 (IStationCraftSink::refuse_craft), as the world's own stations tell theirs; the log line is ours.
    const auto refuse = [&](const std::string& callout, const std::string& why) {
        spdlog::warn("[Crafting] {}: 943 for {} refused: {}", client_key, pack->recipe_name, why);
        sink_.refuse_craft(cs, client_key, callout, why, true);
    };
    const auto station = sink_.station_for_actor(*request.station);
    if (!station) return refuse(kCalloutWindowClosed, fmt::format("{:#x} is not a station", request.station->ObjectId));
    // A dead player's 943 is refused without words, a 174 alone ending the craft bar the client began (see begin: crafting_stations.inl:724-727); the 174 follows the station, as the world's does (:733-735).
    if (sink_.dead(cs, client_key, "craft", !station->processing)) return;
    if (reach_cm_ > 0 && !aoc::anticheat::within_reach(cs.position_current, station->at, reach_cm_)) {
        aoc::anticheat::report(aoc::anticheat::Kind::reach, client_key,
                               fmt::format("packs at {} from beyond {:.0f} cm", station->class_path, reach_cm_));
        return refuse(kCalloutTooFar, fmt::format("the player is beyond {:.0f} cm of {}", reach_cm_, station->class_path));
    }
    // The certification gate of the profession crafts (see begin): the crate recipes sit at tier 0.
    const auto* recipe = recipes_.find(request.recipe);
    if (recipe)
        if (const auto leveling = recipes_.leveling_type_of(*recipe)) {
            const int held = sink_.certification_tier(player->id, *leveling);
            if (recipe->certification_tier > held)
                return refuse(kCalloutCertification, fmt::format("it needs certification tier {}, the character holds {}", recipe->certification_tier, held));
        }
    // A refusal ends the client's craft bar with the 174, a pack already running included: its own still finishes (the harbour does the same, start_harbour_craft).
    if (cs.crafting.pending) return refuse(kCalloutCraftRunning, "a craft is already running");
    // A 943 packs one crate whatever its Quantity, as it makes one unit at a crafting station (see begin): the client asks for the next itself when the Add carrying this one's transaction arrives, and that
    // second 943 meets the crate on the back -- plan_crate refuses it once, "Only one crate may be carried." and a 174 (docs/crafting.md:1330-1331) -- and the first crate stays.
    if (!request.transaction) return refuse(kCalloutUnreadable, "the 943 names no transaction");
    // The bags' read can throw (the database is down): refused in the words of the plot crafts' (see begin) and the harbour's pack (harbours.inl:683-688), not left to start()'s catch, which only logs.
    std::optional<InventorySnapshot> inventory;
    try {
        inventory = sink_.inventory(player->id);
    } catch (const std::exception& ex) {
        return refuse(kCalloutBagsUnread, fmt::format("the inventory was not read: {}", ex.what()));   // harbours.inl:687
    }
    if (!inventory) return refuse(kCalloutBagsUnread, "no stored inventory");   // harbours.inl:689
    const auto planned = plan_crate(*pack, *inventory, request, *station, *player);
    if (!planned.pack) return refuse(planned.callout, planned.refusal);
    const auto duration = std::chrono::milliseconds(recipe ? recipe->duration_ms : 3000);
    spdlog::info("[Crafting] {} starts packing {} ({}) at {}: quality {}, the fee {} ({}); done in {} ms", client_key, pack->crate_name, pack->recipe_name,
                 station->class_path, planned.pack->plan.crate_quality, planned.pack->fee, planned.pack->tier->tier, duration.count());
    aoc::protocol::emit::StartCraftRequest marker;   // the pending craft's key fields; the 943 itself rides in `crate`
    marker.station = *request.station;
    marker.recipe = request.recipe;
    marker.quantity = 1;
    cs.crafting.pending = CraftingState::Pending{std::move(marker), now + duration, request};
}

std::vector<aoc::items::EquipmentService::CraftOutput> craft_outputs_of(const std::vector<aoc::items::RolledItem>& items) {
    std::vector<aoc::items::EquipmentService::CraftOutput> outputs;
    outputs.reserve(items.size());
    for (const auto& item : items) {
        aoc::items::EquipmentService::CraftOutput output;
        output.item_id = item.item_id;
        output.quantity = item.quantity;
        output.quality = item.quality;
        outputs.push_back(output);
    }
    return outputs;
}

std::vector<aoc::items::ItemInstance> goods_made_of(const std::vector<aoc::items::ItemInstance>& made,
                                                    const std::vector<aoc::items::EquipmentService::CraftOutput>& change) {
    // Walk the change's quantity back off the end of `made`: each entry is a share of one output and the shares of an output add up to its quantity, so the walk ends exactly where the change's entries end.
    uint64_t change_left = 0;
    for (const auto& output : change) change_left += output.quantity;
    size_t goods = made.size();
    while (goods > 0 && change_left > 0) {
        --goods;
        change_left -= std::min<uint64_t>(change_left, made[goods].quantity);
    }
    return std::vector<aoc::items::ItemInstance>(made.begin(), made.begin() + static_cast<std::ptrdiff_t>(goods));
}

bool store_says_back_taken(const std::string& what) {
    return what == "The equipment slot it goes into is taken";   // EquipmentService::stage_craft's words for an equip_only output (items/equipment_service.cpp), read as settle_fast_craft reads them
}

bool station_class_lists(const aoc::world::CraftingCatalog& stations, const aoc::world::CraftingRecipes& recipes, std::string_view class_path, uint64_t recipe) {
    for (const auto& definition : stations.definitions())
        if (definition.class_path == class_path && recipes.list_holding(definition.id, recipe)) return true;
    return false;
}

std::optional<std::string> StationCraft::crate_not_listed(const Station& station, uint64_t recipe_id) const {
    const auto* recipe = recipes_.find(recipe_id);
    if (!recipe || !makes_crate(definitions_, *recipe) || sink_.lists_recipe(station, recipe_id)) return std::nullopt;
    return fmt::format("{} makes a crate, and {} lists no such recipe (design/crafting-station-recipes.json)", recipe->name, station.class_path);
}

const char* store_refusal_callout(const std::string& what) {
    return aoc::items::store_says_no_room(what) ? kCalloutNoRoom : kCalloutNotPacked;
}

std::vector<InventorySession::Take> session_takes(const CraftPlan& plan) {
    std::vector<InventorySession::Take> out;
    out.reserve(plan.takes.size());
    for (const auto& take : plan.takes) out.push_back({take.expected_id, take.quantity});
    return out;
}

namespace {

// The shares of `takes` as the one store takes them: the stack and the count; the rest of a take (its item, its quality, whether it is the certificate) is the plan's.
std::vector<InventorySession::Take> session_takes_of(const std::vector<aoc::world::StationCraftTake>& takes) {
    std::vector<InventorySession::Take> out;
    out.reserve(takes.size());
    for (const auto& take : takes) out.push_back({take.instance_id, take.quantity});
    return out;
}

}  // namespace

CratePackStoreArgs crate_pack_store_args(const std::vector<aoc::world::StationCraftTake>& takes, const std::optional<aoc::world::GlintFeePayment>& glint) {
    CratePackStoreArgs args;
    args.takes = session_takes_of(takes);
    if (glint) args.change = craft_outputs_of(glint->change);
    return args;
}

std::optional<aoc::world::StationCraftRefusal> crate_pack_room_refusal(const aoc::items::EquipmentService& store, const InventorySnapshot& inventory, const std::string& class_name,
                                                                        const std::vector<aoc::world::StationCraftTake>& takes, const std::optional<aoc::world::GlintFeePayment>& glint,
                                                                        uint64_t crate, uint32_t crate_quality) {
    const auto args = crate_pack_store_args(takes, glint);
    const auto no_room = store.craft_equipped_refusal(inventory, class_name, args.takes, crate, aoc::items::EquipSlot::CargoHold, crate_quality, args.change);
    if (!no_room) return std::nullopt;
    return aoc::world::StationCraftRefusal{store_refusal_callout(*no_room), "the store would refuse the pack: " + *no_room};
}

CratePackStages stage_crate_pack(const aoc::items::EquipmentService::SlotGrant& stored, const std::optional<aoc::world::GlintFeePayment>& glint) {
    CratePackStages stages;
    stages.before = stored.before;
    stages.with_crate = stored.inventory;
    stages.with_change = stored.inventory;
    stages.with_change.equipment.erase(aoc::items::EquipSlot::CargoHold);
    stages.removed = aoc::items::EquipmentService::CraftResult{stored.made, stored.before, stages.with_change}.without_made();
    if (glint) stages.glint_takes = session_takes_of(glint->takes);
    stages.materials_taken = stages.glint_takes.empty() ? stages.removed : aoc::world::with_takes_put_back(stored.before, stages.removed, glint->takes);
    return stages;
}

// The Drop Crate button around a crate's Add, asked of the sink once so both 213s carry one slot (docs/trading.md "The Drop Crate button"). Defined once, for the node pack's Add (finish_crate) and a plot craft's
// crate (finish); the order is the helper's in net/character/actionbar_placement.h, the one every crate Add of a player's play goes through.
DropCrateBracketed<bool> StationCraft::tell_crate_add(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, const std::string& character_id,
                                                      const std::function<bool()>& add) {
    return bracket_with_drop_crate_button(
        sink_.drop_crate_slot(character_id), [&](const aoc::protocol::emit::ActionbarSlot& slot) { return sink_.send_bar_slot(cs, addr, client_key, slot); }, add);
}

void StationCraft::finish_crate(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, const aoc::protocol::emit::StartCraft& request) {
    using aoc::commodity_crates::FeeTier;
    const auto* pack = crates_->pack_recipe(request.recipe);
    const auto player = sink_.player(client_key);
    if (!pack || !player || !request.station || !request.transaction) return;
    // Told as begin_crate's are: the callout and a 174, so the client's craft bar ends with the refusal.
    const auto refuse = [&](const std::string& callout, const std::string& why) {
        spdlog::warn("[Crafting] {}: packing {} refused at the end: {}", client_key, pack->recipe_name, why);
        sink_.refuse_craft(cs, client_key, callout, why, true);
    };
    const auto station = sink_.station_for_actor(*request.station);
    if (!station) return refuse(kCalloutWindowClosed, "the station is not one any more");
    // The reach is measured again: a pack is paid where the player stands when it is due, not where the 943 was sent from.
    if (reach_cm_ > 0 && !aoc::anticheat::within_reach(cs.position_current, station->at, reach_cm_)) return refuse(kCalloutWalkedAway, "the player left the station");
    // A pack that is due while the player is dead is refused without words, a 174 alone ending the craft bar (crafting_stations.inl:832-835, harbours.inl:779-782): after the walk-away check
    // and ahead of the bags, the order of the world's stations (crafting_stations.inl:822-836, harbours.inl:775-783).
    if (sink_.dead(cs, client_key, "finish a craft", true)) return;
    // The read can throw (the database is down), and by now `pending` is reset: refused as begin_crate's is, in the harbour's words for a pack that is due (harbours.inl:783-789), so the client's craft bar ends.
    std::optional<InventorySnapshot> before;
    try {
        before = sink_.inventory(player->id);
    } catch (const std::exception& ex) {
        return refuse(kCalloutBagsUnreadAtEnd, fmt::format("the inventory was not read when the pack was due: {}", ex.what()));   // harbours.inl:787
    }
    if (!before) return refuse(kCalloutBagsUnreadAtEnd, "no stored inventory when the pack was due");   // harbours.inl:790
    const auto planned = plan_crate(*pack, *before, request, *station, *player);
    if (!planned.pack) return refuse(planned.callout, planned.refusal);
    const auto& crate = *planned.pack;
    // The materials, the certificate, the fee and the crate onto the back are ONE transaction: craft_equipped takes and grants in one inventory save, the
    // fee rides it (economy.adjust for a purse tier; a Glint fee's items among the takes, its change among the grants beside the crate), and a full back, a
    // purse that cannot pay, a stack that is not there any more or no worn bag with room for the change stores nothing at all. The treasury's share of the
    // fee, its tax above the recipe's base (`surcharge`), is stored with it in every tier (round 18 bug 5, "manufacturing trade chests with glint"): a copper
    // fee's as it is (store_with_copper), a Node_Currency or Glint fee's at the copper the sink values its tier at (treasury_copper_of, INFERRED).
    // A Glint fee's change: new stacks in the worn bags, as a vendor's change is granted (buy_with_glint, vendors.inl).
    const auto store_args = crate_pack_store_args(crate.plan.takes, crate.glint);
    std::optional<aoc::items::EquipmentService::SlotGrant> made;
    const auto pack_it = [&] {
        made = inventory_.craft_equipped(player->id, player->class_name, backpack_capacity_, store_args.takes, pack->crate, aoc::items::EquipSlot::CargoHold,
                                         crate.plan.crate_quality, aoc::items::CrateOrigin{sink_.new_item_id(), crate.plan.origin_node},
                                         [&] { return sink_.new_item_id(); }, sink_.now_ticks(), store_args.change);
    };
    const IStationCraftSink::TreasuryCredit credit{
        station->node, crate.tier->kind == FeeTier::Kind::Copper ? crate.surcharge : sink_.treasury_copper_of(crate.tier->tier_id, crate.surcharge)};
    int64_t credited = 0;
    try {
        switch (crate.tier->kind) {
        case FeeTier::Kind::Copper:
            credited = sink_.store_with_copper(player->id, -crate.fee, pack_it, credit);
            break;
        case FeeTier::Kind::Currency:
            credited = sink_.store_with_currency(player->id, crate.tier->currency, -crate.fee, pack_it, credit);
            break;
        case FeeTier::Kind::Glint:
            credited = sink_.store_with_credit(player->id, pack_it, credit);
            break;
        }
    } catch (const aoc::storage::pg::DatabaseError& ex) {
        after_failed_store(cs, player->id, ex);
        // AR001: the stored purse no longer covers the fee, though the plan read the balance a moment ago (harbours.inl:839-841); anything else is a pack the store could not make (harbours.inl:842-843).
        if (ex.is(aoc::storage::pg::kInsufficientFunds))
            return refuse(short_of_fee(*crate.tier, crate.fee), fmt::format("the stored purse no longer covers the fee when the pack was due (AR001): {}", ex.what()));
        return refuse(kCalloutNotPacked, fmt::format("the pack and its fee could not be stored: {}", ex.what()));
    } catch (const std::exception& ex) {
        after_failed_store(cs, player->id, ex);   // no room on the back, a stack that is not there any more: nothing was taken or made
        return refuse(store_refusal_callout(ex.what()), ex.what());
    }
    if (!made) return refuse(kCalloutNotPacked, "the store did not run the pack");
    sink_.apply_inventory(player->id, made->inventory);
    // Retail's order (the starter crate's, CoA CRAFT pkt1116-1123; a Glint fee's, design generator
    // Commodity_CRATE.txt:8-42): the materials' Removes, the Glint's Removes (one a take, each naming the stack as it was before the pack: lines 24-32), the
    // change's Add (a storage change of its own, no transaction), the fee's callout, the crate's Add with the 943's transaction, the wallet. The inventories
    // between them are `stages` (CratePackStages), the same a harbour's pack is told between. The materials' Removes and the crate's Add are a craft's events
    // (send_craft_events): the character is their instigator (lines 11, 15, 19, 23 and 42), where the Glint's Removes and the change's Add name nobody (lines 26-36).
    // The Drop Crate button brackets the crate's Add: a 213 after the 266 and another after the Add, the same slot (lines 38 and 43, pkt1122 and pkt1124), to a bar that lacks the button and to none that holds it
    // (docs/trading.md "The Drop Crate button"). Asked once, so both carry the same slot; not stored, and a 213 the client did not get leaves the pack as it is. The order is bracket_with_drop_crate_button's
    // (net/character/actionbar_placement.h), the one every crate Add of a player's play goes through, reached through tell_crate_add, which a plot craft's crate shares.
    const auto stages = stage_crate_pack(*made, crate.glint);
    const auto transaction = aoc::protocol::emit::GuidHex::format(*request.transaction);
    // The stacks the Removes are ordered by: the plan's takes in the order it makes them, the materials in the recipe's order and the certificate last (world/crate_craft.h), the Glint's after them. A stack is named
    // once however many takes it gave; the Glint's are no Removes of this send (stages.materials_taken leaves them to send_stack_takes), so they rank nothing.
    const std::vector<std::string> taken_ids = aoc::world::craft_taken_ids(crate.plan.takes);
    // The first storage send the client did not get stops the ones after it, as a harbour's pack does (GameServer::settle_harbour_craft: `described`): the events are told between inventories that follow
    // one another, so a client that missed one is not told the ones after it, and the containers are marked to go out again whole instead. The 266 is no storage event: it always goes, its result only logged.
    bool sent = sink_.send_craft_events(cs, addr, client_key, stages.before, stages.materials_taken, taken_ids, {}, "");
    if (sent && !stages.glint_takes.empty()) sent = sink_.send_stack_takes(cs, addr, client_key, stages.before, stages.glint_takes);
    if (sent && !made->made.empty()) sent = sink_.send_storage_change(cs, addr, client_key, stages.removed, stages.with_change, "", true);
    const bool called = sink_.send_currency_callout(cs, addr, client_key, crate.tier->tier_id, -crate.fee);
    const auto crate_told = tell_crate_add(
        cs, addr, client_key, player->id,
        [&] { return sent && sink_.send_craft_events(cs, addr, client_key, stages.with_change, stages.with_crate, {}, {made->item.id}, transaction); });
    sent = crate_told.added;
    const bool button_told = crate_told.told;
    if (crate.tier->kind != FeeTier::Kind::Glint) sink_.offer_wallet(cs, addr, client_key, sink_.copper(player->id));
    // Retail's XPTracker Adventuring update follows the crate's Add (design generator:43-44); the amount is the recipe's, inferred (grant_crate_experience,
    // which a harbour's pack calls as well). Once, and only on a pack that went through: every refusal above returned before this line.
    const auto xp_log = grant_crate_experience(*pack, client_key, player->id, crate.plan.crate_quality);
    if (!sent) cs.equipment_restore_sent = false;   // fall back to re-delivering the containers
    spdlog::info("[Crafting] {} packed {} (quality {}, crate {}) at {}: {} stacks taken, the fee {} ({}{}{}), stamped with node {:#x}{}{}{}", client_key, pack->crate_name,
                 crate.plan.crate_quality, made->item.id, station->class_path, crate.plan.takes.size(), crate.fee, crate.tier->tier,
                 credited ? fmt::format(", {} copper to the treasury", credited) : std::string{},
                 made->made.empty() ? std::string{} : fmt::format(", {} stacks of change", made->made.size()), crate.plan.origin_node,
                 xp_log, called ? "" : " (the 266 callout could not be sent)", button_told ? "" : " (the Drop Crate button could not be sent)");
    // A crate on the back now: the traders' Sell Crate and the scaffolds see it, as after every other crate onto the back (IStationCraftSink::crate_onto_back).
    sink_.crate_onto_back(cs, client_key, made->inventory);
}

}  // namespace aoc::net
