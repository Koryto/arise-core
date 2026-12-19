#include "features/nodes/storage/node_tax_store.h"

#include <fmt/format.h>

namespace aoc::storage::pg {

std::map<int64_t, std::map<std::string, aoc::world::NodeTaxOverride>> NodeTaxStore::load_all() {
    auto session = database_.session();
    std::map<int64_t, std::map<std::string, aoc::world::NodeTaxOverride>> out;
    const auto rows = session.exec("select node_id, tag, tax_percent, use_override from node_taxes");
    for (int row = 0; row < rows.rows(); ++row) {
        aoc::world::NodeTaxOverride entry;
        entry.tag = rows.text(row, 1);
        entry.tax_percent = static_cast<float>(rows.real(row, 2));
        entry.use_override = rows.boolean(row, 3);
        out[rows.integer(row, 0)][entry.tag] = std::move(entry);
    }
    return out;
}

void NodeTaxStore::save(int64_t node, const aoc::world::NodeTaxOverride& row) {
    auto session = database_.session();
    // fmt's shortest form round-trips the float through the real column.
    session.exec(
        "select node.tax_save($1::bigint, $2::text, $3::real, $4::boolean)",  // migration 176
        {std::to_string(node), row.tag, fmt::format("{}", row.tax_percent), row.use_override ? "true" : "false"});
}

}  // namespace aoc::storage::pg
