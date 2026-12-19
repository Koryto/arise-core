#include "features/nodes/storage/node_vassal_store.h"

#include <stdexcept>
#include <string>

namespace aoc::storage::pg {

std::map<int64_t, aoc::world::VassalLink> NodeVassalStore::load_all() {
    auto session = database_.session();
    std::map<int64_t, aoc::world::VassalLink> out;
    const auto rows = session.exec("select node_guid, parent_guid, acquired_level from node.node_vassals");
    for (int row = 0; row < rows.rows(); ++row)
        out[static_cast<int64_t>(rows.identifier(row, 0))] = {static_cast<int64_t>(rows.identifier(row, 1)),
                                                               static_cast<uint8_t>(rows.integer(row, 2))};
    return out;
}

void NodeVassalStore::save(int64_t node, const aoc::world::VassalLink& link) {
    if (link.parent == node) throw std::invalid_argument("a node cannot be its own vassal");
    if (link.acquired_level > 6) throw std::invalid_argument("a node's level is 0 to 6");
    auto session = database_.session();
    session.exec(
        "select node.vassal_save($1::numeric, $2::numeric, $3::smallint)",  // migration 176
        {std::to_string(static_cast<uint64_t>(node)), std::to_string(static_cast<uint64_t>(link.parent)),
         std::to_string(static_cast<unsigned>(link.acquired_level))});
}

}  // namespace aoc::storage::pg
