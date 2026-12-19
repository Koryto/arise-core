#pragma once
// design/commodity-crates.json (design generator, README.md beside this folder): what each
// commodity crate category is worth per rarity, which branch of Commodity_Sell_PriceMult it takes, which economic region a city
// node lies in and the region pairs' multipliers. Data only; the price itself is world/trade_payout.h's crate_payout.
#include "world/crate_recipe.h"
#include "world/trade_payout.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::commodity_crates {

struct Category {
    std::string tag;   // Item.Crate.Commodity.Market
    std::string t20;   // Commodity_BaseValue_Market: the record the crates' BaseItemValue names
    std::string tier;  // Money, Node_Currency_Tier, Certificate_Guild_SealOfValor_CurrencyTier, Seal_of_Design
    uint64_t tier_id = 0;
    std::array<double, 6> base{};  // the expression at Common .. Legendary, not rounded
    aoc::world::PayoutBranch branch = aoc::world::PayoutBranch::Unlisted;
};

/// How a vendor that is no commodity-equation sale prices a crate: the generic vendor sell chain `paid = ceil(ceil(base) x mult)` (docs/trading.md, "The
/// Construction Crate Vendor"), the same for every crate it takes, at any quality, from any origin -- no distance, region or turn-in term.
struct ChainSale {
    std::string t20, modifier;   // ConstructionCrate_BaseValue, SellPriceModifier: the records `base` and `mult` come from
    double base = 0;             // the t20 expression's value (100)
    double mult = 0;             // the VendorDef's Sell price modifier (0.1)
    std::vector<uint64_t> items; // the crates its sell filter takes: design/item-definitions.json keeps no tags for them
};

/// The identity of an ICD FailMessage's FText beside its text (`Vendor::sell_fail_message`): the namespace as design/commodity-crates.json keeps it -- the 32 hex digits, without the
/// brackets the wire writes around them ("[FEA8EFE747B6BFEF48AD2AB3CBEF2B13]", design generator:49) -- and
/// the key. h14 leaf 25 of the input carries all three (net/crate_vendor_icd.cpp). Empty: the input has none.
struct FailMessageId {
    std::string text_namespace, key;
};

/// A vendor that buys crates, by its ICD: the input that sells them (`sell_zone`), the ones that open its store and its dialogue (none for the Construction
/// Crate Vendor), the VendorDef its 193 names and the tags the sell input asks the CargoHold for. Market's takes Market OR Starter crates. `chain`: set for
/// a vendor that prices by the vendor sell chain instead of Commodity_Sell_PriceMult. `sell_fail_message`: the ICD's FailMessage of the sell input
/// ("You must have a construction crate to sell to this vendor."), what the client shows when the input's predicate fails. `members_only`: only a guild member
/// may use it (the Guild Commodity Vendor: its store input's predicate is Guild_IsMember(GetPlayer()), docs/guilds.md "The Guild Commodity Vendor's membership gate"); `sell_fail_message`
/// and `store_fail_message` are the ICD's FailMessages of its sell and store inputs, retail's text for a refused non-member. `sell_fail_id` and `store_fail_id`: their FText's namespace and
/// key, which the plot vendor's IC sends beside the text (the Guild's two inputs and the Construction Crate Vendor's one: net/crate_vendor_icd.h).
struct Vendor {
    uint64_t icd = 0;
    uint64_t vendor_def = 0;
    uint16_t sell_zone = 0;
    std::optional<uint16_t> store_zone = 1, dialogue_zone = 2;
    std::vector<std::string> tags;
    std::string tier;
    uint64_t tier_id = 0;
    std::string sell_fail_message, store_fail_message;
    FailMessageId sell_fail_id, store_fail_id;
    bool members_only = false;
    std::optional<ChainSale> chain;
};

