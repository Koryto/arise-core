#include "storage/postgres/node_level_store.h"

#include <stdexcept>
#include <string>

namespace aoc::storage::pg {

std::map<int64_t, uint8_t> NodeLevelStore::load_all() {
        auto session = database_.session();
        const auto rows = session.exec("select node_guid, level from node_levels");
        std::map<int64_t, uint8_t> levels;
        for (int row = 0; row < rows.rows(); ++row)
            levels[static_cast<int64_t>(rows.identifier(row, 0))] = static_cast<uint8_t>(rows.integer(row, 1));
        return levels;
}

std::map<int64_t, int64_t> NodeLevelStore::level_times() {
        auto session = database_.session();
        const auto rows = session.exec("select node_guid, floor(extract(epoch from updated_at))::bigint from node_levels");
        std::map<int64_t, int64_t> times;
        for (int row = 0; row < rows.rows(); ++row)
            times[static_cast<int64_t>(rows.identifier(row, 0))] = static_cast<int64_t>(rows.integer(row, 1));
        return times;
}

void NodeLevelStore::save(int64_t guid, uint8_t level) {
        // ENodeLevel runs 0 (Wilderness) through 6 (Metropolis); 7/8 are the
        // enum's own sentinels, never a level a node can hold
        // (client type layout) --
        // checked here too, not only by the column's own constraint, so a
        // bad write fails as an invalid_argument rather than a DatabaseError.
        if (level > 6) throw std::invalid_argument("Node level must be between 0 and 6");
        auto session = database_.session();
        session.exec("select node.level_save($1::numeric, $2::smallint)",  // migration 176
                     {std::to_string(static_cast<uint64_t>(guid)), std::to_string(static_cast<unsigned>(level))});
}
}
