#pragma once
// Motion, gap-closing, and target-binding policy for NPC charge/lunge swings.
//
// Fixes three systemic causes of mobs standing in place during a charge/lunge
// cast and teleporting onto the player when the ability finishes:
// 1. `wants_target_primitive_on_jump`: preserves `Targets[0]` / `ActiveTargets`
//    when `jump_npc_attack` / `release_npc_attack` jumps out of a held montage
//    loop (e.g. `GraveyardGolem_BoundingCharge`, `Raptor_ChargeBite`,
//    `Bear_Ravage`, `GoblinFlayer_SeveringSpin`, `BanditPirateCaptain_CutlassBarrage`).
// 2. `is_gap_closing_charge`: classifies gap-closing charges/rushes/spins/dives
//    even when the StateTree option gates only `within_cm` rather than `beyond_cm`,
//    without misclassifying stationary melee bashes (`BanditCaptain_Bash`).
// 3. `can_lunge_override_walker`: allows authored `VelocityToLocation` lunges
//    (such as `Dunir_Fighter_AnvilSlam`) to replace lingering `ambient` or `home`
//    walkers instead of silently returning and leaving the mob stationary.

#include "abilities/npc_attack_catalog.h"
#include "abilities/npc_attack_plan.h"

#include <cstdint>
#include <optional>
#include <string_view>

namespace aoc::abilities {

/// Computed travel window `[start_at, until]` (montage seconds) for a charge
/// or gap-closing swing that has no authored `VelocityToLocation` lunge notify.
struct ChargeTravelSpan {
    double start_at = 0.0;
    double until = 0.0;

    bool valid() const noexcept { return until > start_at; }
};

/// Policy for NPC charge/lunge motion travel, walker preemption, and target primitive retention.
class NpcSwingMotionPolicy final {
public:
    /// Returns true if `ability_name` carries a charge/rush/gap-closing motion token
    /// (extending `NpcAttackCatalog::charge_marked` with `ravage`, `barrage`,
    /// `severingspin`, `divebomb`, `pounce`, `mushroommissile`, `slashingswirl`,
    /// `etherealshift`, `spincharge`, and non-stationary `headbutt`, while keeping
    /// non-root-motion stationary bashes excluded).
    static bool has_gap_closing_motion_name(std::string_view ability_name) noexcept;

    /// Returns true if a non-projectile swing travels across a gap to reach its target.
    static bool is_gap_closing_travel(const world::NpcPlanOption* option,
                                      const NpcSwing& swing,
                                      double flight_seconds,
                                      double volume_slack_cm) noexcept;

    /// Computes the `[start_at, until]` travel span (montage seconds) for a gap-closing
    /// charge/rush swing without authored `VelocityToLocation` windows.
    /// Pure hit-window charges with long active windows (>= 0.5 s, e.g. `Ram_Charge`,
    /// `Hoarder_SpinCharge`) begin moving when their hit window opens; multi-hit point-hit
    /// gap-closers (`Bear_Ravage`, `BanditPirateCaptain_CutlassBarrage`, `BanditCaptain_Bash`)
    /// close by their first damaging blow (after `cast_duration` windup when non-held).
    static ChargeTravelSpan charge_travel_span(const NpcSwing& swing,
                                               std::optional<double> tail_section_at = std::nullopt) noexcept;

    /// Returns true when a montage jump/release update (`jump_npc_attack` /
    /// `release_npc_attack`) should preserve `Targets[0]` / `ActiveTargets`
    /// on the client instead of clearing them.
    static bool wants_target_primitive_on_jump(uint64_t target_actor,
                                               const NpcSwing& swing) noexcept;

    /// Returns true when an authored swing lunge may replace an existing walker.
    /// Allows preempting `back`, `chase`, `ambient`, and `home` walkers while
    /// preserving GM `!walk`, `push`, and `leash` walkers.
    static bool can_lunge_override_walker(bool is_back,
                                          bool is_chase,
                                          bool is_ambient,
                                          bool is_home) noexcept;
};

}  // namespace aoc::abilities
