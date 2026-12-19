#pragma once
// What a mayor may order (docs/buy-orders.md "Biomes"; design/buy-order-commodities.json, written by
// design generator from the client's CacheDB and checked against retail's own
// ClientUpdateBuyOrderData): the 36 commodities, each with its recipes for every biome -- the ranges the Quantity,
// Duration, PurchasePrice and ContributionLimit sliders move in, the material slots (the items that fit each and how
// many one unit takes), and the biomes the recipe's AvailabilityPredicate offers it at (`GetNodeBiome() ==
// EBiomeType::X`: 69 recipes a biome, the Anvils' Commodity_ANV_* at TabletopMountains, the Riverlands' at Riverlands).
//
// The rules a scheduled order must meet, and the price the server gives it, are here too, so that the codec, the
// service and the tests read one definition.
#include "features/nodes/data/buy_order.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::world {

struct BuyOrderRequirement {
    std::vector<uint64_t> options;  // item records that fit this slot
    int32_t quantity = 0;           // of one of them per unit of the commodity
    bool operator==(const BuyOrderRequirement&) const = default;
};

struct BuyOrderRecipe {
    uint64_t id = 0;
    uint64_t commodity = 0;  // the item it produces
    int32_t min_quantity = 0, max_quantity = 0;
    int32_t min_days = 0, max_days = 0;
    int32_t min_reward = 0, max_reward = 0;
    int32_t min_cost = 0, max_cost = 0;
    int32_t min_limit = 0, max_limit = 0;
    std::vector<BuyOrderRequirement> requirements;
    /// EBiomeType values (items/biome.h) its AvailabilityPredicate holds at: one region's, or Desert and Highlands for the
    /// Sandsquall's Commodity_SAN_* (design/buy-order-commodities.json "biomes").
    std::vector<uint8_t> biomes;

    /// Whether a node whose GetNodeBiome() is `biome` is offered this recipe; never at a node of no known biome.
    bool offered_at(const std::optional<uint8_t>& biome) const;
};

struct BuyOrderCommodity {
    uint64_t item = 0;           // CommodityProducedId
    uint64_t commodity_def = 0;  // one CommodityDef that produces it (two share Commodity_Materials_T1's item); the stockpile is keyed by `item`
    std::string name;
    uint8_t category = 0;        // ECommodityCategory
    std::vector<BuyOrderRecipe> recipes;
};

/// What a mayor chose with the sliders and the material dropdowns.
struct BuyOrderChoice {
    std::vector<BuyOrderMaterial> materials;
    int32_t quantity = 0;
    int32_t reward = 0;            // Node_Currency per unit
    int32_t limit = 0;
    int64_t duration_seconds = 0;
};

class BuyOrderCatalog {
public:
    /// Throws std::runtime_error when the file cannot be read or is malformed.
    static BuyOrderCatalog load(const std::filesystem::path& path);

    bool empty() const { return commodities_.empty(); }
    const std::vector<BuyOrderCommodity>& commodities() const { return commodities_; }
    /// The recipe `id`, under the first commodity that lists it.
    const BuyOrderRecipe* recipe(uint64_t id) const;
    /// The recipe `id` as `commodity` (an item: BuyOrderCommodity::item) lists it; nullptr when that commodity does not. One recipe
    /// is listed by two commodities: retail's Commodity_Clothes_T1 names Commodity_JUN_Clothes_T2_2 (Cotton Clothes) where its other
    /// regions name their T1_2 (Linen Clothes), and Commodity_Clothes_T2 names it too (CacheDB t62; JUN_Clothes_T1_2 is listed by none).
    const BuyOrderRecipe* recipe(uint64_t id, uint64_t commodity) const;

    /// Why `choice` is no order of `recipe`, or "" when it is one: every material in its slot and in its quantity, and every
    /// slider inside the recipe's range.
    static std::string check(const BuyOrderRecipe& recipe, const BuyOrderChoice& choice);

    /// The NodeCost of an order: the client's own FUN_14658c4c0 (protocol notes), the price its menu shows as "Total
    /// Reserve Required:" and writes into the 387 (docs/buy-orders.md "Price"). R3 is a third of the recipe's cost range, cut in
    /// integers; each of the three sliders -- the quantity and the price at their position in their range, the duration (in whole
    /// days) at its distance from the longest -- adds trunc(float32(position) / float32(span) * float32(R3)), or 0 when its range is
    /// empty; the sum plus the recipe's lowest cost is held to the recipe's cost range. Retail's server body is a stub, so the
    /// client's float32 is the formula: integer thirds were a copper higher at 248 of the 1451 quantity positions of the 109 recipes of
    /// 50..1500 units and 10000..50000 cost. Bit-exact against all 29 captured orders (every slider at an end but one, 102 of 10..300 units, cost 55125).
    static int64_t cost(const BuyOrderRecipe& recipe, int32_t quantity, int32_t reward, int64_t duration_seconds);

private:
    std::vector<BuyOrderCommodity> commodities_;
    std::map<uint64_t, std::vector<std::pair<size_t, size_t>>> recipes_;  // recipe -> every (commodity, index) that lists it
};

}  // namespace aoc::world
