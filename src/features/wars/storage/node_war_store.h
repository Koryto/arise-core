#pragma once
// node.node_wars and node.node_war_charges (migration 141): one row per war, replaced by every change, and one per charge
// spent. The same one-statement shape as NodeVassalStore.
#include "features/wars/storage/node_war_repository.h"
#include "storage/postgres/connection.h"

namespace aoc::storage::pg {

class NodeWarStore final : public aoc::storage::INodeWarRepository {
public:
    explicit NodeWarStore(Database& database) : database_(database) {}

    Loaded load(int64_t since) override;
    void save(const aoc::wars::NodeWar& war) override;
    void spend_charge(int64_t node, int64_t when) override;

private:
    Database& database_;
};

}  // namespace aoc::storage::pg
