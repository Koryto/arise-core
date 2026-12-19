#pragma once
// The rows a mayor has edited in a node's tax table (world::NodeTaxOverride, migration 20,
// docs/node-taxes.md). The same "domain object in, one statement per write" shape as NodePlotStore; a
// (node, tag) with no row holds the tag's default (NodeTaxTable).
#include "features/nodes/data/node_tax_override.h"
#include "storage/postgres/connection.h"

#include <cstdint>
#include <map>
#include <string>

namespace aoc::storage::pg {

class NodeTaxStore {
public:
    explicit NodeTaxStore(Database& database) : database_(database) {}

    /// Every stored row, by node, then tag.
    std::map<int64_t, std::map<std::string, aoc::world::NodeTaxOverride>> load_all();

    /// Inserts the row or replaces the node's row of that tag. The database refuses a tax outside the slider's range, 0x3dcccccc (its
    /// lowest position, one ulp under 0.1f) to 1.0 (migration 102).
    void save(int64_t node, const aoc::world::NodeTaxOverride& row);

private:
    Database& database_;
};

}  // namespace aoc::storage::pg
