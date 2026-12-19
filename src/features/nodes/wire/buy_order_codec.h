#pragma once
// A node's buy orders (docs/buy-orders.md "Wire"): the RPCs of the mayor's Buy Orders panel and of the Requisition
// Agent's turn-in window, bit-exact against four protocol observations (design generator,
// src/protocol/tools/captured_buy_order_*; the decoders that first read them are design generator).
//
//   533 C>S ServerGetPossibleAndActiveBuyOrders(int64 NodeGuid)       [1][u64], 65 bits
//   298 S>C ClientUpdateBuyOrderData(NodeGuid, FClientBuyOrderData, FPlayerBuyOrderContributions)
//   387 C>S ServerAddBuyOrder(FBuyOrderFulfillmentData)                729 bits for two materials
//   521 C>S ServerFulfillActiveBuyOrder(NodeGuid, order FGuid, FNodeTransactionFulfillmentCombo)   733 bits for two stacks
//   189 S>C ClientOpenBuyOrderFulfillmentWindow(int64 NodeGuid)        [1][u64], 65 bits
//
// Every parameter is [1 written bit] and its leaves; a struct is flattened (rpc_parameters.h). The shapes below are
// exactly what the captures show; where a field's meaning is a reading rather than a proof, the struct says so.
//
// 298's FClientBuyOrderData is not the SDK's property order (client type layout): it is a native
// serialiser -- [i32 count] commodities, [i32 count] active orders, [i32 count] cooldowns, [i32 MaxNumSlots] --
// and the "possible" orders the client lists are the commodity recipes, sent whole with every reply.
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/rpc_parameters.h"

#include <array>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace aoc::protocol::emit {

using BuyOrderGuid = std::array<uint32_t, 4>;

/// One material slot of a recipe: the items that fit it and how many of one it takes per unit of the commodity.
struct BuyOrderRequirementWire {
    std::vector<uint64_t> options;  // item records
    int32_t quantity = 0;
    bool operator==(const BuyOrderRequirementWire&) const = default;
};

/// A CommodityRecipeDef with its expressions evaluated (the retail reply carries them evaluated; in the CacheDB's t63 every
/// one is an integer literal): the ranges a mayor's sliders move in.
struct BuyOrderRecipeWire {
    uint64_t id = 0;
    uint16_t min_quantity = 0, max_quantity = 0;  // units of the commodity (the Quantity slider)
    uint8_t min_days = 0, max_days = 0;           // the Duration slider
    uint16_t min_reward = 0, max_reward = 0;      // copper paid per unit (the PurchasePrice slider)
    int32_t min_cost = 0, max_cost = 0;           // the range of an order's NodeCost
    uint16_t min_limit = 0, max_limit = 0;        // the ContributionLimit slider
    std::vector<BuyOrderRequirementWire> requirements;
    bool operator==(const BuyOrderRecipeWire&) const = default;
};

struct BuyOrderCommodityWire {
    uint64_t item = 0;     // the item the commodity produces (FCommodityDefRecordBase.CommodityProducedId)
    uint8_t category = 0;  // ECommodityCategory
    std::vector<BuyOrderRecipeWire> recipes;
    bool operator==(const BuyOrderCommodityWire&) const = default;
};

struct BuyOrderMaterialWire {
    uint64_t item = 0;
    int32_t quantity = 0;
    bool operator==(const BuyOrderMaterialWire&) const = default;
};

/// One active order as 298 carries it (an element of FClientBuyOrderData::ActiveBuyOrders, key first).
struct BuyOrderWire {
    BuyOrderGuid id{};
    uint64_t commodity = 0, recipe = 0, reward = 0;
    int64_t created = 0;  // unix seconds (TimeCreated)
    std::vector<BuyOrderMaterialWire> materials;
    int32_t limit = 0;     // ContributionLimit: the most one player contributes per window
    int32_t requested = 0; // units asked for
    int32_t fulfilled = 0; // VisiblyFulfilled: units delivered (a turn-in of two combinations moved it 2 -> 4)
    int64_t cost = 0;      // NodeCost
    int32_t reward_quantity = 0;
    int32_t remaining = 0; // TimeRemainingSeconds
    int32_t expiry = 0;    // ExpirationTimeInSeconds, unix seconds
    int32_t unknown = 0;   // 0 in all 23 captured orders
    bool operator==(const BuyOrderWire&) const = default;
};

struct BuyOrderCooldownWire {
    uint64_t key = 0, recipe = 0;
    std::vector<std::pair<uint64_t, int64_t>> materials;  // material item -> cooldown end
    bool operator==(const BuyOrderCooldownWire&) const = default;
};

struct BuyOrderContributionWire {
    BuyOrderGuid order{};
    int32_t units = 0;
    bool operator==(const BuyOrderContributionWire&) const = default;
};

