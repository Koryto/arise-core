#pragma once
// What a creature can tell of the floor under a player, and whether it may
// notice them at all (docs/creature-ai.md, "The player's grounded trail"):
// the landscape's own ground where the heights file has it, the player's
// own grounded trail (world/ground_trail.h), and -- for a rider -- what the
// ridden mount's own moves say of its footing (`MountFooting`).
//
// A rider leaves no trail: their moves come on the mount's channel, and a
// ride cuts the trail. Until Discord bug #16 (2026-10-10) a rider was
// therefore on a floor only within `mounted_band_cm` of the heights file's
// ground, and every other rider -- on a bridge, in a node town, a cave or a
// dungeon, and every rider anywhere on a server with no
// terrain/verra-heights.bin -- was "in the air", which
// `notice.ignore_airborne` keeps every creature from noticing. Retail's own
// notice test has no mount rule: a Slate Wolf, a Wilderherd Berserker and
// hawks turned on a player riding a ground mount, the Berserker's
// ActiveTargets named the rider's pawn (not the mount), and its hits landed
// on the pawn with the rider left seated (capture
// metalworking_construction_crates_de43a7, pkts 13097, 18245, 18307, 18820;
// docs/mounts.md, "Creatures notice a rider"). The mount's own movement mode
// says what the trail would have said: MOVE_Walking or MOVE_NavWalking is on
// a floor, anything else is not -- so a gryphon in flight is still passed
// over, as the server's own rule intends.
//
// Header-only and std-only (but for the landscape band of
// world/standing_height.h), so a test asks it with no server at all.
#include "world/ground_trail.h"
#include "world/monster_definition.h"
#include "world/standing_height.h"

#include <cmath>
#include <cstdint>
#include <optional>

namespace aoc::world {

/// Whether a move's movement mode is on a floor: MOVE_Walking (1) or
/// MOVE_NavWalking (2). The byte is UE's PackNetworkMovementMode: below the
/// custom threshold (16) the mode is its low three bits and bit 3 says the
/// ground mode is NavWalking; 16 and over is a custom mode
/// (docs/replicated-movement.md, "Handle 31 is how the client smooths a
/// creature"). An absent mode reads as 1 (packed_character_move.h).
inline bool grounded_movement_mode(uint8_t packed) {
    if (packed >= 16) return false;
    const uint8_t mode = packed & 7;
    return mode == 1 || mode == 2;
}

/// Whether a move's movement mode is MOVE_Falling (3): a jump, or a drop
/// off a ledge.
inline bool falling_movement_mode(uint8_t packed) { return packed < 16 && (packed & 7) == 3; }

/// What a ridden mount's own moves say of its footing. Fed every move its
/// rider sends on the mount's channel (`observe`; the receive path,
/// game_server_inbound.cpp), and stood on the ground when a ride starts --
/// a summoned mount stands on the ground (`ride_mount`).
struct MountFooting {
    static constexpr uint8_t kWalking = 1;
    /// The newest ridden move's movement mode, packed as the client sent it.
    uint8_t movement_mode = kWalking;
    /// When its moves left a floor, on the caller's monotonic clock in
    /// seconds; nothing while they are on one.
    std::optional<double> airborne_since_s;
    /// The floor of its last grounded move: its z less a player's standing
    /// height (retail's ground mount rides at its rider's own standing z:
    /// 30887.1 against the pawn's 30887.2 at the mount-up of capture
    /// de43a7). Nothing until one came. Through a jump's grace it is the
    /// floor however far the mount has gone flat since, exactly as a
    /// walker's jump keeps the floor it left (`GroundTrail::standing_floor_cm`
    /// asks `match_cm` only of a grounded head, never of one in the air).
    std::optional<double> floor_cm;

    void observe(uint8_t packed_mode, double z_cm, double t_s) {
        movement_mode = packed_mode;
        if (grounded_movement_mode(packed_mode)) {
            airborne_since_s.reset();
            if (std::isfinite(z_cm)) floor_cm = z_cm - kPlayerStandingHeightCm;
        } else if (!airborne_since_s) {
            airborne_since_s = t_s;
        }
    }

