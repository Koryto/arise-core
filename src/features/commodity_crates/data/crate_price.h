#pragma once
// What one commodity crate pays at one city node: the facts of the crate and the server's own catalogs in, a quote or the
// reason there is none out. Pure: it reads nothing the client sent. A crate's origin and quality are the server's
// ItemInstance (the inventory the server holds), the nodes are design/city-nodes.json's records, the turn-in count is the
// server's. It fails closed: an unknown origin, region, category or rarity refuses with a reason and never prices as 0 or
// 1.0 by accident. The arithmetic is world/trade_payout.h's crate_payout.
#include "features/commodity_crates/data/commodity_crate_catalog.h"
#include "world/city_node_catalog.h"
#include "world/trade_catalog.h"
#include "world/trade_payout.h"

#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::commodity_crates {

/// What the server knows of a crate before it is priced.
struct CrateFacts {
    const std::vector<std::string>* item_type_tags = nullptr;  // the crate item's design tags
    uint64_t origin_node = 0;                                  // NodeGuidPurchasedFrom, 0 when it names none
    uint32_t quality = 0;
};

/// The catalogs and rules a price reads.
struct CratePriceInputs {
    const CommodityCrateCatalog& crates;
    const aoc::world::CityNodeCatalog& cities;
    const aoc::world::TradeCatalog& trade;  // the rarity bands and the turn-in curve
    aoc::world::PayoutReading reading = aoc::world::PayoutReading::ValueFirst;  // the client's (TradeSettings::payout_reading)
};

/// A price and every factor of it. A vendor sell chain's (`price_chain_crate`) has no origin, no regions and no category: `tier_id` and `tier` say what it
/// pays in either way, and `counts_as_turn_in()` whether the sale is a commodity one (the node counts it).
struct CratePrice {
    const aoc::world::CityNodeRecord* origin = nullptr;  // where it was bought or packed
    const aoc::world::CityNodeRecord* at = nullptr;      // where it is sold
    std::string origin_region, at_region;
    const Category* category = nullptr;
    uint64_t tier_id = 0;                                // the currency tier it pays in: the category's, or the vendor's
    std::string tier;
    std::string chain;                                   // set for a vendor sell chain: "ConstructionCrate_BaseValue x SellPriceModifier"
    size_t rarity_index = 0;                             // 0 Common .. 5 Legendary
    const aoc::world::TradeRarity* rarity = nullptr;
    aoc::world::TradePayout payout;
    aoc::world::PayoutReading reading = aoc::world::PayoutReading::Designer;

    bool counts_as_turn_in() const { return chain.empty(); }
    std::string origin_label() const { return origin ? origin->label() : std::string("-"); }
};

/// Prices `crate` sold at the city node `at_node` with `turn_ins` of it taken in there. Nothing, with `why`, when it
/// cannot be priced: no tags or no category, no origin or one that is no city node (retail's
/// EVendorInteractionResult::FailedToGetCommodityOrigin), a node with no economic region or no multiplier for the pair,
/// no rarity or base value, or a price no sale can pay (NaN, negative, past kMaxPayout).
inline std::optional<CratePrice> price_crate(const CratePriceInputs& in, const CrateFacts& crate, uint64_t at_node,
                                             uint64_t turn_ins, std::string& why) {
    CratePrice price;
    price.reading = in.reading;
    if (in.crates.empty()) {
        why = "design/commodity-crates.json is not loaded";
        return std::nullopt;
    }
    price.at = in.cities.record(static_cast<int64_t>(at_node));
    if (!price.at) {
        why = "the node " + std::to_string(at_node) + " is no city node";
        return std::nullopt;
    }
    price.origin = crate.origin_node ? in.cities.record(static_cast<int64_t>(crate.origin_node)) : nullptr;
    if (!price.origin) {
        why = crate.origin_node ? "its origin " + std::to_string(crate.origin_node) + " is no city node"
                                : std::string("it names no origin (NodeGuidPurchasedFrom 0)");
        return std::nullopt;
    }
    price.origin_region = std::string(in.crates.region(crate.origin_node));
    price.at_region = std::string(in.crates.region(at_node));
    if (price.origin_region.empty() || price.at_region.empty()) {
        why = (price.origin_region.empty() ? price.origin->label() : price.at->label()) +
              " has no economic region (DT_EconomicRegions names none for it)";
        return std::nullopt;
    }
    const auto econ = in.crates.econ(price.origin_region, price.at_region);
    if (!econ) {
        why = "no economic region multiplier from " + price.origin_region + " to " + price.at_region;
        return std::nullopt;
    }
    price.category = crate.item_type_tags ? in.crates.category_of(*crate.item_type_tags) : nullptr;
    if (!price.category) {
        why = "it is no commodity crate";
        return std::nullopt;
    }
    price.tier_id = price.category->tier_id;
    price.tier = price.category->tier;
    price.rarity = in.trade.rarity_for_quality(crate.quality);
    if (!price.rarity) {
        why = "its quality " + std::to_string(crate.quality) + " is no rarity";
        return std::nullopt;
    }
    price.rarity_index = static_cast<size_t>(price.rarity - in.trade.rarities().data());
    const double base = CommodityCrateCatalog::base(*price.category, price.rarity_index);
    if (!(base > 0)) {
        why = price.category->t20 + " has no base value at rarity " + std::to_string(price.rarity_index);
        return std::nullopt;
    }
    price.payout = aoc::world::crate_payout(
        base, price.category->branch, price.origin->guid == price.at->guid,
        aoc::world::node_distance_m(price.origin->location, price.at->location), *econ, turn_ins, in.reading,
        in.trade.turn_in_brackets());
    if (!aoc::world::payout_in_range(price.payout.price) || !std::isfinite(price.payout.mult)) {
        why = "its price is no amount a sale can pay";
        return std::nullopt;
    }
    return price;
}

