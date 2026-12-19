#include "net/connection/inbound_move_probe_cache.h"

#include <utility>

namespace aoc::net {

bool InboundMoveProbeCache::lock_cache_hit(uint64_t revision, Clock::time_point now) const noexcept {
    if (!has_lock_probe_ || revision != revision_) return false;
    return (!movement_locked_ && !rotation_locked_) || now < lock_valid_until_;
}

void InboundMoveProbeCache::store_lock_probe(uint64_t revision,
                                             bool movement_locked,
                                             Clock::time_point valid_until,
                                             std::string character_name,
                                             bool rotation_locked) {
    has_lock_probe_ = true;
    revision_ = revision;
    movement_locked_ = movement_locked;
    rotation_locked_ = rotation_locked;
    lock_valid_until_ = (movement_locked || rotation_locked) ? valid_until : Clock::time_point::max();
    name_ = std::move(character_name);
}

}  // namespace aoc::net
