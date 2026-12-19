#pragma once
// A plot's own building/expansion state, kept across a restart
// (world::NodePlotState, protocol notes "Plot model"). One
// row per (node, plot) plus one row per purchased rank, the same "domain
// object in, one transaction per write" shape loot_pile_store.h already
// uses for a pile and its items.
//
// Also a node's own inventory (world::NodeInventory, migration 15,
// protocol notes "Buildings tab"): `save()` writes it inside
// the same transaction as the plot row it is called with, so
// purchase_building's debit and its plot transition both land or neither
// does; `save_inventory()` is the standalone write `!nodeinv` uses when no
// plot is involved.
#include "storage/postgres/connection.h"
#include "storage/postgres/money_tag.h"
#include "features/nodes/data/node_inventory.h"
#include "features/plots/data/node_plot_state.h"

#include <cstdint>
#include <map>
#include <optional>
#include <utility>

namespace aoc::storage::pg {

class NodePlotStore {
public:
    explicit NodePlotStore(Database& database) : database_(database) {}

    // Every plot this database has ever recorded a non-default state for,
    // keyed (node, plot); a plot with no entry here is the plot's own
    // design default (NodeLayoutCatalog::default_plot_state).
    std::map<std::pair<int64_t, int64_t>, aoc::world::NodePlotState> load_all();

    // The whole row: replaced whole (delete, then re-insert with its
    // purchased ranks) or removed outright for `state == nullptr` -- back to
    // the plot's own design default, the same "no row means default" rule
    // `load_all()` reads by. `inventory` (nullptr = inventory untouched)
    // writes inside this SAME transaction -- a purchase's debit and its plot
    // transition both land or neither does. What the inventory writes: its ITEMS, replaced whole (a commodity
    // quantity, no money), and the COPPER as a debit of `copper_debit` (>= 0) through node.adjust_copper -- the
    // inventory's own `copper` field is not written, so a credit that committed after the caller planned the purchase
    // survives it. AR001 when the node holds less than `copper_debit`. Returns the stored copper after the debit (what
    // memory adopts; 0 when `inventory` is nullptr).
    int64_t save(int64_t node, int64_t plot, const aoc::world::NodePlotState* state,
                 const aoc::world::NodeInventory* inventory = nullptr, int64_t copper_debit = 0);

    // The same write on a transaction the caller already opened, with none of its own: a crate leaving a character's
    // back and the plot's contribution it pays for commit together (PostgresInventoryRepository::with_companion,
    // docs/persistence.md "Node writes").
    static int64_t write(Session& session, int64_t node, int64_t plot, const aoc::world::NodePlotState* state,
                         const aoc::world::NodeInventory* inventory = nullptr, int64_t copper_debit = 0);

    // Every node this database has ever recorded a non-default inventory
    // for -- a node with no entry here holds nothing (0 copper, no items),
    // the same "no row means default" rule `load_all()` follows for a plot.
    std::map<int64_t, aoc::world::NodeInventory> load_inventories();

    // The whole inventory, replaced whole, on its own transaction -- `!nodeinv`'s own writes, which touch no plot row.
    // A GM tool that SETS the copper: one node.adjust_copper(target - stored) under the row lock, so it overrides a
    // credit that committed before it. No gameplay path calls it. `tag` is the ledger row of that delta (gm_node_set, the actor).
    void save_inventory(int64_t node, const aoc::world::NodeInventory& inventory, const MoneyTag& tag);

    // One payout of Node Resource Generation (docs/settlement-building-boons.md): every item of `gifts` (each > 0) added to the
    // node's stockpile in ONE transaction, each only up to `cap` (> 0): an item already holding `cap` or more takes nothing. As the
    // buy orders' increment (BuyOrderStore::fulfil), a delta-0 node.adjust_copper first creates a missing node_inventories row and
    // locks it, so the read of each item holds until the commit; then one upsert per item that takes something. All of it is one call of node.node_stock_add (migration 165). Returns, per item
    // of `gifts`, what it took and holds after. Touches no copper and no other item; std::invalid_argument before any write for an
    // empty `gifts`, a quantity below 1 or a cap below 1.
    std::map<int64_t, aoc::world::NodeStockAdded> add_stock(int64_t node, const std::map<int64_t, int32_t>& gifts, int32_t cap);

    // Adds `amount` (> 0) to the node's copper in ONE statement (node.adjust_copper: a node without a row gets one,
    // a total past int64 raises 22003 and rolls the caller's transaction back, migration 63) and returns the stored total -- the station tax's credit (perf audit
    // finding 10). Atomic: no read-modify-write window, no delete + insert. It runs on the caller's transaction, the
    // fee of the craft that paid it (StationCraft, ProcessingJobs: docs/persistence.md "Node writes"). `tag` is the
    // money ledger's reason and other side for the credit (economy.money_ledger, migration 131).
    static int64_t credit_copper(Session& session, int64_t node, int64_t amount, const MoneyTag& tag);

    // Takes `amount` (> 0) from the node's copper in ONE statement that refuses to go below zero, and returns the
    // stored total -- a mayoral commission's price, stored with the commission it buys. Throws a DatabaseError with
    // kInsufficientFunds (AR001) when the node holds less or has no row; nothing changed then.
    static int64_t debit_copper(Session& session, int64_t node, int64_t amount, const MoneyTag& tag);

    // The GM's treasury grant or take (`!nodegold`): `delta` copper added (> 0) or taken (< 0) as ONE statement on a
    // session of its own (it commits itself), through credit_copper / debit_copper, and the stored total after it.
    // Nothing when the node holds less than a debit asks (AR001, nothing changed); the other failures throw as the two
    // do (a delta of 0, a debit past int32, a total past int64).
    std::optional<int64_t> adjust_copper(int64_t node, int64_t delta, const MoneyTag& tag);

private:
    // The node's items replaced whole (deleted, re-inserted) on an already-open session; the node's row exists
    // (node.adjust_copper made it) before this runs.
    static void write_items(Session& session, int64_t node, const aoc::world::NodeInventory& inventory);

    Database& database_;
};
}  // namespace aoc::storage::pg
