#include "features/plots/storage/node_plot_store.h"

#include "world/game_clock.h"

#include <stdexcept>
#include <string>
#include <vector>

namespace aoc::storage::pg {

namespace {
// A Postgres array literal of numbers, for `unnest($n::numeric[])`: the values are formatted integers or
// booleans, never free text, so nothing in it needs quoting.
std::string array_literal(const std::vector<std::string>& values) {
    std::string out = "{";
    for (size_t i = 0; i < values.size(); ++i) out += (i ? "," : "") + values[i];
    return out + "}";
}

// The phase ends are kept in Unix seconds (migration 232) and held on the synchronized clock (world/game_clock.h).
int64_t phase_end_from_unix(int64_t stored) {
    return static_cast<int64_t>(aoc::world::GameClock::from_unix(static_cast<double>(stored)));
}
int64_t phase_end_to_unix(int64_t clock) {
    return static_cast<int64_t>(aoc::world::GameClock::to_unix(static_cast<double>(clock)));
}
}  // namespace

std::map<std::pair<int64_t, int64_t>, aoc::world::NodePlotState> NodePlotStore::load_all() {
    auto session = database_.session();
    std::map<std::pair<int64_t, int64_t>, aoc::world::NodePlotState> out;
    // Migration 169: node.plots_all, node.plot_expansions_all and node.plot_contributions_all, in the columns read below.
    const auto rows = session.exec("select * from node.plots_all()");
    for (int row = 0; row < rows.rows(); ++row) {
        const auto node = static_cast<int64_t>(rows.identifier(row, 0));
        const auto plot = static_cast<int64_t>(rows.identifier(row, 1));
        aoc::world::NodePlotState state;
        state.building = static_cast<int64_t>(rows.identifier(row, 2));
        state.state = static_cast<uint8_t>(rows.integer(row, 3));
        state.building_phase_end = phase_end_from_unix(rows.integer(row, 4));
        state.expansion_state = static_cast<uint8_t>(rows.integer(row, 5));
        state.expansion = static_cast<int64_t>(rows.identifier(row, 6));
        state.expansion_phase_end = phase_end_from_unix(rows.integer(row, 7));
        out[{node, plot}] = std::move(state);
    }
    const auto ranks = session.exec("select * from node.plot_expansions_all()");
    for (int row = 0; row < ranks.rows(); ++row) {
        const auto key = std::make_pair(static_cast<int64_t>(ranks.identifier(row, 0)),
                                        static_cast<int64_t>(ranks.identifier(row, 1)));
        const auto it = out.find(key);
        if (it != out.end()) it->second.purchased.push_back(static_cast<int64_t>(ranks.identifier(row, 2)));
    }
    const auto contributions = session.exec("select * from node.plot_contributions_all()");
    for (int row = 0; row < contributions.rows(); ++row) {
        const auto key = std::make_pair(static_cast<int64_t>(contributions.identifier(row, 0)),
                                        static_cast<int64_t>(contributions.identifier(row, 1)));
        const auto it = out.find(key);
        if (it == out.end()) continue;
        auto& list = contributions.boolean(row, 2) ? it->second.expansion_contribution
                                                   : it->second.building_contribution;
        list.push_back({static_cast<int64_t>(contributions.identifier(row, 3)),
                        static_cast<int32_t>(contributions.integer(row, 4))});
    }
    return out;
}

int64_t NodePlotStore::save(int64_t node, int64_t plot, const aoc::world::NodePlotState* state,
                            const aoc::world::NodeInventory* inventory, int64_t copper_debit) {
    auto session = database_.session();
    Transaction transaction(session);
    const auto stored = write(session, node, plot, state, inventory, copper_debit);
    transaction.commit();
    return stored;
}

int64_t NodePlotStore::write(Session& session, int64_t node, int64_t plot, const aoc::world::NodePlotState* state,
                             const aoc::world::NodeInventory* inventory, int64_t copper_debit) {
    const auto node_text = std::to_string(static_cast<uint64_t>(node));
    const auto plot_text = std::to_string(static_cast<uint64_t>(plot));
    if (!state) {
        // Migration 169: node.plot_delete, the plot back to its design default (its ranks and contributions go with the row).
        session.exec("select node.plot_delete($1::numeric, $2::numeric)", {node_text, plot_text});
    } else {
        if (state->state > aoc::world::building_state::kMax)
            throw std::invalid_argument("Plot state must be between 0 and 7");
        if (state->expansion_state > aoc::world::expansion_state::kMax)
            throw std::invalid_argument("Expansion state must be between 0 and 10");
        std::vector<std::string> ranks;
        for (const auto rank : state->purchased) ranks.push_back(std::to_string(static_cast<uint64_t>(rank)));
        std::vector<std::string> kinds, resources, quantities;
        for (const bool expansion : {false, true})
            for (const auto& contribution : expansion ? state->expansion_contribution : state->building_contribution) {
                if (contribution.quantity <= 0) throw std::invalid_argument("Plot contribution quantity must be > 0");
                kinds.push_back(expansion ? "true" : "false");
                resources.push_back(std::to_string(static_cast<uint64_t>(contribution.item)));
                quantities.push_back(std::to_string(contribution.quantity));
            }
        // Migration 169: node.plot_save, the row, its ranks in order and its contributions (each kind's in order) replaced whole.
        session.exec(
            "select node.plot_save($1::numeric, $2::numeric, $3::numeric, $4::smallint, $5::bigint, $6::smallint, $7::numeric, $8::bigint,"
            " $9::numeric[], $10::boolean[], $11::numeric[], $12::integer[])",
            {node_text, plot_text, std::to_string(static_cast<uint64_t>(state->building)), std::to_string(static_cast<unsigned>(state->state)),
             std::to_string(phase_end_to_unix(state->building_phase_end)), std::to_string(static_cast<unsigned>(state->expansion_state)),
             std::to_string(static_cast<uint64_t>(state->expansion)), std::to_string(phase_end_to_unix(state->expansion_phase_end)), array_literal(ranks),
             array_literal(kinds), array_literal(resources), array_literal(quantities)});
    }
    if (!inventory) return 0;
    // A debit is one price, bounded as FResourceCostRecordBase::CopperCost is (int32): not the treasury's bound.
    if (copper_debit < 0 || copper_debit > aoc::world::kNodeCopperDebitLimit)
        throw std::invalid_argument("Node copper debit must be between 0 and " + std::to_string(aoc::world::kNodeCopperDebitLimit));
    // A debit of 0 creates a missing row (the items need it) and locks it to the commit; AR001 when the node holds less.
    // The only debit that comes through here is a building paid for (NodePlots::handle_rpc 751): the ledger books it as plot_build.
    const auto why = money_tag_parameters({MoneyReason::PlotBuild});
    const auto stored = session.exec("select node.adjust_copper($1::numeric, $2::bigint, $3, $4, $5, $6)",
                                     {std::to_string(static_cast<uint64_t>(node)), std::to_string(-copper_debit),
                                      why[0], why[1], why[2], why[3]}).integer(0, 0);
    write_items(session, node, *inventory);
    return stored;
}

std::map<int64_t, aoc::world::NodeInventory> NodePlotStore::load_inventories() {
    auto session = database_.session();
    std::map<int64_t, aoc::world::NodeInventory> out;
    const auto rows = session.exec("select node_guid, copper from node_inventories");
    for (int row = 0; row < rows.rows(); ++row) {
        aoc::world::NodeInventory inventory;
        inventory.copper = rows.integer(row, 1);
        out[static_cast<int64_t>(rows.identifier(row, 0))] = std::move(inventory);
    }
    // Migration 165: node.node_stock_all, one row per item a node holds.
    const auto items = session.exec("select node_guid, item, quantity from node.node_stock_all()");
    for (int row = 0; row < items.rows(); ++row) {
        const auto it = out.find(static_cast<int64_t>(items.identifier(row, 0)));
        if (it != out.end())
            it->second.items[static_cast<int64_t>(items.identifier(row, 1))] =
                static_cast<int32_t>(items.integer(row, 2));
    }
    return out;
}

void NodePlotStore::save_inventory(int64_t node, const aoc::world::NodeInventory& inventory, const MoneyTag& tag) {
    if (inventory.copper < 0) throw std::invalid_argument("Node copper must not be negative");
    auto session = database_.session();
    Transaction transaction(session);
    // The server's role has no DML on node_inventories (migration 34), so the copper is SET by a delta: a delta of 0
    // creates a missing row and locks it to the commit (so `held` is what this transaction writes over), then one
    // adjust_copper by the difference. GM-only (!nodeinv): a credit that committed before this overrides it.
    const auto node_text = std::to_string(static_cast<uint64_t>(node));
    const auto held = session.exec("select node.adjust_copper($1::numeric, 0::bigint, null, null, null, null)", {node_text}).integer(0, 0);
    if (inventory.copper != held) {
        const auto why = money_tag_parameters(tag);
        session.exec("select node.adjust_copper($1::numeric, $2::bigint, $3, $4, $5, $6)",
                     {node_text, std::to_string(inventory.copper - held), why[0], why[1], why[2], why[3]});
    }
    write_items(session, node, inventory);
    transaction.commit();
}

std::map<int64_t, aoc::world::NodeStockAdded> NodePlotStore::add_stock(int64_t node, const std::map<int64_t, int32_t>& gifts,
                                                                      int32_t cap) {
    if (gifts.empty()) throw std::invalid_argument("Node stock to add must name an item");
    if (cap <= 0) throw std::invalid_argument("Node stock cap must be > 0");
    for (const auto& [item, quantity] : gifts)
        if (quantity <= 0) throw std::invalid_argument("Node stock to add must be > 0");
    auto session = database_.session();
    // Migration 165: node.node_stock_add is the whole payout in one call. Its delta-0 node.adjust_copper first creates a missing node_inventories row and locks it
    // to the commit, so the read of each item holds until then; it answers, in the order given, what each item took and what the node holds after.
    std::vector<std::string> items, quantities;
    for (const auto& [item, quantity] : gifts) {
        items.push_back(std::to_string(static_cast<uint64_t>(item)));
        quantities.push_back(std::to_string(quantity));
    }
    const auto rows = session.exec("select item_guid, taken, stock from node.node_stock_add($1::numeric, $2::numeric[], $3::integer[], $4::integer)",
                                   {std::to_string(static_cast<uint64_t>(node)), array_literal(items), array_literal(quantities), std::to_string(cap)});
    std::map<int64_t, aoc::world::NodeStockAdded> out;
    for (int row = 0; row < rows.rows(); ++row)
        out[static_cast<int64_t>(rows.identifier(row, 0))] = {static_cast<int32_t>(rows.integer(row, 1)), static_cast<int32_t>(rows.integer(row, 2))};
    return out;
}

void NodePlotStore::write_items(Session& session, int64_t node, const aoc::world::NodeInventory& inventory) {
    std::vector<std::string> items, quantities;
    for (const auto& [item, quantity] : inventory.items) {
        if (quantity <= 0) throw std::invalid_argument("Node inventory item quantity must be > 0");
        items.push_back(std::to_string(static_cast<uint64_t>(item)));
        quantities.push_back(std::to_string(quantity));
    }
    // Migration 165: node.node_stock_replace, the node's whole stock in one call (an empty array leaves it empty).
    session.exec("select node.node_stock_replace($1::numeric, $2::numeric[], $3::integer[])",
                 {std::to_string(static_cast<uint64_t>(node)), array_literal(items), array_literal(quantities)});
}

int64_t NodePlotStore::credit_copper(Session& session, int64_t node, int64_t amount, const MoneyTag& tag) {
    if (amount <= 0) throw std::invalid_argument("Node copper credit must be positive");
    // node.adjust_copper (migration 63) raises 22003 when the treasury would pass int64; the row appears on the first credit.
    const auto why = money_tag_parameters(tag);
    return session.exec("select node.adjust_copper($1::numeric, $2::bigint, $3, $4, $5, $6)",
                        {std::to_string(static_cast<uint64_t>(node)), std::to_string(amount), why[0], why[1], why[2], why[3]}).integer(0, 0);
}

int64_t NodePlotStore::debit_copper(Session& session, int64_t node, int64_t amount, const MoneyTag& tag) {
    // One price, bounded as FResourceCostRecordBase::CopperCost is (int32); the treasury itself is int64 (migration 63).
    if (amount <= 0 || amount > aoc::world::kNodeCopperDebitLimit)
        throw std::invalid_argument("Node copper debit must be between 1 and " + std::to_string(aoc::world::kNodeCopperDebitLimit));
    // The function raises AR001 (kInsufficientFunds) when the node holds less or has no row, as economy.adjust does
    // for a character; the DatabaseError carries it unchanged.
    const auto why = money_tag_parameters(tag);
    return session.exec("select node.adjust_copper($1::numeric, $2::bigint, $3, $4, $5, $6)",
                        {std::to_string(static_cast<uint64_t>(node)), std::to_string(-amount), why[0], why[1], why[2], why[3]}).integer(0, 0);
}

std::optional<int64_t> NodePlotStore::adjust_copper(int64_t node, int64_t delta, const MoneyTag& tag) {
    if (delta == 0) throw std::invalid_argument("Node copper delta must not be zero");
    auto session = database_.session();
    try {
        // A statement outside a transaction block commits on its own; credit_copper / debit_copper are single statements.
        return delta > 0 ? credit_copper(session, node, delta, tag) : debit_copper(session, node, -delta, tag);
    } catch (const DatabaseError& failure) {
        if (failure.is(kInsufficientFunds)) return std::nullopt;
        throw;
    }
}

}  // namespace aoc::storage::pg