/// How a currency tier is handed over. `copper`: into the purse (the wallet's Copper), taxed by the guild; `currency`: the CurrencyDef `currency` into
/// the purse; `items`: stacks of the `items`, biggest unit first, each worth `units` (a Seal of Valor unit is a point of guild XP, a Verdant Flux one).
struct PayoutItem {
    uint64_t item = 0;
    uint32_t units = 1;
};
struct Payout {
    enum class Kind { Copper, Currency, Items };
    uint64_t tier_id = 0;
    std::string tier;
    Kind kind = Kind::Copper;
    uint64_t currency = 0;
    bool harbour_trade = false;      // the harbour crate trade's tier: config/harbours.json switches it and lists its sell window's nodes
    std::vector<PayoutItem> items;   // biggest unit first, the last is worth 1

    /// `amount` units as whole items, biggest unit first, each (item, count) with a count above 0: 1196337 Seal of Valor units are 11 x T6 (100000),
    /// 9 x T5, 6 x T4, 3 x T3, 3 x T2 and 7 x T1 (the captured guild sale, pkt590-595). Nothing when this payout pays no items, the amount is 0, or a
    /// count would not fit the 32 bits of a stack quantity. Splitting a count into stacks is the inventory's (its item's MaxStackSize).
    std::optional<std::vector<std::pair<uint64_t, uint32_t>>> split(uint64_t amount) const {
        if (items.empty() || amount == 0) return std::nullopt;
        std::vector<std::pair<uint64_t, uint32_t>> out;
        for (const auto& item : items) {
            const uint64_t count = amount / item.units;
            amount -= count * item.units;
            if (count > UINT32_MAX) return std::nullopt;
            if (count) out.emplace_back(item.item, static_cast<uint32_t>(count));
        }
        if (amount != 0) return std::nullopt;   // the smallest item is worth 1, so this cannot be reached
        return out;
    }
};

/// How a recipe's fee tier is paid: `copper` out of the purse, `currency` (the CurrencyDef) out of the purse, `glint` as Glint items (Certificate_T1_Glint ..).
struct FeeTier {
    enum class Kind { Copper, Currency, Glint };
    uint64_t tier_id = 0;
    std::string tier;
    Kind kind = Kind::Copper;
    uint64_t currency = 0;
};

/// A recipe the plot commodity stations pack: a crate recipe (world::CrateRecipe) that is available at its own `node` only -- the origin of the crate it
/// makes --, at the station of its `category` (Market, Citizen, Node, Guild), for `fee` of `fee_tier`.
struct PackRecipe : aoc::world::CrateRecipe {
    uint64_t node = 0;
    std::string category;
    uint64_t fee_tier = 0;
    uint64_t fee = 0;
};

class CommodityCrateCatalog {
public:
    /// Throws when the file is absent or malformed.
    static CommodityCrateCatalog load(const std::filesystem::path& path) {
        std::ifstream in(path);
        if (!in) throw std::runtime_error("cannot open " + path.string());
        return from_json(nlohmann::json::parse(in));
    }

