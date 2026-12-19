// Holds the bodies moved out of population_channels.h.
// The header's own file comment explains the thing.
#include "net/npc/population_channels.h"

namespace aoc::net {

uint32_t PopulationChannelPool::acquire(uint64_t actor) {
        const auto seen = open_.find(actor);
        if (seen != open_.end()) return seen->second;
        if (!may_open(actor)) return 0;
        uint32_t channel = 0;
        if (!free_.empty()) {
            channel = free_.back();
            free_.pop_back();
        } else if (next_ < kPopulationFirstChannel + kPopulationChannelCapacity) {
            channel = next_++;
        } else {
            return 0;
        }
        open_[actor] = channel;
        return channel;
}

void PopulationChannelPool::release(uint64_t actor) {
        const auto seen = open_.find(actor);
        if (seen == open_.end()) return;
        closing_[seen->second] = actor;
        closing_actors_[actor] = seen->second;
        open_.erase(seen);
}

void PopulationChannelPool::abandon(uint64_t actor) {
        const auto seen = open_.find(actor);
        if (seen == open_.end()) return;
        ++retired_;
        stranded_.insert(actor);
        open_.erase(seen);
}

void PopulationChannelPool::clear() {
        open_.clear();
        closing_.clear();
        closing_actors_.clear();
        free_.clear();
        stranded_.clear();
        next_ = kPopulationFirstChannel;
        retired_ = 0;
}

}  // namespace aoc::net
