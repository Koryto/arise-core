#include "features/combat/data/mount_cc_policy.h"

namespace aoc::combat {

bool MountCcPolicy::dismounts_rider(const aoc::abilities::CrowdControlRecord& record) noexcept {
    return (record.applied_status & kDismountStatusMask) != 0;
}

bool MountCcPolicy::blocks_knockback(bool invulnerable, bool has_teleport) noexcept {
    return invulnerable || has_teleport;
}

bool MountCcPolicy::dismount_before_displacement(bool has_active_mount, bool mount_ridden) noexcept {
    return has_active_mount && mount_ridden;
}

}  // namespace aoc::combat
