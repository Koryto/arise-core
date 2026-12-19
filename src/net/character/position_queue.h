#pragma once
// The latest unwritten position of each character (docs/persistence.md "Positions").
//
// The game thread hands over every grounded move; only the newest per character is worth writing, so a newer position
// replaces an older unwritten one. That coalescing is for positions and nothing else: an item, a purchase or an XP gain
// is an event, not a state, and a replaced one would be a lost one.
#include "net/character/character_position.h"

#include <cstddef>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>

namespace aoc::net {

struct QueuedPosition {
    std::string world;
    CharacterPosition position{};
};

using QueuedPositions = std::unordered_map<std::string, QueuedPosition>;

class PositionQueue {
public:
    /// O(1), never blocks on anything but the short mutex. Returns false for an identity or a position the store would
    /// refuse (PositionStore::save), so a bad report never reaches the writer's batch.
    bool put(const std::string& id, const std::string& world, const CharacterPosition& position) {
        if (id.empty() || world.empty() || !valid_character_position(position)) return false;
        std::lock_guard<std::mutex> lock(mutex_);
        auto& slot = entries_[id];
        slot.world = world;
        slot.position = position;
        return true;
    }

    /// Everything unwritten, leaving the queue empty.
    QueuedPositions take() {
        std::lock_guard<std::mutex> lock(mutex_);
        return std::exchange(entries_, {});
    }

    /// One character's entry, if it has one.
    std::optional<QueuedPosition> take_one(const std::string& id) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = entries_.find(id);
        if (found == entries_.end()) return std::nullopt;
        auto entry = std::move(found->second);
        entries_.erase(found);
        return entry;
    }

    /// After a failed write: the entries go back, except where a newer position arrived meanwhile.
    void requeue(QueuedPositions failed) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& [id, entry] : failed) entries_.try_emplace(id, std::move(entry));
    }

    size_t size() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return entries_.size();
    }

private:
    mutable std::mutex mutex_;
    QueuedPositions entries_;
};

}  // namespace aoc::net
