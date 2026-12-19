#include "features/nodes/storage/node_maintenance_store.h"

#include <nlohmann/json.hpp>

#include <stdexcept>
#include <string>

namespace aoc::storage::pg {

aoc::world::MaintenanceCharge NodeMaintenanceStore::charge(int64_t node, int64_t due_at,
                                                           const std::vector<aoc::world::MaintenanceLine>& bill) {
    if (bill.empty()) throw std::invalid_argument("A maintenance bill must have a line");
    // [{plot, building, copper, items: {item: quantity}}]; guids are numbers, which jsonb keeps whole (numeric).
    auto lines = nlohmann::json::array();
    for (const auto& line : bill) {
        nlohmann::json items = nlohmann::json::object();
        for (const auto& [item, quantity] : line.items) items[std::to_string(static_cast<uint64_t>(item))] = quantity;
        lines.push_back({{"plot", static_cast<uint64_t>(line.plot)}, {"building", line.building}, {"copper", line.copper}, {"items", items}});
    }
    auto session = database_.session();
    const auto rows = session.exec(
        "select plot_guid, building, copper, paid, treasury, stock::text from node.maintenance_charge($1::numeric, $2::bigint, $3::jsonb)",  // migration 205
        {std::to_string(static_cast<uint64_t>(node)), std::to_string(due_at), lines.dump()});
    aoc::world::MaintenanceCharge out;
    for (int row = 0; row < rows.rows(); ++row) {
        out.lines.push_back({static_cast<int64_t>(rows.identifier(row, 0)), rows.identifier(row, 1), rows.integer(row, 2), rows.boolean(row, 3)});
        if (row > 0) continue;
        out.treasury = rows.integer(row, 4);
        // Named, not a temporary in the range-for: items() only refers to the json, which a temporary would take with it before the loop runs.
        const auto stock = nlohmann::json::parse(rows.text(row, 5));
        for (const auto& [item, quantity] : stock.items()) out.stock[static_cast<int64_t>(std::stoull(item))] = quantity.get<int32_t>();
    }
    return out;
}

std::map<int64_t, aoc::world::MaintenanceOutcome> NodeMaintenanceStore::latest() {
    auto session = database_.session();
    const auto rows = session.exec("select node_guid, due_at, copper_paid, copper_missed, missed from node.maintenance_latest()");  // migration 205
    std::map<int64_t, aoc::world::MaintenanceOutcome> out;
    for (int row = 0; row < rows.rows(); ++row)
        out[static_cast<int64_t>(rows.identifier(row, 0))] = {rows.integer(row, 1), rows.integer(row, 2), rows.integer(row, 3),
                                                              static_cast<int32_t>(rows.integer(row, 4))};
    return out;
}

}  // namespace aoc::storage::pg
