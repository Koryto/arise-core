#pragma once
// node.node_vassals (migration 139): one row per node the vassalship has touched -- its parent (0: free) and the level at
// which it last took vassals -- replaced by the next change. The same one-statement shape as MayorMessageStore.
#include "features/nodes/storage/node_vassal_repository.h"
#include "storage/postgres/connection.h"

namespace aoc::storage::pg {

class NodeVassalStore final : public aoc::storage::INodeVassalRepository {
public:
    explicit NodeVassalStore(Database& database) : database_(database) {}

    std::map<int64_t, aoc::world::VassalLink> load_all() override;
    void save(int64_t node, const aoc::world::VassalLink& link) override;

private:
    Database& database_;
};

}  // namespace aoc::storage::pg
