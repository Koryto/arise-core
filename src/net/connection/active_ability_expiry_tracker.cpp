#include "net/connection/active_ability_expiry_tracker.h"

namespace aoc::net {

ActiveAbilityExpiryTracker::Decision ActiveAbilityExpiryTracker::evaluate(
    const Fingerprint& fp, Clock::time_point now) const noexcept {
    if (settled_ && fp == settled_fp_) return Decision::SkipSettled;
    if (deadline_valid_ && fp == deadline_fp_ && now < cached_deadline_)
        return Decision::WaitCachedDeadline;
    return Decision::ComputeDeadline;
}

void ActiveAbilityExpiryTracker::cache_deadline(const Fingerprint& fp,
                                                Clock::time_point over) noexcept {
    settled_ = false;
    deadline_valid_ = true;
    deadline_fp_ = fp;
    cached_deadline_ = over;
}

void ActiveAbilityExpiryTracker::mark_settled(const Fingerprint& fp) noexcept {
    deadline_valid_ = false;
    if (!fp.live && !fp.has_active_item && !fp.has_cleanup_override) {
        settled_ = true;
        settled_fp_ = fp;
    } else {
        settled_ = false;
    }
}

}  // namespace aoc::net