    /// On a floor at `now_s`: its newest move walks, or it is falling and
    /// left the floor no more than `grace_s` ago (a mount's jump, as a
    /// walker's jump keeps the floor it left). Flying, swimming, a custom
    /// mode or a fall longer than that is not.
    bool grounded(double now_s, double grace_s) const {
        if (grounded_movement_mode(movement_mode)) return true;
        if (!falling_movement_mode(movement_mode) || !airborne_since_s) return false;
        return now_s - *airborne_since_s <= grace_s;
    }
};

/// The numbers and switches `contender_ground` asks
/// (config/creature-ai.json "grounding" and "notice";
/// `CreatureAiTuning::ground_rule`).
struct ContenderGroundRule {
    double step_height_cm = 50;            // grounding.step_height_cm
    double airborne_grace_seconds = 1.5;   // grounding.airborne_grace_seconds
    double standing_match_cm = 300;        // grounding.standing_match_cm
    double mounted_band_cm = 250;          // grounding.mounted_band_cm
    bool rider_by_movement_mode = true;    // grounding.rider_by_movement_mode
    bool ignore_airborne = true;           // notice.ignore_airborne
};

struct ContenderGround {
    std::optional<double> floor_cm;
    bool grounded = false;
    bool mounted = false;
    bool unnoticeable = false;
    /// On a floor by a move seen this very move: not by a jump's grace (`grounded` stays true for it), nor by the
    /// benefit of the doubt of a player never seen to move. What `mount_summon_spot`'s `rider_grounded` rests on.
    bool on_floor_now = false;
};

/// What a creature can tell of the floor under a player at (x, y, z), the
/// middle of their capsule (docs/creature-ai.md):
///  1. on foot, the floor their grounded trail says they stand on
///     (`GroundTrail::standing_floor_cm`: a jump keeps the floor it left),
///     snapped to `landscape` only when within `step_height_cm` so a player
///     standing on a fence, pillar, rock ledge or slab above the landscape
///     keeps their elevated floor instead of flattening onto terrain below;
///  2. else, with no trail yet, `landscape` when their feet are within
///     `step_height_cm` of it;
///  3. riding (`ridden` names the mount's footing): within `mounted_band_cm`
///     of `landscape` is grounded (keeping `rider_floor` when more than
///     `step_height_cm` above terrain), else with `rider_by_movement_mode`
///     the mount's own walking/short-jump footing;
///  4. else, on foot and never seen to move -- logged in, standing -- their
///     z less a player's standing height, grounded;
///  5. else that same estimate, but not grounded: in the air past a jump,
///     a mount flying, swimming or long falling, or moved some way the
///     trail did not see. Not noticed (`ignore_airborne`), and not chased.
/// `on_floor_now` is true for 1 unless the trail's head is in the air (the jump's grace: the floor they left), for 2,
/// and for 3 within `mounted_band_cm` of `landscape` or on the mount's own footing unless it is jumping; never for 4
/// or 5.
inline ContenderGround contender_ground(double x, double y, double z, std::optional<double> landscape,
                                        const GroundTrail& trail, double now_s, const MountFooting* ridden,
                                        const ContenderGroundRule& rule) {
    ContenderGround out;
    out.mounted = ridden != nullptr;
    const double feet = z - kPlayerStandingHeightCm;
    if (out.mounted) {
        const bool jumping = !grounded_movement_mode(ridden->movement_mode);
        const double rider_floor = jumping && ridden->floor_cm ? *ridden->floor_cm : feet;
        if (landscape && std::abs(feet - *landscape) <= rule.mounted_band_cm) {
            out.floor_cm = std::abs(rider_floor - *landscape) <= rule.step_height_cm ? *landscape : rider_floor;
            out.grounded = true;
            out.on_floor_now = true;
        } else if (rule.rider_by_movement_mode && ridden->grounded(now_s, rule.airborne_grace_seconds)) {
            out.floor_cm = rider_floor;
            out.grounded = true;
            out.on_floor_now = !jumping;
        } else {
            out.floor_cm = feet;
            out.grounded = false;
        }
    } else if (const auto standing =
                   trail.standing_floor_cm(x, y, now_s, rule.airborne_grace_seconds, rule.standing_match_cm)) {
        out.floor_cm = landscape && std::abs(*standing - *landscape) <= rule.step_height_cm ? *landscape : *standing;
        out.grounded = true;
        out.on_floor_now = !trail.airborne();   // airborne: the floor they left, kept by the grace
    } else if (landscape && std::abs(feet - *landscape) <= rule.step_height_cm) {
        out.floor_cm = *landscape;
        out.grounded = true;
        out.on_floor_now = true;
    } else {
        out.floor_cm = feet;
        out.grounded = !trail.ever_grounded() && !trail.airborne() && !trail.cut_pending();
    }
    out.unnoticeable = rule.ignore_airborne && !out.grounded;
    return out;
}

}  // namespace aoc::world
