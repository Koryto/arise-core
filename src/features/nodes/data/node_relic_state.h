#pragma once
// The durable Reliquary aggregate. Its revision and allocator cover every node:
// a stale writer must not overwrite another node or reuse a removed relic's GUID.
#include "features/nodes/wire/node_summary_codec.h"

#include <cstdint>
#include <map>
#include <vector>

namespace aoc::world {

struct NodeRelicNodeState {
    std::vector<aoc::protocol::emit::NodeSummaryRelicInstance> relic_instances;
    int32_t bonus_slots = 0;
};

struct NodeRelicSnapshot {
    std::map<int64_t, NodeRelicNodeState> nodes;
    uint64_t next_guid_seq = 1;
    uint64_t revision = 0;
};

// Throws for corrupt state, before either SQL or runtime adoption.
void validate_node_relic_snapshot(const NodeRelicSnapshot& snapshot);

}  // namespace aoc::world
