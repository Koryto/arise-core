#pragma once
// A node's buy orders at runtime (docs/buy-orders.md): the mayor's 387 schedules one, 533 asks for a node's possible and active
// orders and is answered with a 298 from a cache, and the Requisition Agent's turn-in (521) takes the materials from a player's
// bags, pays them in Node_Currency and puts the commodity in the node's stockpile -- one transaction, which the sink commits.
//
// What a node is offered is its biome's: a recipe's AvailabilityPredicate is `GetNodeBiome() == EBiomeType::X`, so the 298 at an Anvils
// node carries the 69 Commodity_ANV_* recipes and their Anvils materials, at Winstead the 69 Riverlands ones (the captured block), and a
// 387 for a recipe the node is not offered is refused (docs/buy-orders.md "Biomes").
//
// What the server decides, never the client: the node (a 387 names none: it is the mayor's own), the price (BuyOrderCatalog::cost,
// whatever NodeCost the client wrote), the reward table, the order's id and times, how many combinations a turn-in makes (the stacks
// the client names must be held and must fit the recipe's slots, and the count is capped at what the order and the player's limit
// have left), and the payout.
//
// Nothing here touches a socket, the database or a clock: all of it goes through IBuyOrderSink, which GameServer implements
// (net/game_server/buy_orders.inl) with a relay, as MayorCommissions does. Every call is made under the server's client_mu_.
#include "features/nodes/data/buy_order.h"
#include "features/nodes/data/buy_order_catalog.h"
#include "features/nodes/storage/buy_order_store.h"
#include "features/nodes/wire/buy_order_codec.h"

#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace aoc::net {

/// What scheduling an order does to the node's treasury (AOC_BUY_ORDER_RESERVE, docs/buy-orders.md "Money").
///   Take: the order's cost is taken from the treasury in the transaction that stores it (ExpenseBuyOrder; the ledger's
///         buy_order_reserve), and the share of it the undelivered units stand for returns when the order is swept
///         (aoc::world::buy_order_refund; buy_order_refund). The treasury must hold the cost, or the order is refused.
///   Gate: the treasury must hold the cost and nothing is taken -- what ten captured retail schedulings showed (the 256's copper
///         never fell), and this server's rule before round 18.
enum class BuyOrderReserve { Take, Gate };

/// A stack in a player's carried bags or settlement/global warehouse storage.
struct BuyOrderHeldStack {
    uint64_t item = 0;
    uint32_t quantity = 0;
};

/// What the sink commits for a turn-in.
struct BuyOrderTurnIn {
    std::string client_key;
    std::string character;
    aoc::world::BuyOrder order;  // as it stands before the turn-in
    int32_t units = 0;           // combinations delivered, > 0
    struct Take {
        std::string instance;
        uint32_t quantity = 0;
    };
    std::vector<Take> takes;  // the stacks the materials come from
    int64_t reward = 0;       // Node_Currency the player is paid (buy_order_node_currency: the rank's modifier included)
    int64_t reputation = 0;   // reputation with the order's node the player is paid (buy_order_reputation: 0 for a non-citizen)
    int64_t now = 0;
};

class IBuyOrderSink {
public:
    virtual ~IBuyOrderSink() = default;

