#pragma once
// Crowd-control and displacement rules for mounted riders (#1947).
//
// Mounting never grants immunity to crowd control, knockbacks, or pulls:
//   - Hard / movement-disabling / displacing / controlling crowd-control records
//     (DisableMovement, Displace, Controlled) dismount a ridden mount before CC
//     replication so the rider receives the CC on their own character pawn.
//   - Pure snares (Snare only) and pure silences/disarms (DisableAbilities only)
//     do not force a dismount.
//   - Knockbacks and displacements are never blocked by merely owning or riding
//     a mount; a ridden mount is dismounted before applying player displacement.
#include "abilities/crowd_control_record_catalog.h"

#include <cstdint>

namespace aoc::combat {

class MountCcPolicy {
public:
    static constexpr uint8_t kControlledStatus = 64;
    static constexpr uint8_t kDismountStatusMask =
        aoc::abilities::CrowdControlRecord::kDisableMovement |
        aoc::abilities::CrowdControlRecord::kDisplaceStatus |
        kControlledStatus;

    /// Whether landing `record` on a mounted rider forces a dismount.
    static bool dismounts_rider(const aoc::abilities::CrowdControlRecord& record) noexcept;

    /// Whether a player target is ineligible for knockback / Charge displacement.
    /// Owning or riding a mount does not block knockback.
    static bool blocks_knockback(bool invulnerable, bool has_teleport) noexcept;

    /// Whether a player must be dismounted before a pull, knockback, or displacement
    /// arms a player-pawn teleport/launch correction.
    static bool dismount_before_displacement(bool has_active_mount, bool mount_ridden) noexcept;
};

}  // namespace aoc::combat
