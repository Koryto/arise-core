#include "features/nodes/storage/buy_order_store.h"

#include "features/nodes/data/node_inventory.h"

#include <nlohmann/json.hpp>

#include <stdexcept>

namespace aoc::storage::pg {

namespace {

std::string u64(uint64_t value) { return std::to_string(value); }

std::string materials_json(const aoc::world::BuyOrder& order) {
    auto array = nlohmann::json::array();
    for (const auto& material : order.materials) array.push_back({{"item", material.item}, {"quantity", material.quantity}});
    return array.dump();
}

}  // namespace

BuyOrderStore::Snapshot BuyOrderStore::load_open(int64_t now) {
    auto session = database_.session();
    Snapshot out;
    // Migration 168 (192: the orders also when filled): node.buy_orders_open and node.buy_order_contributions_open, in the columns read below.
    const auto rows = session.exec("select * from node.buy_orders_open($1::bigint)", {std::to_string(now)});
    for (int row = 0; row < rows.rows(); ++row) {
        aoc::world::BuyOrder order;
        order.id = rows.text(row, 0);
        order.node = static_cast<int64_t>(rows.identifier(row, 1));
        order.commodity = rows.identifier(row, 2);
        order.recipe = rows.identifier(row, 3);
        order.reward = rows.identifier(row, 4);
        for (const auto& material : nlohmann::json::parse(rows.text(row, 5)))
            order.materials.push_back({material.at("item").get<uint64_t>(), material.at("quantity").get<int32_t>()});
        order.requested = static_cast<int32_t>(rows.integer(row, 6));
        order.filled = static_cast<int32_t>(rows.integer(row, 7));
        order.limit = static_cast<int32_t>(rows.integer(row, 8));
        order.reward_quantity = static_cast<int32_t>(rows.integer(row, 9));
        order.cost = rows.integer(row, 10);
        order.created_by = rows.text_or(row, 11, "");
        order.created_at = rows.integer(row, 12);
        order.expires_at = rows.integer(row, 13);
        order.reserved = rows.integer(row, 14);
        out.orders.push_back(std::move(order));
    }
    const auto contributions = session.exec("select * from node.buy_order_contributions_open($1::bigint)", {std::to_string(now)});
    for (int row = 0; row < contributions.rows(); ++row)
        out.contributions[contributions.text(row, 0)][contributions.text(row, 1)] = {
            static_cast<int32_t>(contributions.integer(row, 2)), contributions.integer(row, 3)};
    return out;
}

std::optional<int64_t> BuyOrderStore::add(const aoc::world::BuyOrder& order) {
    // One price, bounded as a node debit is (NodePlotStore::debit_copper).
    if (order.reserved > aoc::world::kNodeCopperDebitLimit)
        throw std::invalid_argument("A buy order's reserve must be at most " + std::to_string(aoc::world::kNodeCopperDebitLimit));
    auto session = database_.session();
    // Migration 168: node.buy_order_insert stores the row and takes its reserve from the treasury in one call (docs/buy-orders.md "Money"):
    // AR001 from the debit stores neither.
    const auto rows = session.exec(
        "select node.buy_order_insert($1::text, $2::numeric, $3::numeric, $4::numeric, $5::numeric, $6::jsonb, $7::integer, $8::integer, $9::integer,"
        " $10::integer, $11::bigint, $12::text, $13::bigint, $14::bigint, $15::bigint)",
        {order.id, u64(static_cast<uint64_t>(order.node)), u64(order.commodity), u64(order.recipe), u64(order.reward),
         materials_json(order), std::to_string(order.requested), std::to_string(order.filled), std::to_string(order.limit),
         std::to_string(order.reward_quantity), std::to_string(order.cost),
         order.created_by.empty() ? Parameter{} : Parameter{order.created_by}, std::to_string(order.created_at),
         std::to_string(order.expires_at), std::to_string(order.reserved)});
    if (rows.null(0, 0)) return std::nullopt;
    return rows.integer(0, 0);
}

BuyOrderFulfilled BuyOrderStore::fulfil(Session& session, const BuyOrderFulfilment& f) {
    if (f.units <= 0 || f.limit <= 0) throw std::invalid_argument("A buy-order fulfilment needs units and a limit above zero");
    BuyOrderFulfilled out;
    // Migration 168: node.buy_order_fill raises the order's filled count, the character's contribution and the node's stock in one call. Its lock on the order's row
    // serialises two turn-ins of one order, and a refusal writes nothing.
    const auto row = session.exec(
        "select * from node.buy_order_fill($1::text, $2::numeric, $3::text, $4::numeric, $5::integer, $6::integer, $7::bigint, $8::bigint)",
        {f.order, u64(static_cast<uint64_t>(f.node)), f.character, u64(f.item), std::to_string(f.units), std::to_string(f.limit), std::to_string(f.now),
         std::to_string(aoc::world::kBuyOrderContributionWindowSeconds)});
    const auto outcome = row.text(0, 0);
    if (outcome == "gone") throw BuyOrderRefused(BuyOrderRefused::Reason::Gone, "the buy order is gone");
    if (outcome == "full") throw BuyOrderRefused(BuyOrderRefused::Reason::Full, "the buy order would be over-filled");
    if (outcome == "limit") throw BuyOrderRefused(BuyOrderRefused::Reason::Limit, "the character is over the order's contribution limit");
    out.filled = static_cast<int32_t>(row.integer(0, 1));
    out.contributed = static_cast<int32_t>(row.integer(0, 2));
    out.window_start = row.integer(0, 3);
    out.stock = static_cast<int32_t>(row.integer(0, 4));
    return out;
}

BuyOrderStore::Swept BuyOrderStore::sweep(int64_t now) {
    auto session = database_.session();
    // Migration 168 (192: the expired ones only): node.buy_orders_sweep deletes the orders and returns their reserves' undelivered share, one credit a node, in one call: a row per order,
    // with its share and its node's treasury after the credit (null when the node got nothing back).
    const auto rows = session.exec("select * from node.buy_orders_sweep($1::bigint)", {std::to_string(now)});
    Swept out;
    std::map<int64_t, Swept::Refund> back;
    for (int row = 0; row < rows.rows(); ++row) {
        out.ids.push_back(rows.text(row, 0));
        if (rows.null(row, 3)) continue;
        auto& refund = back[static_cast<int64_t>(rows.identifier(row, 1))];
        refund.node = static_cast<int64_t>(rows.identifier(row, 1));
        refund.copper += rows.integer(row, 2);
        refund.treasury = rows.integer(row, 3);
    }
    for (const auto& [node, refund] : back) out.refunds.push_back(refund);
    return out;
}

}  // namespace aoc::storage::pg