    /// Every order that has not expired, filled ones included (BuyOrderStore::load_open). Throws when the store cannot answer.
    virtual aoc::storage::pg::BuyOrderStore::Snapshot load_open(int64_t now) = 0;
    /// Stores a scheduled order (BuyOrderStore::add) and, when `order.reserved` is above 0, takes that much copper from the order's
    /// node's treasury in the same transaction; memory's treasury takes the stored total after the commit. Throws when the store
    /// cannot take it or the treasury holds less than the reserve (AR001): nothing is stored then.
    virtual void store_order(const aoc::world::BuyOrder& order) = 0;
    /// Deletes expired orders and returns their ids (BuyOrderStore::sweep); the unspent share of each one's reserve
    /// (aoc::world::buy_order_refund) returns to its node's treasury in the same transaction. Throws.
    virtual std::vector<std::string> sweep(int64_t now) = 0;
    /// The node treasury's copper (0 for an unknown node).
    virtual int64_t treasury_copper(int64_t node) = 0;
    /// What GetNodeBiome() answers for `node` (EBiomeType, items/biome.h): the Biome of the ZOIRecord whose city_node_id names it
    /// (NodeLayoutCatalog::biome); nullopt when none does, and such a node is offered no recipe.
    virtual std::optional<uint8_t> node_biome(int64_t node) = 0;
    /// How far the connection's character stands from the Requisition Agent `actor`, in cm; nullopt when that NPC is not open on the
    /// connection or where either stands is not known.
    virtual std::optional<double> distance_to_agent(const std::string& client_key, uint64_t actor) = 0;
    /// The stacks of the connection's backpack, resource bags, settlement warehouse at `node`, and global item storage
    /// by instance id (32 hex digits); empty when they cannot be read.
    virtual std::map<std::string, BuyOrderHeldStack> held_stacks(const std::string& client_key, int64_t node) = 0;
    /// Whether the connection's character is a citizen (or the mayor) of `node`: only they are paid reputation.
    virtual bool citizen_of(const std::string& client_key, int64_t node) = 0;
    /// ENodeReputationRank of the connection's character at `node`, 0 Peasant .. 4 Aristocrat (Noble and up are paid 1.5x).
    virtual uint8_t reputation_rank(const std::string& client_key, int64_t node) = 0;
    /// The turn-in, in ONE transaction: the stacks leave the bags, the player is paid `reward` Node_Currency and `reputation`
    /// reputation with the order's node, and BuyOrderStore::fulfil raises the order, the contribution and the node's stock. The 236
    /// Removes follow. Throws
    /// BuyOrderRefused (the database refused the fulfilment) or any other exception (nothing was stored).
    virtual aoc::storage::pg::BuyOrderFulfilled settle(const BuyOrderTurnIn& turn_in) = 0;
    /// The payout after settle (retail's order: 236, 298, then OwnerInfo's reputation, the 266 and the wallet, the reputation's 115 callout).
    virtual void announce_payment(const std::string& client_key, int64_t node, int64_t reward, int64_t reputation) = 0;
    /// One reliable RPC on the connection's PlayerController channel; false when not sent.
    virtual bool send_controller_rpc(const std::string& client_key, uint32_t field_index,
                                     const aoc::protocol::emit::BunchWriter& parameters) = 0;
    virtual int64_t now_unix() = 0;
};

class BuyOrders {
public:
    /// `catalog` and `sink` outlive the component. A `load_open` that throws leaves every node without orders and refuses every
    /// 387 and 521 for the life of the object (NodePlots' and MayorCommissions' rule: a stored state this server never read must
    /// not be shadowed by one it makes now); a 533 is still answered, with the possible orders and none active.
    BuyOrders(const aoc::world::BuyOrderCatalog& catalog, IBuyOrderSink& sink, int32_t slots = aoc::world::kBuyOrderSlots);

    /// Whether a scheduled order's cost is taken from the treasury (Take, the default) or only gated by it (BuyOrderReserve).
    void set_reserve(BuyOrderReserve reserve) { reserve_ = reserve; }
    BuyOrderReserve reserve() const { return reserve_; }

    /// A 533 (parameters at `pos`, ending at absolute bit `bit_count`): the node's 298 for this player.
    void request(const std::string& client_key, const std::string& character, const uint8_t* data, size_t bit_count, size_t pos);

    /// A 387 from a connection whose stored mayor node is `mayor_node` (0: not a mayor). Every refusal is one log line; so is a material of
    /// the order that an order of the same recipe at this node cooled less than kBuyOrderMaterialCooldownSeconds ago.
    void add_order(const std::string& client_key, const std::string& character, int64_t mayor_node, const uint8_t* data, size_t bit_count,
                   size_t pos);

