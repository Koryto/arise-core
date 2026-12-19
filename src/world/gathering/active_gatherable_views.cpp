// ============================================================================
//  world/gathering/active_gatherable_views.cpp
//
//  See active_gatherable_views.h.
// ============================================================================
#include "world/gathering/active_gatherable_views.h"

namespace aoc { namespace world {

void ActiveGatherableViews::sync(uint64_t actor_id, bool dormant, bool shown_gathered) {
    if (!dormant) {
        non_dormant_.insert(actor_id);
    } else {
        non_dormant_.erase(actor_id);
    }
    if (shown_gathered) {
        shown_gathered_.insert(actor_id);
    } else {
        shown_gathered_.erase(actor_id);
    }
}

void ActiveGatherableViews::erase(uint64_t actor_id) noexcept {
    non_dormant_.erase(actor_id);
    shown_gathered_.erase(actor_id);
}

void ActiveGatherableViews::clear() noexcept {
    non_dormant_.clear();
    shown_gathered_.clear();
}

}}  // namespace aoc::world
