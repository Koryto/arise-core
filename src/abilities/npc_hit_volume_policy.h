#pragma once
// Hit-volume usability and selection policy for NPC swing landings (`npc_attacks.cpp`).
//
// Certain authored NPC targeting records declare a degenerate volume with zero
// effective reach (e.g. `Ooze_Magma_BlobCatapult_Targeting` has a single Sphere
// at `[0, 0, 0]` with `sphere_radius: 0.0`). Previously, `by_volume` returned
// `true` unconditionally whenever `!swing.lunges.empty()` before checking
// `volumes_forward_reach_cm(landing.volumes, scale) > 0.0`, causing the server
// to test hits against a 0 cm sphere while `lunge_stop_short_cm` stopped the
// ooze outside the 34 cm player capsule radius — resulting in 0 damage on every
// cast.
//
// `NpcHitVolumePolicy` guarantees degenerate zero-extent volumes always fall
// back to reach-based hit evaluation even on lunge/charge/in-place swings.

#include "abilities/npc_hit_volume.h"
#include "abilities/targeting_catalog.h"

#include <vector>

namespace aoc::abilities {

/// Evaluates whether an NPC swing landing has a usable hurtbox volume.
class NpcHitVolumePolicy final {
public:
    /// Returns true iff `volumes` contains at least one authored volume with a
    /// strictly positive forward reach at `scale`.
    static bool has_usable_volume(const std::vector<AbilityReach>& volumes,
                                  double scale = 1.0) noexcept;

    /// Returns true iff any volume in `volumes` uses `EShapeOriginOffset::OFFSET_AoE`
    /// (`origin == 1`), meaning it is centered at the snapshotted target position
    /// rather than at the caster's mesh (`ClayDunzenkell_Cleric_ChainsOfSilence`,
    /// `Undead_Dunir_Cleric_ChainsofSuffocation`, `BloodCultist_RottenEruption`).
    static bool has_aoe_origin(const std::vector<AbilityReach>& volumes) noexcept;

    /// Decides whether a swing landing should be evaluated against `volumes`
    /// rather than falling back to distance reach.
    static bool should_evaluate_by_volume(bool hit_volumes_enabled,
                                          const std::vector<AbilityReach>& volumes,
                                          bool in_place,
                                          bool has_lunge_or_charge_travel,
                                          bool swing_reaches_by_volume,
                                          double start_edge_cm,
                                          double body_radius_cm,
                                          double volume_slack_cm,
                                          double scale = 1.0,
                                          bool aoe_origin = false) noexcept;
};

}  // namespace aoc::abilities
