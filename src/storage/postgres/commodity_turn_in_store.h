#pragma once
// The crates each node has taken in (docs/trading.md 4.7, section 6;
// migration 42): world/commodity_turn_ins.h's counts, one row per node
// record, UTC day and crate item. Read once, from the first day a price can
// still count, and written through one turn-in at a time, by migration 172's functions.
#include "storage/postgres/connection.h"
#include "world/commodity_turn_ins.h"

#include <cstdint>
#include <stdexcept>
#include <string>

namespace aoc::storage::pg {

class CommodityTurnInStore {
public:
    explicit CommodityTurnInStore(Database& database) : database_(database) {}

    /// Every count from `first_day` on, into `turn_ins`; how many rows.
    int load(aoc::world::CommodityTurnIns& turn_ins, int32_t first_day) {
        auto session = database_.session();
        const auto rows = session.exec("select node_id, day, item_id, turn_ins from commodity_turn_ins"
                                       " where day >= $1",
                                       {std::to_string(first_day)});
        for (int row = 0; row < rows.rows(); ++row)
            turn_ins.set(rows.identifier(row, 0), static_cast<int32_t>(rows.integer(row, 1)),
                         rows.identifier(row, 2), rows.unsigned_integer(row, 3));
        return rows.rows();
    }

    /// One crate of `item` taken in at `node` on `day`: the row made or counted up, in one statement on the caller's
    /// transaction. A crate sale counts its turn-in with the crate leaving the back and the payout arriving
    /// (CharacterPersistence::store_with_money's companion), docs/persistence.md "Node writes".
    static void add(Session& session, uint64_t node, int32_t day, uint64_t item) {
        if (!node || !item) throw std::invalid_argument("A turn-in needs its node and crate");
        // Migration 172.
        session.exec("select economy.commodity_turn_in_count($1::numeric, $2::integer, $3::numeric)",
                     {std::to_string(node), std::to_string(day), std::to_string(item)});
    }

    /// A day's count set outright, retail's AddCommodityTurnInOverride
    /// (`!trade turnins`).
    void set(uint64_t node, int32_t day, uint64_t item, uint64_t count) {
        if (!node || !item) throw std::invalid_argument("A turn-in needs its node and crate");
        if (count > static_cast<uint64_t>(INT64_MAX)) throw std::invalid_argument("A turn-in count out of range");
        auto session = database_.session();
        // Migration 172.
        session.exec("select economy.commodity_turn_in_set($1::numeric, $2::integer, $3::numeric, $4::bigint)",
                     {std::to_string(node), std::to_string(day), std::to_string(item), std::to_string(count)});
    }

private:
    Database& database_;
};

}  // namespace aoc::storage::pg
