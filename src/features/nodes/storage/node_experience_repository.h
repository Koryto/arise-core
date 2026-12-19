#pragma once
// A node's experience, kept across a restart: the boundary NodeLevelService
// (features/nodes/net/node_level_service.h) reads and adds to it through, and
// features/nodes/storage/node_experience_store.h implements.
#include <cstdint>
#include <map>

namespace aoc::storage {

class INodeExperienceRepository {
public:
    virtual ~INodeExperienceRepository() = default;
    /// guid -> experience, every node the store holds a row for. Throws when the store cannot answer.
    virtual std::map<int64_t, int64_t> load_all() = 0;
    /// `amount` (> 0) earned by the node: a hand-off that waits for no database (the store writes it later, summed with
    /// the node's other grants). The caller keeps the live total; the store keeps the sum at the cap
    /// (NodeExperience::kCap). Throws std::invalid_argument for an amount that is not an addition.
    virtual void add(int64_t node, int64_t amount) = 0;
    /// The node's experience becomes `xp` now, whatever was added before: its own pending additions are dropped.
    /// Synchronous; throws whatever the store throws when it cannot take the write.
    virtual void set(int64_t node, int64_t xp) = 0;
};

}  // namespace aoc::storage
