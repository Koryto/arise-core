#include "features/combat/data/zone_visibility_tracker.h"

namespace aoc::combat {

bool ZoneVisibilityTracker::needs_close_pass(uint64_t standing_revision,
                                             size_t total_shown_entries) const noexcept {
    if (total_shown_entries == 0) return false;
    if (!close_clean_) return true;
    return standing_revision != close_revision_ || total_shown_entries != close_shown_entries_;
}

void ZoneVisibilityTracker::record_close_pass(uint64_t standing_revision,
                                              size_t remaining_shown_entries,
                                              bool had_deferred_bubbles) noexcept {
    close_clean_ = !had_deferred_bubbles;
    close_revision_ = standing_revision;
    close_shown_entries_ = remaining_shown_entries;
}

bool ZoneVisibilityTracker::needs_erupt_pass(uint64_t standing_revision,
                                             size_t total_shown_entries,
                                             size_t total_erupted_entries) const noexcept {
    if (total_shown_entries == 0 || total_shown_entries <= total_erupted_entries) return false;
    if (!erupt_clean_) return true;
    return standing_revision != erupt_revision_ ||
           total_shown_entries != erupt_shown_entries_ ||
           total_erupted_entries != erupt_erupted_entries_;
}

void ZoneVisibilityTracker::record_erupt_pass(uint64_t standing_revision,
                                              size_t total_shown_entries,
                                              size_t total_erupted_entries,
                                              bool any_pending_retry) noexcept {
    erupt_clean_ = !any_pending_retry;
    erupt_revision_ = standing_revision;
    erupt_shown_entries_ = total_shown_entries;
    erupt_erupted_entries_ = total_erupted_entries;
}

void ZoneVisibilityTracker::reset() noexcept {
    close_clean_ = false;
    close_revision_ = 0;
    close_shown_entries_ = 0;
    erupt_clean_ = false;
    erupt_revision_ = 0;
    erupt_shown_entries_ = 0;
    erupt_erupted_entries_ = 0;
}

}  // namespace aoc::combat
