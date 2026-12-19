#pragma once
// A node's mayor message (world::MayorMessage, migration 35, protocol notes "888 -> 232 MayorMessage"):
// one row per node that ever had one, replaced by the next edit. The same one-statement shape as NodeTaxStore; a node
// with no row has no message.
#include "features/nodes/data/mayor_message.h"
#include "storage/postgres/connection.h"

#include <cstdint>
#include <map>

namespace aoc::storage::pg {

class MayorMessageStore {
public:
    explicit MayorMessageStore(Database& database) : database_(database) {}

    /// Every stored message, by node.
    std::map<int64_t, aoc::world::MayorMessage> load_all();

    /// Inserts the node's row or replaces it. An empty text is a row too: it keeps the time of the edit, which the
    /// cooldown runs from.
    void save(int64_t node, const aoc::world::MayorMessage& message);

private:
    Database& database_;
};

}  // namespace aoc::storage::pg
