#pragma once
// The node wars kept across a restart (features/wars/data/node_wars.h): the boundary NodeWarService reads and writes them
// through, and features/wars/storage/node_war_store.h implements (migration 141, node.node_wars and node.node_war_charges).
#include "features/wars/data/node_wars.h"

#include <cstdint>
#include <utility>
#include <vector>

namespace aoc::storage {

class INodeWarRepository {
public:
    virtual ~INodeWarRepository() = default;
    struct Loaded {
        std::vector<aoc::wars::NodeWar> wars;
        std::vector<std::pair<int64_t, int64_t>> charges_spent;   // (node, unix seconds)
    };
    /// Every war, in declaration order, and the charges spent since `since` (unix seconds). Throws when the store cannot
    /// answer.
    virtual Loaded load(int64_t since) = 0;
    /// The war's row becomes `war` (inserted or replaced). Synchronous; throws when the store cannot take it.
    virtual void save(const aoc::wars::NodeWar& war) = 0;
    /// `node` spent a declaration charge at `when`.
    virtual void spend_charge(int64_t node, int64_t when) = 0;
};

}  // namespace aoc::storage