    static CommodityCrateCatalog from_json(const nlohmann::json& document) {
        CommodityCrateCatalog catalog;
        const auto& equation = document.at("equation");
        const std::string clamped = equation.at("clamped_tag").get<std::string>();
        std::vector<std::string> listed;
        for (const auto& tag : equation.at("tags")) listed.push_back(tag.get<std::string>());
        for (const auto& row : document.at("categories")) {
            Category category;
            category.tag = row.at("tag").get<std::string>();
            category.t20 = row.at("t20").get<std::string>();
            category.tier = row.at("tier").get<std::string>();
            category.tier_id = std::stoull(row.at("tier_id").get<std::string>(), nullptr, 0);
            if (row.at("base").size() != 6) throw std::runtime_error(category.tag + ": a base value per rarity");
            for (size_t i = 0; i < 6; ++i) {
                category.base[i] = row.at("base")[i].get<double>();
                if (!(category.base[i] > 0)) throw std::runtime_error(category.tag + ": a base value is positive");
            }
            const bool in_equation = std::find(listed.begin(), listed.end(), category.tag) != listed.end();
            category.branch = !in_equation                 ? aoc::world::PayoutBranch::Unlisted
                              : category.tag == clamped    ? aoc::world::PayoutBranch::Starter
                                                           : aoc::world::PayoutBranch::Unclamped;
            catalog.categories_.push_back(std::move(category));
        }
        for (const auto& row : document.at("vendors")) {
            Vendor vendor;
            vendor.icd = std::stoull(row.at("icd").get<std::string>(), nullptr, 0);
            vendor.vendor_def = std::stoull(row.at("vendor_def").get<std::string>(), nullptr, 0);
            const auto zone = [&](const char* key) {
                const auto& value = row.at(key);
                return value.is_null() ? std::optional<uint16_t>{} : std::optional<uint16_t>{value.get<uint16_t>()};
            };
            vendor.sell_zone = row.at("sell_zone").get<uint16_t>();
            vendor.store_zone = zone("store_zone");
            vendor.dialogue_zone = zone("dialogue_zone");
            vendor.tier = row.at("tier").get<std::string>();
            for (const auto& tag : row.at("tags")) vendor.tags.push_back(tag.get<std::string>());
            if (!vendor.icd || !vendor.vendor_def || vendor.tags.empty()) throw std::runtime_error("a vendor names its ICD, VendorDef and tags");
            const auto fail_message = [&](const char* key, std::string& text, FailMessageId& id) {
                if (!row.contains(key)) return;
                const auto& fail = row.at(key);
                text = fail.at("text").get<std::string>();
                id = {fail.at("namespace").get<std::string>(), fail.at("key").get<std::string>()};
            };
            fail_message("sell_fail_message", vendor.sell_fail_message, vendor.sell_fail_id);
            fail_message("store_fail_message", vendor.store_fail_message, vendor.store_fail_id);
            vendor.members_only = row.value("members_only", false);
            if (vendor.members_only && (vendor.sell_fail_message.empty() || vendor.store_fail_message.empty() || !vendor.store_zone))
                throw std::runtime_error(vendor.tier + ": a members-only vendor has a store and the FailMessages of its sell and store inputs");
            if (row.contains("chain")) {
                const auto& chain = row.at("chain");
                ChainSale sale;
                sale.t20 = chain.at("base").at("t20").get<std::string>();
                sale.base = chain.at("base").at("value").get<double>();
                sale.modifier = chain.at("modifier").at("name").get<std::string>();
                sale.mult = chain.at("modifier").at("value").get<double>();
                for (const auto& item : chain.at("items")) sale.items.push_back(std::stoull(item.at("item").get<std::string>(), nullptr, 0));
                if (!(sale.base > 0) || !(sale.mult > 0) || sale.items.empty())
                    throw std::runtime_error(vendor.tier + ": a vendor sell chain has a base, a modifier and the crates it takes");
                vendor.tier_id = std::stoull(row.at("tier_id").get<std::string>(), nullptr, 0);
                vendor.chain = std::move(sale);
            } else {
                for (const auto& tag : vendor.tags)
                    if (!catalog.category(tag)) throw std::runtime_error(vendor.tier + ": a vendor buys " + tag + ", which is no category");
                vendor.tier_id = catalog.category(vendor.tags.front())->tier_id;
                for (const auto& tag : vendor.tags)
                    if (catalog.category(tag)->tier_id != vendor.tier_id) throw std::runtime_error(vendor.tags.front() + ": a vendor pays one tier");
            }
            catalog.vendors_.push_back(std::move(vendor));
        }
        for (const auto& row : document.at("payouts")) {
            Payout payout;
            payout.tier = row.at("tier").get<std::string>();
            payout.tier_id = std::stoull(row.at("tier_id").get<std::string>(), nullptr, 0);
            const auto kind = row.at("kind").get<std::string>();
            if (kind == "copper") payout.kind = Payout::Kind::Copper;
            else if (kind == "currency") payout.kind = Payout::Kind::Currency;
            else if (kind == "items") payout.kind = Payout::Kind::Items;
            else throw std::runtime_error(payout.tier + ": a payout is copper, currency or items");
            payout.harbour_trade = row.value("harbour_trade", false);
            if (payout.kind == Payout::Kind::Currency)
                payout.currency = std::stoull(row.at("currency").get<std::string>(), nullptr, 0);
            if (payout.kind == Payout::Kind::Items) {
                for (const auto& item : row.at("items")) {
                    PayoutItem entry{std::stoull(item.at("item").get<std::string>(), nullptr, 0), item.at("units").get<uint32_t>()};
                    if (!entry.item || entry.units == 0) throw std::runtime_error(payout.tier + ": a payout item names its item and its units");
                    if (!payout.items.empty() && entry.units >= payout.items.back().units)
                        throw std::runtime_error(payout.tier + ": the payout items are listed biggest unit first");
                    payout.items.push_back(entry);
                }
                if (payout.items.empty() || payout.items.back().units != 1)
                    throw std::runtime_error(payout.tier + ": the smallest payout item is worth 1, or an amount cannot be paid whole");
            }
            catalog.payouts_.push_back(std::move(payout));
        }
        // Every commodity crate's CrateId (the t79 record its t161 item record names): make_commodity_crates.py stops on a crate without one.
        for (const auto& row : document.at("crate_items")) {
            const uint64_t item = std::stoull(row.at("item").get<std::string>(), nullptr, 0);
            const uint64_t crate_id = std::stoull(row.at("crate_id").get<std::string>(), nullptr, 0);
            if (!item || !crate_id) throw std::runtime_error("a crate item names its item and its CrateId");
            if (!catalog.crate_ids_.emplace(item, crate_id).second) throw std::runtime_error("a crate item is listed once");
        }
        for (const auto& category : catalog.categories_)
            if (!catalog.payout(category.tier_id)) throw std::runtime_error(category.tag + ": no payout for its tier " + category.tier);
        for (const auto& vendor : catalog.vendors_)
            if (!catalog.payout(vendor.tier_id)) throw std::runtime_error(vendor.tags.front() + ": no payout for its tier " + vendor.tier);
        if (document.contains("packing")) {
            const auto& packing = document.at("packing");
            for (const auto& [category, station] : packing.at("stations").items()) catalog.pack_stations_[category] = station.get<std::string>();
            for (const auto& row : packing.at("fee_tiers")) {
                FeeTier tier;
                tier.tier_id = std::stoull(row.at("tier_id").get<std::string>(), nullptr, 0);
                tier.tier = row.at("tier").get<std::string>();
                const auto kind = row.at("kind").get<std::string>();
                if (kind == "copper") tier.kind = FeeTier::Kind::Copper;
                else if (kind == "currency") tier.kind = FeeTier::Kind::Currency;
                else if (kind == "glint") tier.kind = FeeTier::Kind::Glint;
                else throw std::runtime_error(tier.tier + ": a fee is copper, currency or glint");
                if (tier.kind == FeeTier::Kind::Currency) tier.currency = std::stoull(row.at("currency").get<std::string>(), nullptr, 0);
                catalog.fee_tiers_.push_back(std::move(tier));
            }
            std::map<std::vector<std::string>, std::vector<uint64_t>> materials;
            for (const auto& row : packing.at("materials")) {
                std::vector<std::string> tags;
                for (const auto& tag : row.at("tags")) tags.push_back(tag.get<std::string>());
                auto& items = materials[tags];
                for (const auto& item : row.at("items")) items.push_back(std::stoull(item.get<std::string>(), nullptr, 0));
            }
            for (const auto& row : packing.at("recipes")) {
                PackRecipe recipe;
                recipe.recipe = std::stoull(row.at("recipe").get<std::string>(), nullptr, 0);
                recipe.recipe_name = row.at("name").get<std::string>();
                recipe.category = row.at("category").get<std::string>();
                recipe.node = std::stoull(row.at("node").get<std::string>(), nullptr, 0);
                recipe.crate = std::stoull(row.at("crate").get<std::string>(), nullptr, 0);
                recipe.crate_name = row.at("crate_name").get<std::string>();
                recipe.certificate = std::stoull(row.at("certificate").get<std::string>(), nullptr, 0);
                recipe.certificate_name = row.at("certificate_name").get<std::string>();
                recipe.fee_tier = std::stoull(row.at("fee").at("tier_id").get<std::string>(), nullptr, 0);
                recipe.fee = row.at("fee").at("amount").get<uint64_t>();
                if (!recipe.recipe || !recipe.node || !recipe.crate || !recipe.certificate || !catalog.fee_tier(recipe.fee_tier) ||
                    !catalog.pack_stations_.contains(recipe.category))
                    throw std::runtime_error(recipe.recipe_name + ": a packing recipe names its recipe, node, crate, certificate, fee tier and station");
                for (const auto& cost : row.at("tag_costs")) {
                    aoc::world::TradeCommodityCategory category;
                    for (const auto& tag : cost.at("tags")) category.tags.push_back(tag.get<std::string>());
                    category.count = cost.at("count").get<uint32_t>();
                    const auto found = materials.find(category.tags);
                    if (found == materials.end()) throw std::runtime_error(recipe.recipe_name + ": no materials for its tag cost");
                    category.items = found->second;
                    category.name = category.tags.front() + (category.tags.size() > 1 ? "+" + category.tags[1] : std::string{});
                    recipe.tag_costs.push_back(std::move(category));
                }
                if (!catalog.pack_recipes_.emplace(recipe.recipe, std::move(recipe)).second)
                    throw std::runtime_error("a packing recipe is listed once");
            }
        }
        for (const auto& [guid, row] : document.at("node_regions").items())
            catalog.regions_[std::stoull(guid, nullptr, 0)] = row.at("region").get<std::string>();
        for (const auto& [pair, mult] : document.at("economic_region_mult").items()) {
            if (!(mult.get<double>() > 0)) throw std::runtime_error("an economic region multiplier is positive: " + pair);
            catalog.region_mult_[pair] = mult.get<double>();
        }
        if (catalog.categories_.empty()) throw std::runtime_error("no crate category");
        return catalog;
    }

