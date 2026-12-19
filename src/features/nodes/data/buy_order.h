#pragma once
// A node's buy orders as state (docs/buy-orders.md): what the mayor scheduled, how much of it players have delivered,
// and what each player has put in. Value types only -- the rules are BuyOrderCatalog's, the cache BuyOrders', the rows
// BuyOrderStore's.
#include <cstdint>
#include <string>
#include <vector>

namespace aoc::world {

inline constexpr int64_t kSecondsPerDay = 86400;

/// RewardId of every captured order: 387 x10 (Joeva's mayor), 298 x24 (Winstead, Joeva). The recipe's own
/// RewardTypeId is not on the wire; this one is, and it never varies.
inline constexpr uint64_t kBuyOrderRewardTable = 0x5429e436d1c2001aULL;

// What a turn-in pays, from the recipe's RewardTypeId = kBuyOrderRewardTable, the record RewardTable_Commodity_Base (CacheDB table 255,
// `python3 -I design generator --tables 255`): two containers --
//   * always: Node_Currency 0x5429e4be54e80001 = GetRewardQuantity(1) x RankModifier, which is 1.5 at the Noble or Aristocrat rank of the
//     player's reputation with the node and 1.0 below;
//   * only if Node_IsPlayerCitizenOfNode(player, node): the "Node Reputation" currency 0x5429e4ac1dcc0000 = GetRewardQuantity(1) x 25.
// GetRewardQuantity(1) is the order's reward_quantity x the combinations delivered: the captured turn-in paid +20 for two combinations of
// reward_quantity 10 (docs/buy-orders.md "Money"). The same reputation currency in Player_Construction_Contribution_Reward (also
// citizen-only) is the captured +666 / +11 of a crate (protocol notes:575, fractions truncated).
inline constexpr int64_t kBuyOrderReputationPerReward = 25;
/// ENodeReputationRank Noble (3) and above get the 1.5 RankModifier (features/nodes/data/node_reputation_ranks.h: Noble 3, Aristocrat 4).
inline constexpr uint8_t kBuyOrderBonusRank = 3;

/// The Node_Currency a turn-in pays for `base` = reward_quantity x units: x1.5 from the Noble rank up, truncated.
inline constexpr int64_t buy_order_node_currency(int64_t base, uint8_t rank) { return rank >= kBuyOrderBonusRank ? base * 3 / 2 : base; }
/// The node reputation a turn-in pays for `base`: 25 per reward for a citizen (or the mayor) of the order's node, none for anyone else.
inline constexpr int64_t buy_order_reputation(int64_t base, bool citizen) { return citizen ? base * kBuyOrderReputationPerReward : 0; }

/// MaxNumSlots of the two captured nodes: Winstead 15, Joeva 20 (docs/buy-orders.md "Slots"). The per-level rule
/// (CitizenshipNodeRecordBase.MinimumBuyOrderSlots/MaximumBuyOrderSlots, grown by EBuyOrderSlotUpgradeReason) is not exported, so
/// every node has the smaller one.
inline constexpr int32_t kBuyOrderSlots = 15;

/// How long a player's contributions to one order count against the order's per-player limit: CacheDB table 36 (FBuyOrderConstantsRecord),
/// BuyOrderContributionLimitFrequencySeconds = 86400 (`python3 -I design generator --tables 36`, dumped 2026-11-24). The three captured
/// RefreshContributionsTime values (10 to 21 hours after the capture) agree.
inline constexpr int64_t kBuyOrderContributionWindowSeconds = kSecondsPerDay;

/// How long after an order is scheduled each of its materials stays unavailable for that recipe at that node (docs/buy-orders.md "Cooldowns"):
/// CacheDB table 36 FBuyOrderConstantsRecord, row BuyOrderConstants_6064631917712244736 (id 0x5429e698ecbc0000), field
/// BuyOrderMaterialCooldownDuration, Expression "50" (`python3 -I design generator --tables 36`, dumped 2026-11-24; field at
/// client type layout). The unit is not in the record: HOURS, the only one of seconds, minutes,
/// hours and days inside the capture's bracket 95 124 s < D < 278 558 s (Joeva's f195 298 lists entries for orders 95 124 s old; the newest
/// order of the tank capture, 298 f278, is 278 558 s old and has none).
inline constexpr int64_t kBuyOrderMaterialCooldownSeconds = 50 * 3600;

struct BuyOrderMaterial {
    uint64_t item = 0;
    int32_t quantity = 0;  // per unit of the commodity
    bool operator==(const BuyOrderMaterial&) const = default;
};

struct BuyOrder {
    std::string id;        // an FGuid, 32 lowercase hex digits
    int64_t node = 0;
    uint64_t commodity = 0;  // the item the commodity produces; its CommodityDef is the stockpile's key
    uint64_t recipe = 0;
    uint64_t reward = 0;
    std::vector<BuyOrderMaterial> materials;  // one per recipe requirement, in order
    int32_t requested = 0;   // units the mayor asked for
    int32_t filled = 0;      // units delivered; never above `requested`
    int32_t limit = 0;       // the most one player may deliver per window
    int32_t reward_quantity = 0;  // Node_Currency a player is paid per unit
    int64_t cost = 0;        // NodeCost
    int64_t reserved = 0;    // copper taken from the node's treasury when it was scheduled (AOC_BUY_ORDER_RESERVE=take); 0 under gate
    std::string created_by;  // the mayor's character id
    int64_t created_at = 0, expires_at = 0;  // unix seconds

    bool complete() const { return filled >= requested; }
    bool open(int64_t now) const { return !complete() && expires_at > now; }
    bool operator==(const BuyOrder&) const = default;
};

/// What returns to the node's treasury when `order` is swept (expired; a filled one stays until then, docs/buy-orders.md "Cooldowns"): the share of its reserve the units it never got
/// stand for, `reserved x (requested - filled) / requested` truncated -- all of it for an order nobody delivered to, none for a full one.
/// The delivered share is spent: the stockpile got the commodity (docs/buy-orders.md "Money"). INFERRED: retail's rule is not captured.
inline int64_t buy_order_refund(const BuyOrder& order) {
    if (order.reserved <= 0 || order.requested <= 0 || order.filled >= order.requested) return 0;
    const int64_t undelivered = order.requested - (order.filled > 0 ? order.filled : 0);
    return order.reserved * undelivered / order.requested;
}

/// A player's deliveries to one order: units counted in the window that began at `window_start`.
struct BuyOrderContribution {
    int32_t units = 0;
    int64_t window_start = 0;
    /// What still counts at `now`: the units, or none once the window is over.
    int32_t counted(int64_t now) const {
        return now >= window_start + kBuyOrderContributionWindowSeconds ? 0 : units;
    }
    bool operator==(const BuyOrderContribution&) const = default;
};

}  // namespace aoc::world