/// 298's whole parameter list.
struct BuyOrderUpdateWire {
    int64_t node = 0;
    std::vector<BuyOrderCommodityWire> commodities;
    std::vector<BuyOrderWire> orders;
    std::vector<BuyOrderCooldownWire> cooldowns;
    int32_t max_slots = 0;
    /// FPlayerBuyOrderContributions: written (true) in every captured reply, even with no contribution yet.
    bool has_contributions = true;
    std::vector<BuyOrderContributionWire> contributions;
    int32_t refresh = 0;  // RefreshContributionsTime, unix seconds
    bool operator==(const BuyOrderUpdateWire&) const = default;
};

/// 387: the order a mayor schedules, FBuyOrderFulfillmentData in property order (the Materials array carries a u16 count here).
struct BuyOrderRequestWire {
    int64_t created = 0;  // 0 in all ten captures: the server stamps it
    uint64_t commodity = 0, recipe = 0, reward = 0;
    std::vector<BuyOrderMaterialWire> materials;
    int32_t limit = 0;
    uint8_t times_increased = 0;
    int32_t fulfilled = 0;
    int32_t requested = 0;
    int64_t cost = 0;
    int32_t reward_quantity = 0;
    int32_t remaining = 0;  // the duration the Duration slider chose, seconds (691200 = 8 days in all ten)
    int32_t expiry = 0;     // 0 in all ten: the server stamps it
    bool operator==(const BuyOrderRequestWire&) const = default;
};

/// One element of FNodeTransactionFulfillmentCombo::ItemCombination (FItemQuantityAndLocation).
struct BuyOrderItemWire {
    BuyOrderGuid instance{};
    int32_t quantity = 0;
    uint8_t location = 0;  // EItemLocation, 5 bits; 11 and 12 in the captures (backpack, resource bag)
    bool operator==(const BuyOrderItemWire&) const = default;
};

/// 521.
struct BuyOrderFulfilWire {
    int64_t node = 0;
    BuyOrderGuid order{};
    std::vector<BuyOrderItemWire> items;
    int32_t original = 0;  // OriginalNumToFulfill: how many combinations the stacks make
    int32_t adjusted = 0;  // AdjustedNumToFulfill: 0 in all three captures
    BuyOrderGuid transaction{};
    bool operator==(const BuyOrderFulfilWire&) const = default;
};

class BuyOrderCodec {
public:
    // AAoCPlayerController's table (net_function_table.inc, base 117; the captured field indices agree).
    static constexpr uint32_t kOrdersRequestField = 533;   // ServerGetPossibleAndActiveBuyOrders
    static constexpr uint32_t kUpdateField = 298;          // ClientUpdateBuyOrderData
    static constexpr uint32_t kAddOrderField = 387;        // ServerAddBuyOrder
    static constexpr uint32_t kFulfilField = 521;          // ServerFulfillActiveBuyOrder
    static constexpr uint32_t kOpenWindowField = 189;      // ClientOpenBuyOrderFulfillmentWindow
    static constexpr uint32_t kRejectionField = 128;       // ClientBuyOrderFulfillmentRejection: never captured, derived

    // Bounds for an untrusted payload: counts are checked against the bits that are left, and these cap what a
    // count may ask this server to reserve. Retail's own: 36 commodities, 69 recipes, 2 requirements of 2 to 10 options.
    static constexpr size_t kMaxItems = 64;       // stacks in one 521
    static constexpr size_t kMaxMaterials = 8;    // materials in one 387

    /// 533 and 189: [1][u64 NodeGuid]. nullopt on a truncated payload; a parameter the client left at its default
    /// is node 0.
    static std::optional<int64_t> read_node(const uint8_t* data, size_t bit_count, size_t pos);
    static BunchWriter node_parameters(int64_t node);
    static BunchWriter open_window_parameters(int64_t node) { return node_parameters(node); }

    /// 298, bit-exact against three captured replies (test_buy_order_codec; the two others carry the same commodity block).
    static BunchWriter update_parameters(const BuyOrderUpdateWire& update);
    static std::optional<BuyOrderUpdateWire> read_update(const uint8_t* data, size_t bit_count, size_t pos);

    /// 387, bit-exact against ten captured requests. nullopt on a truncated payload or one with bits left over.
    static std::optional<BuyOrderRequestWire> read_add_order(const uint8_t* data, size_t bit_count, size_t pos);
    static BunchWriter add_order_parameters(const BuyOrderRequestWire& request);

    /// 521, bit-exact against three captured requests.
    static std::optional<BuyOrderFulfilWire> read_fulfil(const uint8_t* data, size_t bit_count, size_t pos);
    static BunchWriter fulfil_parameters(const BuyOrderFulfilWire& request);

    /// 128 ClientBuyOrderFulfillmentRejection(FGuid RequestedBuyOrderGuid, FNodeTransactionFulfillmentCombo): DERIVED,
    /// never captured -- the same flattening 521 shows, a parameter list of one FGuid and the same combo.
    static BunchWriter rejection_parameters(const BuyOrderGuid& order, const BuyOrderFulfilWire& request);

private:
    static void write_combo(BunchWriter& w, const BuyOrderFulfilWire& request);
};

}  // namespace aoc::protocol::emit