    bool empty() const { return categories_.empty(); }
    const std::vector<Category>& categories() const { return categories_; }

    const Category* category(std::string_view tag) const {
        for (const auto& category : categories_)
            if (category.tag == tag) return &category;
        return nullptr;
    }
    const std::vector<Vendor>& vendors() const { return vendors_; }

    /// What the plot commodity stations pack: the recipe `recipe` (design/crafting-recipes.json), or nothing for any other recipe -- Market T2/T3 and Duunhold
    /// T2/T3 crates have none.
    const PackRecipe* pack_recipe(uint64_t recipe) const {
        const auto found = pack_recipes_.find(recipe);
        return found == pack_recipes_.end() ? nullptr : &found->second;
    }
    size_t pack_recipe_count() const { return pack_recipes_.size(); }
    /// Every recipe the plot commodity stations pack, by recipe id (pack_recipes_named, pack_recipe_names.h, finds them by name).
    const std::map<uint64_t, PackRecipe>& pack_recipes() const { return pack_recipes_; }
    /// The StationDef (CraftingStation_Commodity_Market ...) that packs a category's crates.
    std::string_view pack_station(const std::string& category) const {
        const auto found = pack_stations_.find(category);
        return found == pack_stations_.end() ? std::string_view{} : std::string_view{found->second};
    }
    const FeeTier* fee_tier(uint64_t tier_id) const {
        for (const auto& tier : fee_tiers_)
            if (tier.tier_id == tier_id) return &tier;
        return nullptr;
    }
    /// The crate vendor with this ICD, or nothing.
    const Vendor* vendor_for_icd(uint64_t icd) const {
        for (const auto& vendor : vendors_)
            if (vendor.icd == icd) return &vendor;
        return nullptr;
    }
    /// How `tier_id` is paid, or nothing.
    const Payout* payout(uint64_t tier_id) const {
        for (const auto& payout : payouts_)
            if (payout.tier_id == tier_id) return &payout;
        return nullptr;
    }
    /// Whether `vendor` buys a crate with these item type tags.
    static bool buys(const Vendor& vendor, const std::vector<std::string>& item_type_tags) {
        for (const auto& want : vendor.tags)
            for (const auto& tag : item_type_tags)
                if (tag == want) return true;
        return false;
    }

