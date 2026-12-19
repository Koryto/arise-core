#pragma once
// A node's buy orders and what each player has delivered to them (node.buy_orders and node.buy_order_contributions, migration
// 62, docs/buy-orders.md "Storage"), read and written through the node.buy_order* functions of migration 168. Domain objects in
// (features/nodes/data/buy_order.h).
//
// `fulfil` is `static` and takes the caller's open transaction. A turn-in is ONE transaction across four systems -- the
// items leave the player's bags (item.replace_inventory), the player is paid Node_Currency (economy.adjust), and this store raises
// the order's filled count, the player's contribution and the node's stockpile -- so `fulfil` is the companion of the inventory
// save (PostgresInventoryRepository::with_companion, CharacterPersistence::store_with_money's `also`), as a guild's creation is
// the scroll's (docs/persistence.md "Node writes").
//
// The order's own count is guarded by node.buy_order_fill, which locks the order's row before it reads `filled`: two concurrent
// turn-ins add up, and the one that would pass `requested` is refused.
#include "features/nodes/data/buy_order.h"
#include "storage/postgres/connection.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::storage::pg {

/// A fulfilment the database refused, and why. Thrown from inside the caller's transaction, which then rolls back whole.
class BuyOrderRefused : public DatabaseError {
public:
    enum class Reason {
        Gone,   // no such order, not this node's, or it has expired
        Full,   // `units` would take the order past what was requested
        Limit,  // `units` would take the player past the order's per-player limit
    };
    BuyOrderRefused(Reason reason, const std::string& what) : DatabaseError(what), reason_(reason) {}
    Reason reason() const { return reason_; }

private:
    Reason reason_;
};

/// One turn-in's effect on the buy-order tables.
struct BuyOrderFulfilment {
    std::string order;      // BuyOrder::id
    std::string character;  // who delivers
    int64_t node = 0;       // the order's node: a turn-in names it, and an order of another node is gone
    uint64_t item = 0;      // the commodity's item: the stockpile's key
    int32_t units = 0;      // > 0
    int32_t limit = 0;      // the order's per-player limit
    int64_t now = 0;        // unix seconds
};

/// The rows as the transaction left them: what memory adopts after the commit.
struct BuyOrderFulfilled {
    int32_t filled = 0;       // the order's units delivered
    int32_t contributed = 0;  // the character's units in its current window
    int64_t window_start = 0;
    int32_t stock = 0;        // the node's stock of the item
};

class BuyOrderStore {
public:
    explicit BuyOrderStore(Database& database) : database_(database) {}

    struct Snapshot {
        std::vector<aoc::world::BuyOrder> orders;  // unexpired at `now`, filled ones included (their materials are cooling down), oldest first
        std::map<std::string, std::map<std::string, aoc::world::BuyOrderContribution>> contributions;  // order -> character
    };
    /// Every order that has not expired, the filled ones too (BuyOrders derives the materials' cooldowns from them, docs/buy-orders.md
    /// "Cooldowns"), with the contributions of those that can still be filled. Read once at start-up into BuyOrders.
    Snapshot load_open(int64_t now);

    /// The order, on its own transaction, with its reserve (`order.reserved` > 0) taken from the node's treasury in the same one
    /// (node.adjust_copper, booked buy_order_reserve with the mayor as the party): the stored treasury after it, nothing when no
    /// reserve was taken. Throws DatabaseError (23503: the mayor does not exist; 23505: the id is taken; AR001: the treasury holds
    /// less than the reserve), and then nothing is stored.
    std::optional<int64_t> add(const aoc::world::BuyOrder& order);

    /// Raises the order's filled count, the character's contribution and the node's stock of the commodity by `units`, on the
    /// caller's transaction. Throws BuyOrderRefused, nothing changed, when the order is gone, would be over-filled or the
    /// character is over its limit; the function holds the order's row lock, so concurrent callers cannot get past it.
    static BuyOrderFulfilled fulfil(Session& session, const BuyOrderFulfilment& fulfilment);

    /// What a sweep did: the orders it deleted and, per node, the copper that returned to its treasury and the stored total after.
    struct Swept {
        std::vector<std::string> ids;
        struct Refund {
            int64_t node = 0;
            int64_t copper = 0;    // the unspent reserves of the node's swept orders (aoc::world::buy_order_refund)
            int64_t treasury = 0;  // the node's stored copper after them
        };
        std::vector<Refund> refunds;  // one per node that got anything back
    };
    /// Deletes every order that has expired (its contributions go with it; a filled one stays until then) and, in the same transaction,
    /// returns the unspent share of each one's reserve to its node's treasury (booked buy_order_refund).
    Swept sweep(int64_t now);

private:
    Database& database_;
};

}  // namespace aoc::storage::pg
