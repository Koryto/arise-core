#ifdef NDEBUG
#undef NDEBUG
#endif
// NodePlotStore (features/plots/storage/node_plot_store.h, migrations 14/15,
// protocol notes "Plot model", "Buildings tab"): a plot's
// own building/expansion state round-trips through the database,
// purchased-rank order included; a second save replaces the row whole; a
// nullptr save deletes it (back to the plot's own design default); an
// out-of-range state is rejected before anything is written. Also a node's
// own inventory: round trip, a second save_inventory replaces it whole, and
// a rejected inventory rolls back an already-inserted plot row from the same
// save() call -- proof the two land in one transaction, not merely that an
// invalid plot state never reaches the inventory half.
//
// Skipped without AOC_DATABASE_URL, the same as every other Postgres test,
// and runs in a database of its own (aoc::test::OwnDatabase, pg_test_schema.h):
// apply_schema never touches the target database's tables, which a
// deployed server may be reading.
#include "tests/pg_test_schema.h"
#include "features/nodes/wire/node_inventory_codec.h"
#include "features/plots/storage/node_plot_store.h"
#include "storage/postgres/schema.h"

#include <cassert>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

using namespace aoc::storage::pg;
using aoc::world::NodePlotState;

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_node_plot_store: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }

    const aoc::test::OwnDatabase schema(url, "aoc_test_node_plot_store");
    Database database(schema.url());
    const auto version = apply_schema(database);
    assert(version >= 15);
    NodePlotStore store(database);

    constexpr int64_t kNode = 0x5429e82cbafb002bLL;   // Kal Torhum
    constexpr int64_t kPlot = 0x5429e4344e190088LL;   // Plot_18_Service
    constexpr int64_t kOtherPlot = 0x5429e4344e4100abLL;  // Plot_53_Service
    constexpr int64_t kThirdPlot = 0x5429e4344e3f00a9LL;  // Plot_51_Service, untouched until the one-transaction proof below

    {
        assert(store.load_all().empty());

        NodePlotState state;
        state.building = 0x63247c765692LL;
        state.state = 2;
        state.building_phase_end = 10027525;
        state.purchased = {0x5429e68ea6310007LL, 0x5429e85af7be00b8LL, 0x5429e85af7d000bbLL};
        state.expansion_state = 4;
        state.expansion = 0x5429e85c85f002e0LL;
        state.expansion_phase_end = 14229681;
        store.save(kNode, kPlot, &state);

        auto all = store.load_all();
        assert(all.size() == 1);
        const auto& got = all.at({kNode, kPlot});
        assert(got.building == state.building && got.state == state.state);
        assert(got.building_phase_end == state.building_phase_end);
        assert(got.expansion_state == state.expansion_state && got.expansion == state.expansion);
        assert(got.expansion_phase_end == state.expansion_phase_end);
        // Order kept, not merely the same set -- oldest first, never trimmed.
        assert(got.purchased == state.purchased);
        std::cout << "  [ok] round trip: every field, purchased ranks in order\n";
    }

    {
        // A second plot alongside the first -- load_all() keys by (node,
        // plot), not just plot, and does not disturb the other row.
        NodePlotState other;
        other.building = 0x5429e45e5637080aLL;
        other.state = 1;
        other.building_phase_end = 14752925;
        store.save(kNode, kOtherPlot, &other);
        assert(store.load_all().size() == 2);
        std::cout << "  [ok] a second (node, plot) row lives beside the first\n";
    }

    {
        // Replace: a second save on the same (node, plot) overwrites the row
        // whole, purchased ranks included -- not merged with the old ones.
        NodePlotState replacement;
        replacement.building = 0x63247c765692LL;
        replacement.state = 7;  // Demolition
        replacement.building_phase_end = 99999;
        replacement.purchased = {0x5429e68ea6310007LL};  // fewer than before
        store.save(kNode, kPlot, &replacement);

        const auto all = store.load_all();
        const auto& got = all.at({kNode, kPlot});
        assert(got.state == 7 && got.building_phase_end == 99999);
        assert(got.expansion_state == 0 && got.expansion == 0 && got.expansion_phase_end == 0);
        assert(got.purchased == replacement.purchased);
        std::cout << "  [ok] a second save replaces the row whole, not merges it\n";
    }

    {
        // nullptr deletes: back to the plot's own design default, i.e. no
        // row at all -- the cascade takes node_plot_expansions with it.
        store.save(kNode, kPlot, nullptr);
        const auto all = store.load_all();
        assert(all.count({kNode, kPlot}) == 0);
        assert(all.size() == 1);  // the other plot is untouched
        std::cout << "  [ok] a nullptr save deletes the row\n";
    }

    {
        // State 8 is EBuildingState_MAX's own sentinel, never a plot's real
        // state (structs.hpp:627-638) -- rejected before anything is written.
        NodePlotState bad;
        bad.state = 8;
        bool threw = false;
        try {
            store.save(kNode, kPlot, &bad);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);
        assert(store.load_all().count({kNode, kPlot}) == 0);
        std::cout << "  [ok] state 8 is rejected, nothing written\n";
    }

    // A node's own inventory (migration 15, protocol notes
    // "Buildings tab"): round trip, a second save_inventory replaces whole,
    // and a rejected inventory rolls back an already-inserted plot row from
    // the same save() call -- proof the two writes share one transaction.
    {
        using aoc::world::NodeInventory;

        assert(store.load_inventories().empty());

        NodeInventory inventory;
        inventory.copper = 23118653;
        inventory.items = {{0x5429e4345e5500feLL, 8239}, {0x5429e4345e4300fbLL, 739}};
        store.save_inventory(kNode, inventory, aoc::test::kSeedMoney);

        auto all = store.load_inventories();
        assert(all.size() == 1);
        assert(all.at(kNode).copper == inventory.copper);
        assert(all.at(kNode).items == inventory.items);
        std::cout << "  [ok] inventory round trip: copper and every item\n";

        // Replace: a second save_inventory overwrites the row whole, not
        // merged with the old items.
        NodeInventory replacement;
        replacement.copper = 22618653;
        replacement.items = {{0x5429e4345e5500feLL, 7639}};  // one item dropped entirely
        store.save_inventory(kNode, replacement, aoc::test::kSeedMoney);
        all = store.load_inventories();
        assert(all.size() == 1);
        assert(all.at(kNode).copper == replacement.copper);
        assert(all.at(kNode).items == replacement.items);
        std::cout << "  [ok] save_inventory replaces the row whole, not merges it\n";

        // save(node, kThirdPlot, VALID state, &inv) where inv is what
        // write's own check rejects (a debit < 0): the plot's own
        // insert lands first, inside the transaction -- only THEN does
        // write() throw. A bad *plot* state (state 8) would throw
        // before the inventory half ever ran and would prove nothing about a
        // shared transaction; this rejects the inventory half instead, so
        // the rollback has an already-inserted plot row to undo, and
        // catching it here actually tells the two apart.
        NodePlotState valid_state;
        valid_state.building = 0x63247c765692LL;
        valid_state.state = 2;
        NodeInventory bad_inventory;
        bool threw = false;
        try {
            store.save(kNode, kThirdPlot, &valid_state, &bad_inventory, -1);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        assert(threw);
        assert(store.load_all().count({kNode, kThirdPlot}) == 0);  // the plot insert rolled back too
        all = store.load_inventories();
        assert(all.at(kNode).copper == replacement.copper);
        assert(all.at(kNode).items == replacement.items);
        std::cout << "  [ok] a rejected inventory rolls back an already-inserted plot row too "
                     "(one transaction)\n";
    }

    // credit_copper / debit_copper (on the caller's transaction, here a one-statement session): one `copper = copper
    // +- n` statement, a node without a row gets one on a credit, the items stay, the total is not clamped at int32
    // (migration 63), a non-positive amount is refused (perf audit finding 10), a debit past the balance is AR001.
    {
        constexpr int64_t kFreshNode = 0x5429e82cbafb002cLL;
        const auto before = store.load_inventories().at(kNode);
        auto session = database.session();
        assert(NodePlotStore::credit_copper(session, kNode, 500, aoc::test::kSeedMoney) == before.copper + 500);
        auto all = store.load_inventories();
        assert(all.at(kNode).copper == before.copper + 500 && all.at(kNode).items == before.items);
        assert(NodePlotStore::credit_copper(session, kFreshNode, 7, aoc::test::kSeedMoney) == 7);
        assert(store.load_inventories().at(kFreshNode).copper == 7);
        assert(NodePlotStore::credit_copper(session, kFreshNode, 2147483647, aoc::test::kSeedMoney) == 2147483654LL);  // 7 + 2^31 - 1: no clamp (migration 63)
        bool threw = false;
        try { NodePlotStore::credit_copper(session, kNode, 0, aoc::test::kSeedMoney); } catch (const std::invalid_argument&) { threw = true; }
        assert(threw);
        assert(NodePlotStore::debit_copper(session, kNode, 200, aoc::test::kSeedMoney) == before.copper + 300);
        assert(store.load_inventories().at(kNode).copper == before.copper + 300 && store.load_inventories().at(kNode).items == before.items);
        threw = false;
        try { NodePlotStore::debit_copper(session, kNode, before.copper + 301, aoc::test::kSeedMoney); } catch (const DatabaseError& ex) { threw = ex.is(kInsufficientFunds); }
        assert(threw && store.load_inventories().at(kNode).copper == before.copper + 300);  // refused: nothing taken
        threw = false;
        try { NodePlotStore::debit_copper(session, 0x1, 1, aoc::test::kSeedMoney); } catch (const DatabaseError& ex) { threw = ex.is(kInsufficientFunds); }
        assert(threw && !store.load_inventories().contains(0x1));  // no row: refused, none made
        std::cout << "  [ok] credit_copper adds atomically, creates the row, refuses 0; debit_copper never goes below zero\n";
    }

    // Migration 63: the treasury is an int64. A credit takes a node past 2^31 and lands exactly (database and 256's codec
    // value), a debit never goes below 0 (AR001), a credit past int64 raises 22003 and changes nothing, the column's check
    // is `copper >= 0` and the migration runs again harmlessly.
    {
        constexpr int64_t kBigNode = 0x5429e82cbafb002dLL;
        constexpr int64_t kInt64Max = std::numeric_limits<int64_t>::max();
        auto session = database.session();
        assert(NodePlotStore::credit_copper(session, kBigNode, 2147483647, aoc::test::kSeedMoney) == 2147483647);
        assert(NodePlotStore::credit_copper(session, kBigNode, 2147483647, aoc::test::kSeedMoney) == 4294967294LL);  // past 2^31, not clamped
        assert(NodePlotStore::credit_copper(session, kBigNode, 5'000'000'000LL, aoc::test::kSeedMoney) == 9294967294LL);  // a credit over int32 itself
        const auto stored = store.load_inventories().at(kBigNode);
        assert(stored.copper == 9294967294LL);
        aoc::protocol::emit::NodeInventoryData wire;
        wire.node = kBigNode;
        wire.copper = stored.copper;
        const auto reply = aoc::protocol::emit::NodeInventoryCodec::encode(wire);
        const auto decoded = aoc::protocol::emit::NodeInventoryCodec::decode(reply.data(), reply.bit_pos(), 0);
        assert(decoded.has_value() && decoded->copper == 9294967294LL);
        store.save_inventory(kBigNode, stored, aoc::test::kSeedMoney);  // the GM tool holds it too
        assert(store.load_inventories().at(kBigNode).copper == 9294967294LL);
        bool threw = false;
        for (int i = 0; i < 4; ++i) NodePlotStore::debit_copper(session, kBigNode, 2147483647, aoc::test::kSeedMoney);  // debits are int32 prices
        const auto left = 9294967294LL - 4 * 2147483647LL;
        assert(store.load_inventories().at(kBigNode).copper == left);
        try { NodePlotStore::debit_copper(session, kBigNode, 2147483647, aoc::test::kSeedMoney); } catch (const DatabaseError& ex) { threw = ex.is(kInsufficientFunds); }
        assert(threw && store.load_inventories().at(kBigNode).copper == left);  // AR001: never below zero, nothing taken
        // The top of int64: exactly reachable, one more raises and leaves the balance alone.
        store.save_inventory(kBigNode, [&] { aoc::world::NodeInventory top; top.copper = kInt64Max - 1; return top; }(), aoc::test::kSeedMoney);
        assert(NodePlotStore::credit_copper(session, kBigNode, 1, aoc::test::kSeedMoney) == kInt64Max);
        threw = false;
        try { NodePlotStore::credit_copper(session, kBigNode, 1, aoc::test::kSeedMoney); } catch (const DatabaseError& ex) { threw = ex.is("22003"); }
        assert(threw && store.load_inventories().at(kBigNode).copper == kInt64Max);
        threw = false;
        try { NodePlotStore::credit_copper(session, 0x5429e82cbafb002eLL, kInt64Max, aoc::test::kSeedMoney); NodePlotStore::credit_copper(session, 0x5429e82cbafb002eLL, 1, aoc::test::kSeedMoney); }
        catch (const DatabaseError& ex) { threw = ex.is("22003"); }
        assert(threw);  // a node created at the top, then one more
        // The check: a negative balance is refused, 2^31 is not; the migration's own text runs again.
        assert(session.exec("select count(*) from pg_constraint where conrelid = 'node.node_inventories'::regclass"
                            " and contype = 'c' and pg_get_constraintdef(oid) like '%2147483647%'").integer(0, 0) == 0);
        threw = false;
        try { session.exec("update node.node_inventories set copper = -1 where node_guid = $1", {std::to_string(static_cast<uint64_t>(kBigNode))}); }
        catch (const DatabaseError& ex) { threw = ex.is("23514"); }
        assert(threw);
        for (const auto& migration : migrations())
            if (migration.version == 63) session.exec_script(migration.statements);
        assert(store.load_inventories().at(kBigNode).copper == kInt64Max);
        std::cout << "  [ok] migration 63: the treasury passes 2^31 exactly (database and 256), a debit never goes below 0, int64's top raises 22003\n";
    }

    // A purchase's save TAKES the price (a delta); the plan's own copper is not written. A credit that committed after
    // the plan was read survives, the save returns the stored balance, and a price the node cannot pay is AR001 with the
    // plot row rolled back too.
    {
        const auto before = store.load_inventories().at(kNode);
        auto session = database.session();
        assert(NodePlotStore::credit_copper(session, kNode, 40, aoc::test::kSeedMoney) == before.copper + 40);  // lands after the plan below
        NodePlotState purchase;
        purchase.building = 0x63247c765692LL;
        purchase.state = 1;
        aoc::world::NodeInventory planned = before;  // the plan: price 100 taken, one item gone
        planned.copper -= 100;
        planned.items.clear();
        assert(store.save(kNode, kThirdPlot, &purchase, &planned, 100) == before.copper + 40 - 100);
        const auto after = store.load_inventories().at(kNode);
        assert(after.copper == before.copper + 40 - 100 && after.items.empty());
        assert(store.load_all().count({kNode, kThirdPlot}) == 1);
        auto next = purchase;
        next.state = 2;
        bool threw = false;
        try { store.save(kNode, kThirdPlot, &next, &planned, after.copper + 1); } catch (const DatabaseError& ex) { threw = ex.is(kInsufficientFunds); }
        assert(threw && store.load_inventories().at(kNode).copper == after.copper);
        assert(store.load_all().at({kNode, kThirdPlot}).state == 1);  // the plot row rolled back with the refusal
        store.save(kNode, kThirdPlot, nullptr);
        std::cout << "  [ok] a purchase debits the price: a concurrent credit survives, the stored balance is returned, AR001 rolls the plot back\n";
    }

    // adjust_copper (`!nodegold`): one credit or debit on a session of its own, the stored total back, nullopt for a debit
    // the node cannot cover (AR001, nothing changed, no row made), a delta of 0 refused, a total past int64 raising 22003
    // like credit_copper does -- and the other copper-holding node untouched.
    {
        constexpr int64_t kGrantNode = 0x5429e82cbafb002fLL;
        constexpr int64_t kInt64Max = std::numeric_limits<int64_t>::max();
        const auto kal_before = store.load_inventories().at(kNode);
        assert(!store.load_inventories().contains(kGrantNode));

        // A credit makes the row, a second one adds, the stored total is what comes back.
        assert(store.adjust_copper(kGrantNode, 500, aoc::test::kSeedMoney) == std::optional<int64_t>(500));
        assert(store.adjust_copper(kGrantNode, 250, aoc::test::kSeedMoney) == std::optional<int64_t>(750));
        assert(store.load_inventories().at(kGrantNode).copper == 750);

        // A debit takes exactly that much, down to zero but not below.
        assert(store.adjust_copper(kGrantNode, -200, aoc::test::kSeedMoney) == std::optional<int64_t>(550));
        assert(store.load_inventories().at(kGrantNode).copper == 550);
        assert(store.adjust_copper(kGrantNode, -551, aoc::test::kSeedMoney) == std::nullopt);              // AR001: nothing taken
        assert(store.load_inventories().at(kGrantNode).copper == 550);
        assert(store.adjust_copper(kGrantNode, -550, aoc::test::kSeedMoney) == std::optional<int64_t>(0));
        assert(store.adjust_copper(kGrantNode, -1, aoc::test::kSeedMoney) == std::nullopt);
        assert(store.load_inventories().at(kGrantNode).copper == 0);

        // A node without a row: the debit is refused and makes none.
        assert(store.adjust_copper(0x2, -1, aoc::test::kSeedMoney) == std::nullopt);
        assert(!store.load_inventories().contains(0x2));

        // A delta of 0 is a caller's bug, not a refusal.
        bool threw = false;
        try { store.adjust_copper(kGrantNode, 0, aoc::test::kSeedMoney); } catch (const std::invalid_argument&) { threw = true; }
        assert(threw && store.load_inventories().at(kGrantNode).copper == 0);

        // Past int64 the statement raises and the balance stays; a debit past one int32 price is invalid_argument (not a refusal).
        assert(store.adjust_copper(kGrantNode, kInt64Max, aoc::test::kSeedMoney) == std::optional<int64_t>(kInt64Max));
        threw = false;
        try { store.adjust_copper(kGrantNode, 1, aoc::test::kSeedMoney); } catch (const DatabaseError& ex) { threw = ex.is("22003"); }
        assert(threw && store.load_inventories().at(kGrantNode).copper == kInt64Max);
        threw = false;
        try { store.adjust_copper(kGrantNode, -(2147483647LL + 1), aoc::test::kSeedMoney); } catch (const std::invalid_argument&) { threw = true; }
        assert(threw && store.load_inventories().at(kGrantNode).copper == kInt64Max);

        const auto kal_after = store.load_inventories().at(kNode);
        assert(kal_after.copper == kal_before.copper && kal_after.items == kal_before.items);
        std::cout << "  [ok] adjust_copper: credit makes the row, debit stops at zero (AR001 -> nullopt), 0 throws, int64 top raises\n";
    }

    {
        // Node Resource Generation's payout (NodePlotStore::add_stock, docs/settlement-building-boons.md): every item in one
        // transaction, each up to the cap; a node without a row gets one (copper 0); an item at or past the cap takes nothing and
        // keeps what it holds; a refusal writes nothing.
        constexpr int64_t kGenNode = 0x5429e82cbafb0031LL;
        constexpr int64_t kBricks = 0x5429e4345e5500feLL, kTools = 0x5429e4345e4300fbLL, kWeapons = 0x5429e4345e9b010aLL;
        using Added = std::map<int64_t, aoc::world::NodeStockAdded>;
        assert(!store.load_inventories().contains(kGenNode));
        auto added = store.add_stock(kGenNode, {{kBricks, 1}, {kTools, 1}, {kWeapons, 1}}, 2147483647);
        assert((added == Added{{kBricks, {1, 1}}, {kTools, {1, 1}}, {kWeapons, {1, 1}}}));
        auto held = store.load_inventories().at(kGenNode);
        assert(held.copper == 0 && (held.items == std::map<int64_t, int32_t>{{kBricks, 1}, {kTools, 1}, {kWeapons, 1}}));
        added = store.add_stock(kGenNode, {{kBricks, 50}}, 30);                // to the cap: 29 of 50
        assert((added == Added{{kBricks, {29, 30}}}));
        added = store.add_stock(kGenNode, {{kBricks, 50}, {kTools, 2}}, 30);   // at the cap: none; Tools 1 -> 3
        assert((added == Added{{kBricks, {0, 30}}, {kTools, {2, 3}}}));
        added = store.add_stock(kGenNode, {{kBricks, 1}}, 10);                 // past a lower cap (a buy order went past): kept
        assert((added == Added{{kBricks, {0, 30}}}));
        held = store.load_inventories().at(kGenNode);
        assert((held.items == std::map<int64_t, int32_t>{{kBricks, 30}, {kTools, 3}, {kWeapons, 1}}));
        using Ask = std::pair<std::map<int64_t, int32_t>, int32_t>;
        for (const auto& [gifts, cap] : std::vector<Ask>{{{}, 10}, {{{kBricks, 0}}, 10}, {{{kTools, 1}}, 0}, {{{kTools, 1}, {kWeapons, -1}}, 10}}) {
            bool threw = false;
            try { store.add_stock(kGenNode, gifts, cap); } catch (const std::invalid_argument&) { threw = true; }
            assert(threw);
        }
        assert(store.load_inventories().at(kGenNode).items == held.items);
        std::cout << "  [ok] add_stock: one payout's items together, a missing row made, each up to the cap, a refusal writes nothing\n";
    }

    {
        // Migration 22: crate progress of the building and of the expansion, insertion order kept, replaced
        // whole by a second save, a zero quantity rejected before anything is written.
        assert(version >= 22);
        NodePlotState state;
        state.building = 0x63247c765692LL;
        state.state = 1;
        state.building_contribution = {{0x5429e85c4d73002dLL, 7}, {0x5429e85c4b090000LL, 33}};
        state.expansion_contribution = {{0x5429e85c50f90038LL, 25}};
        store.save(kNode, kThirdPlot, &state);
        auto got = store.load_all().at({kNode, kThirdPlot});
        assert(got.building_contribution.size() == 2 && got.expansion_contribution.size() == 1);
        assert(got.building_contribution[0].item == 0x5429e85c4d73002dLL && got.building_contribution[0].quantity == 7);
        assert(got.building_contribution[1].item == 0x5429e85c4b090000LL && got.building_contribution[1].quantity == 33);
        assert(got.expansion_contribution[0].item == 0x5429e85c50f90038LL && got.expansion_contribution[0].quantity == 25);
        state.building_contribution = {{0x5429e85c4b090000LL, 1}};
        state.expansion_contribution.clear();
        store.save(kNode, kThirdPlot, &state);
        got = store.load_all().at({kNode, kThirdPlot});
        assert(got.building_contribution.size() == 1 && got.expansion_contribution.empty());
        state.building_contribution = {{0x5429e85c4b090000LL, 0}};
        bool threw = false;
        try { store.save(kNode, kThirdPlot, &state); } catch (const std::invalid_argument&) { threw = true; }
        assert(threw);
        assert(store.load_all().at({kNode, kThirdPlot}).building_contribution.size() == 1);  // rolled back
        std::cout << "  [ok] migration 22: building and expansion contributions round trip in order\n";
    }

    std::cout << "test_node_plot_store: round trip, replace, nullptr-deletes, the state-8 guard "
                 "and the inventory's own round trip/replace/one-transaction proof all hold, ok\n";
    return 0;
}