    /// The members-only crate vendor (the Guild Commodity Vendor) whose store is the VendorDef `vendor_def`, or nothing.
    const Vendor* members_only_store(uint64_t vendor_def) const {
        for (const auto& vendor : vendors_)
            if (vendor.members_only && vendor.vendor_def == vendor_def) return &vendor;
        return nullptr;
    }
    /// What a buyer who is `in_guild` (or not) is told when the store `vendor_def` is a members-only crate vendor's and they are in no guild (the Vendor input's
    /// FailMessage); nothing for a member and for any other store. Asked at every purchase, so a member who left the guild with the store open is refused.
    std::optional<std::string> store_refusal(uint64_t vendor_def, bool in_guild) const {
        const auto* vendor = members_only_store(vendor_def);
        return vendor && !in_guild ? std::optional<std::string>{vendor->store_fail_message} : std::nullopt;
    }

    /// Whether `vendor` takes the crate `item_id` with these item type tags: by tag, or for a vendor sell chain by the crates its sell filter lists.
    static bool takes(const Vendor& vendor, uint64_t item_id, const std::vector<std::string>& item_type_tags) {
        if (vendor.chain) return std::find(vendor.chain->items.begin(), vendor.chain->items.end(), item_id) != vendor.chain->items.end();
        return buys(vendor, item_type_tags);
    }