    /// The Requisition Agent's window opens for this connection: remembered with the NPC's actor id and the reach F was taken from, and the
    /// 189 goes out (retail: before the client's 533). Every 521 checks the reach again and that the character is still this one.
    void open_window(const std::string& client_key, const std::string& character, int64_t node, uint64_t agent, double reach_cm);

    /// A 521. A refusal sends the client a ClientBuyOrderFulfillmentRejection (derived, never captured) and one log line.
    void fulfil(const std::string& client_key, const std::string& character, const uint8_t* data, size_t bit_count, size_t pos);

    /// A connection is gone.
    void forget(const std::string& client_key) { windows_.erase(client_key); }

    /// Deletes expired orders (a filled one stays: its materials cool down), at most every kSweepSeconds.
    void tick();
    static constexpr int64_t kSweepSeconds = 60;

    /// The node's open orders, oldest first (a copy), for the tests and the log.
    std::vector<aoc::world::BuyOrder> orders(int64_t node) const;
    /// What `character` has put into `order` that still counts at `now`.
    int32_t contributed(const std::string& order, const std::string& character, int64_t now) const;

    /// The catalog as 298 carries it to a node of `biome`: the recipes offered there, in the file's order, and no commodity none of
    /// whose recipes is. Riverlands is the captured block bit for bit; no biome is none.
    static std::vector<aoc::protocol::emit::BuyOrderCommodityWire> commodities_wire(const aoc::world::BuyOrderCatalog& catalog,
                                                                                   const std::optional<uint8_t>& biome);

    /// The most transaction ids remembered, to refuse a replayed 521 (FBuyOrderTransaction.TransactionId).
    static constexpr size_t kRememberedTransactions = 256;

private:
    /// The node's 298 for `character`: its commodity block, open orders, the character's contributions and the cooldowns of the materials
    /// its orders (filled ones too) used less than kBuyOrderMaterialCooldownSeconds ago.
    aoc::protocol::emit::BuyOrderUpdateWire update_for(int64_t node, const std::string& character, int64_t now) const;
    /// commodities_wire for `biome`, built once per biome the catalog offers anything at; empty for any other.
    const std::vector<aoc::protocol::emit::BuyOrderCommodityWire>& commodities_at(const std::optional<uint8_t>& biome) const;
    /// A 298 to every connection whose window is open on `node`, and to `also` (the mayor's, which holds none).
    void push_update(int64_t node, const std::string& also, const std::string& also_character, int64_t now);
    bool send_update(const std::string& client_key, const std::string& character, int64_t node, int64_t now);
    void reject(const std::string& client_key, const aoc::protocol::emit::BuyOrderFulfilWire& request);
    aoc::world::BuyOrder* find(int64_t node, const std::string& id);

    const aoc::world::BuyOrderCatalog& catalog_;
    IBuyOrderSink& sink_;
    int32_t slots_;
    BuyOrderReserve reserve_ = BuyOrderReserve::Take;
    std::map<uint8_t, std::vector<aoc::protocol::emit::BuyOrderCommodityWire>> commodities_;  // EBiomeType -> what its nodes are offered
    std::map<int64_t, std::vector<aoc::world::BuyOrder>> orders_;
    std::map<std::string, std::map<std::string, aoc::world::BuyOrderContribution>> contributions_;  // order -> character
    struct Window {
        int64_t node = 0;
        std::string character;
        uint64_t agent = 0;   // the Requisition Agent's actor ObjectId
        double reach_cm = 0;  // how far a turn-in is taken from (the ICD's radius and tolerance, as F)
    };
    std::map<std::string, Window> windows_;  // connection -> the Requisition Agent window it holds open
    std::deque<aoc::protocol::emit::BuyOrderGuid> transactions_;
    int64_t next_sweep_ = 0;
    bool unavailable_ = false;
};

}  // namespace aoc::net
