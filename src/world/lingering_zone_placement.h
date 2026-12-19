#pragma once
// Ground placement and attachment policy for lingering ability zones
// (`AAoCAbilityLingeringEffect` and Blueprint ground fields).
//
// Retail PCAP evidence:
//   - `pcaps/mage_combat_ability_rotation.zip`:
//     * `aoc_mage_ability_rotation_arcane_eye.pcap` pkt 129 (`Mage_ArcaneEye`,
//       `attach=AttachedInstigator`): caster capsule center Z = 11856.2 cm;
//       attached to `CharacterMesh0` (feet at 11758.2 cm) with
//       `LocationOffset = (0.03, 0.0, +98.0)` so the eye hovers at chest height.
//     * `aoc_mage_ability_rotation_arcane_circle.pcap` pkt 147
//       (`Mage_ArcaneCircle_Linger`, `origin=Owner`, `attach=None`): spawned at
//       `SerializeNewActor.Location.Z = 11758.2` cm — exactly `98.0 cm`
//       (`kPlayerStandingHeightCm`) below the caster's capsule center.
//   - `pcaps/captures.zip`:
//     * `aoc_tank_ability_rotation_20260203_165606.pcap` pkt 1969
//       (`Tank_IronAura`, `origin=Instigator`, `attach=AttachedInstigator`):
//       attached to `CharacterMesh0` (feet) with `LocationOffset = (0.03, 0, 0)`.
//
// Actor positions (`ClientState::position_current[2]`, `NpcCombatant::z`,
// `ActivePet::where[2]`, `ActiveMount::where[2]`) store capsule-center Z, NOT
// feet/ground Z. Spawning unattached caster-origin or creature-origin ground
// zones directly at capsule-center Z floated them ~98..146+ cm in the air,
// and attaching player ground auras to the pawn root without `CharacterMesh0`
// floated them +98 cm above the ground.
#include "abilities/lingering_zone_catalog.h"
#include "world/standing_height.h"
#include "world/world_ground.h"

#include <array>
#include <optional>

namespace aoc::world {

/// Pure, server-independent placement and attachment resolver for lingering zones.
class LingeringZonePlacement {
public:
    /// Maximum vertical drop when settling an unattached zone's feet Z onto
    /// `WorldGround` (matches `kGmOnLandscapeBandCm`: covers jumps, ledges, and
    /// downward slopes without falling through elevated town floors or bridges).
    static constexpr double kGroundSettleDownCm = kGmOnLandscapeBandCm;

    /// Maximum upward lift when settling an unattached zone onto uphill terrain
    /// or a floor under an offset spawn point (e.g. `Hunting_Trap`,
    /// `Mage_ConeOfCold_Lingering2..9`) without snapping onto roofs overhead.
    static constexpr double kGroundSettleRiseCm = 150.0;

    /// Whether the zone's design `origin` anchors on the casting actor rather
    /// than a clicked ground target (`HitLocation`).
    static bool stands_on_caster(const abilities::LingeringZone& zone);

    /// Whether an attached player zone intentionally hovers at capsule/chest
    /// height instead of feet height (retail `Mage_ArcaneEye` pkt 129:
    /// `CharacterMesh0` + `LocationOffset = (0, 0, +98.0)`).
    static bool hovers_at_capsule_center(const abilities::LingeringZone& zone);

    /// Computes the world ground Z for an unattached lingering zone placed
    /// relative to an actor whose capsule center sits at `actor_z_cm` with
    /// standing height `actor_standing_height_cm`.
    ///
    /// 1. Starts from `feet_z = actor_z_cm - actor_standing_height_cm`.
    /// 2. If `ground` is provided, settles `(x_cm, y_cm, feet_z)` with bounded
    ///    `SettleReach{kGroundSettleDownCm, kGroundSettleRiseCm, false}` so
    ///    mid-jump casts and horizontally offset zones conform to terrain and
    ///    structure floors.
    /// 3. Falls back to `feet_z` when no ground surface exists in range.
    /// 4. Applies any literal `spawn_offset_z` afterwards.
    static double ground_z(const WorldGround* ground, double x_cm, double y_cm,
                           double actor_z_cm, double actor_standing_height_cm,
                           double spawn_offset_z = 0.0);

    /// World Z tracked for an attached (`follows_owner()`) zone whose owner's
    /// capsule center is at `owner_z_cm`.
    static double attached_world_z(double owner_z_cm, double owner_standing_height_cm,
                                   const abilities::LingeringZone& zone);

    /// Relative attachment offset (`FRepAttachment::LocationOffset`, handle 10)
    /// when attaching a `follows_owner()` player zone to `CharacterMesh0`.
    static std::array<double, 3> attachment_offset_for(const abilities::LingeringZone& zone);

    /// Applies yaw-rotated XY and literal Z from `offset` onto `(x_cm, y_cm, z_cm)`.
    static std::array<double, 3> apply_spawn_offset(double x_cm, double y_cm, double z_cm,
                                                    double yaw_deg,
                                                    const std::array<double, 3>& offset);

    /// Resolves the final placement `(x, y, z)` for a player-cast lingering zone.
    /// Clicked `HitLocation` zones keep `trigger_location` unchanged (already
    /// raycasted to ground by the client); caster-origin and no-aim-point zones
    /// resolve to feet/ground Z (or `attached_world_z` if `follows_owner()`).
    static std::array<double, 3> resolve_caster_spot(
        const WorldGround* ground, const std::array<double, 3>& caster_pos,
        double caster_yaw_deg, double caster_standing_height_cm,
        const abilities::LingeringZone& zone,
        const std::optional<std::array<double, 3>>& trigger_location);

    /// Resolves the final placement `(x, y, z)` for a creature-placed lingering
    /// zone anchored at `anchor_pos` (a player, pet, mount, or NPC capsule center).
    /// Applies yaw-rotated `zone.spawn_offset` when `stands_on_caster(zone)` (e.g.
    /// Skla'Risha's 7 Liquefaction zones and Submerge triangle), then settles Z
    /// onto the floor underneath (or `attached_world_z` when `zone.follows_owner()`).
    static std::array<double, 3> resolve_creature_spot(
        const WorldGround* ground, const std::array<double, 3>& anchor_pos,
        double anchor_standing_height_cm, const abilities::LingeringZone& zone,
        double anchor_yaw_deg = 0.0);
};

}  // namespace aoc::world