    /// The category a crate with these item type tags belongs to, or nothing (a construction crate, a fish crate).
    const Category* category_of(const std::vector<std::string>& item_type_tags) const {
        for (const auto& category : categories_)
            for (const auto& tag : item_type_tags)
                if (tag == category.tag) return &category;
        return nullptr;
    }

    /// The crate type (FCrateId, the t79 record) the commodity crate `item` is: the CrateId of its item record (design/commodity-crates.json crate_items[].crate_id),
    /// Crate_Small_Commodity, Crate_Medium_Commodity or Crate_Large_Commodity. 0 for any other item, a construction crate included (turn_in_crate_id).
    uint64_t crate_id_of(uint64_t item) const {
        const auto found = crate_ids_.find(item);
        return found == crate_ids_.end() ? 0 : found->second;
    }

    /// The crate type a turn-in of `item` counts as for the Destinies' crate objectives: a commodity crate's CrateId; a crate a vendor sell chain takes (the Construction
    /// Crate Vendor's sell filter, `chain.items`) answers `chain_crate_id`, the one crate type those crates share (ConstructionDelivery::kCrateType; the generator checks that
    /// all 15 name it). 0 for any other item.
    uint64_t turn_in_crate_id(uint64_t item, uint64_t chain_crate_id) const {
        if (const uint64_t crate_id = crate_id_of(item)) return crate_id;
        for (const auto& vendor : vendors_)
            if (vendor.chain && takes(vendor, item, {})) return chain_crate_id;
        return 0;
    }

    /// The category's value at `rarity` (0 Common .. 5 Legendary), as the data has it; crate_payout rounds it up
    /// (world/trade_payout.h, crate_unit_value). The only place a crate's base value is read. 0 (no value, never a
    /// price) for a rarity past Legendary: the caller refuses.
    static double base(const Category& category, size_t rarity) { return rarity < 6 ? category.base[rarity] : 0.0; }

    /// The economic region (RVR, ANV, JUN, SAN, TUR) a city node's zone of influence names, or empty.
    std::string_view region(uint64_t node) const {
        const auto it = regions_.find(node);
        return it == regions_.end() ? std::string_view{} : std::string_view{it->second};
    }

    /// GetEconomicRegionMultiplierFromNodeToNode: DT_EconomicRegions' multiplier from one region to another.
    std::optional<double> econ(std::string_view from, std::string_view to) const {
        const auto it = region_mult_.find(std::string(from) + "_" + std::string(to));
        return it == region_mult_.end() ? std::nullopt : std::optional<double>{it->second};
    }

private:
    std::vector<Category> categories_;
    std::vector<Vendor> vendors_;
    std::map<uint64_t, PackRecipe> pack_recipes_;
    std::map<std::string, std::string> pack_stations_;
    std::vector<FeeTier> fee_tiers_;
    std::vector<Payout> payouts_;
    std::map<uint64_t, uint64_t> crate_ids_;   // commodity crate item -> its CrateId
    std::map<uint64_t, std::string> regions_;
    std::map<std::string, double> region_mult_;
};

}  // namespace aoc::commodity_crates