/// What `crate_item` pays at a vendor that prices by the vendor sell chain (`Vendor::chain`): `ceil(ceil(base) x mult)`, whatever the crate's quality, origin
/// or the node's turn-ins (client evaluator, docs/trading.md "The Construction Crate Vendor"). Nothing, with `why`, for a vendor without a chain, a crate it does
/// not take, or a price no sale can pay.
inline std::optional<CratePrice> price_chain_crate(const Vendor& vendor, uint64_t crate_item, std::string& why) {
    if (!vendor.chain) {
        why = "the vendor prices no crate by the vendor sell chain";
        return std::nullopt;
    }
    if (std::find(vendor.chain->items.begin(), vendor.chain->items.end(), crate_item) == vendor.chain->items.end()) {
        why = "the vendor's sell filter does not take it";
        return std::nullopt;
    }
    CratePrice price;
    price.tier_id = vendor.tier_id;
    price.tier = vendor.tier;
    price.chain = vendor.chain->t20 + " x " + vendor.chain->modifier;
    price.payout = aoc::world::vendor_sell_payout(vendor.chain->base, vendor.chain->mult);
    if (!aoc::world::payout_in_range(price.payout.price)) {
        why = "its price is no amount a sale can pay";
        return std::nullopt;
    }
    return price;
}

/// A price's arithmetic, for the log and `!trade`: the base as the data has it and rounded up, FinalMult, the distance and both regions, the
/// turn-ins, and for a Starter crate the reading of its Clamp.
inline std::string describe(const CratePrice& price) {
    const auto& p = price.payout;
    if (!price.chain.empty())
        return fmt::format("{} = {:.2f} -> {} x {} = {:.2f} (the vendor sell chain: no distance, region or turn-in term)", price.chain, p.base, p.unit, p.mult,
                           p.price);
    const std::string base = fmt::format("{:.2f} -> {} ({}, {})", p.base, p.unit, price.rarity ? price.rarity->name : "", price.category->t20);
    if (p.same_node) return fmt::format("{} x {} at its own node = {:.1f}", base, p.mult, p.price);
    return fmt::format("{} x {:.4f} = {:.1f}: {:.1f} m (x{:.4f}) x economic region {}-{} x{} x {} for {} turn-in(s) = {:.4f}{}", base, p.mult,
                       p.price, p.distance_m, p.distance_mult, price.origin_region, price.at_region, p.econ_mult, p.turn_in_mult,
                       p.turn_ins, p.product,
                       price.category->branch == aoc::world::PayoutBranch::Starter
                           ? fmt::format(", the {} reading", aoc::world::payout_reading_name(price.reading))
                           : std::string{});
}

}  // namespace aoc::commodity_crates
