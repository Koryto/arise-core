#pragma once
// Who stands under whom, kept across a restart (features/nodes/data/node_vassalship.h): the boundary NodeLevelService
// (features/nodes/net/node_level_service.h) reads and writes it through, and
// features/nodes/storage/node_vassal_store.h implements (migration 139, node.node_vassals).
#include "features/nodes/data/node_vassalship.h"

#include <cstdint>
#include <map>

namespace aoc::storage {

class INodeVassalRepository {
public:
    virtual ~INodeVassalRepository() = default;
    /// node -> its row, every node the store holds one for. Throws when the store cannot answer.
    virtual std::map<int64_t, aoc::world::VassalLink> load_all() = 0;
    /// The node's row becomes `link` (inserted or replaced). Synchronous; throws whatever the store throws when it cannot
    /// take the write, and std::invalid_argument for a node that would stand under itself or a level past 6.
    virtual void save(int64_t node, const aoc::world::VassalLink& link) = 0;
};

}  // namespace aoc::storage
