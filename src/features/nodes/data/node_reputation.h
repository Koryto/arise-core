#pragma once
// What a character holds with one node: the float of OwnerInfo's NodeToPlayerReputation entry and its LastDecayTime
// (protocol notes "NodeToPlayerReputation", migration 36).
#include <cstdint>

namespace aoc::world {

struct NodeReputation {
    float amount = 0;
    int64_t last_decay_time = 0;  // .NET ticks of UTC, 100 ns since 0001-01-01
    bool operator==(const NodeReputation&) const = default;
};

}  // namespace aoc::world
