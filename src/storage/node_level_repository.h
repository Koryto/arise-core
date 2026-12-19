#pragma once
// A node's level, kept across a restart: the boundary NodeLevelService
// (features/nodes/net/node_level_service.h) reads and writes it through, and
// storage/postgres/node_level_store.h implements (docs/code-conventions.md:
// persistence goes through an interface in src/storage).
#include <cstdint>
#include <map>

namespace aoc::storage {

class INodeLevelRepository {
public:
    virtual ~INodeLevelRepository() = default;
    /// guid -> level, every node the store has recorded a level for. Throws
    /// when the store cannot answer.
    virtual std::map<int64_t, uint8_t> load_all() = 0;
    /// Throws std::invalid_argument for a level past 6 (Metropolis), and
    /// whatever the store throws when it cannot take the write.
    virtual void save(int64_t guid, uint8_t level) = 0;
};

}
