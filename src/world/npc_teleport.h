#pragma once
// Tank Grapple's pull (docs/grapple-pull.md). About a second into the cast
// the tank's key-3 hit, `Tank_Grapple_Teleport_Hit`, takes the creature it
// struck and stands it, in one step, a few metres in front of the tank,
// turned to face the tank. Nothing drags it: retail's server applies the
// hit's own teleport record, `InFrontOfInstigator`, whose script
// (`BP_TeleportToInstigatorScript`) picks the spot and whose last call is
// `SetActorLocationAndRotation` (protocol notes), and every
// client sees one ordinary movement update on the creature's own channel
// (docs/grapple-pull.md, "What the wire shows").
//
// Pure, the way world/npc_lunge.h is: which hit teleports, where the
// creature lands and which way it then faces, and what landing there does
// to the state a creature moves by. The caller, `GameServer::teleport_struck`
// (net/game_server/npc_movement.inl), sends the update.
#include "world/creature_ground.h"
#include "world/npc_combat.h"
#include "world/terrain_heights.h"

#include <cstdint>
#include <map>

namespace aoc::world {

/// `Tank_Grapple_Teleport_Hit`, the one hit record whose teleport this
/// server performs. Its `TeleportId` (`FAbilityHitRecordBase` +0x9F8,
/// client type layout) names
/// `InFrontOfInstigator` (0x5429e88bd2c90000, docs/re/teleport-records.json:
/// 123-128); of the seven hit records that name a teleport at all, it is the
/// only Tank one. Keyed by the hit's own id because the hit records this
/// server loads carry no `TeleportId`: design/effect-records.json's hits
/// have none, and design/ability-hits.json's `teleport` list is the
/// ability's own `TeleportRecordsIds`, which a `TeleportToLocation` notify
/// reads and this hit's path does not (docs/grapple-pull.md, "The chain in
/// the data"). Exporting the hit's `TeleportId` beside its effects would
/// let this read the record instead of naming the hit.
inline constexpr uint64_t kTankGrappleTeleportHit = 0x5429e88bdc3a08aeULL;

/// How far past both capsules `BP_TeleportToInstigatorScript` stands its
/// target: its own class default, `Padding` 300.0, with `Direction`
/// (1, 0, 0), straight ahead of the anchor, where its parent
/// `BP_TeleportToTeleportTargetScript` defaults to 0 and (-1, 0, 0), behind
/// (docs/re/teleport-scripts.txt:357-358 and :74). A script's default, not a
/// record's field, so no export this server loads carries it.
inline constexpr double kInFrontOfInstigatorPaddingCm = 300.0;

/// How far across `place_spawn` (world/creature_ground.h) looks for the floor
/// a pull stands what it teleported on, a creature (`GameServer::teleport_struck`)
/// or a player (`GameServer::pull_player`): retail `BP_TeleportToInstigatorScript`
/// inherits `RadialTolerance = 100.0` (docs/grapple-pull.md:108,
/// docs/re/teleport-scripts.txt:72) and falls back to the anchor's own location
/// when no floor fits within 1 m rather than scattering the target metres away.
inline constexpr double kInFrontOfInstigatorFloorSearchCm = 100.0;

/// How far above or below the anchor's feet a pull's floor may lie: the
/// script's inherited `VerticalTolerance = 200.0` (docs/re/teleport-scripts.txt:73),
/// passed to `FindValidTeleportLocation` beside `RadialTolerance` (:109, :136).
/// The search's use of it is not decoded (docs/grapple-pull.md, "Not settled"
/// 3): a floor further off is taken as one it does not find (INFERRED from the
/// parameter's name).
inline constexpr double kInFrontOfInstigatorVerticalToleranceCm = 200.0;

/// Whether a landing of `hit_record_id` teleports what it struck in front
/// of whoever landed it.
inline bool teleports_in_front_of_instigator(uint64_t hit_record_id) {
    return hit_record_id == kTankGrappleTeleportHit;
}

/// What a teleport is anchored on -- for `InFrontOfInstigator` the
/// `Instigator`, the tank that landed the hit: where it stands, the way it
/// faces, and its own capsule radius.
struct TeleportAnchor {
    double x_cm = 0, y_cm = 0, z_cm = 0;
    double yaw_deg = 0;
    double radius_cm = 0;
};

/// Where a teleported creature stands, and the way it then faces.
struct NpcTeleport {
    double x_cm = 0, y_cm = 0, z_cm = 0;
    double yaw_deg = 0;
};

/// Where `BP_TeleportToInstigatorScript` stands a creature whose own capsule
/// radius is `creature_radius_cm` (`NpcCombatant::body_radius_cm`, already
/// scaled) and whose standing height is `creature_standing_height_cm`
/// (`standing_height_of`), anchored on `instigator` (docs/grapple-pull.md,
/// "Where it puts the target"):
///
/// - x, y: `CalculateDesiredLocation`'s own -- the anchor, plus `Direction`
///   (1, 0, 0) turned by the anchor's own rotation, times both capsule radii
///   plus `Padding`. Straight ahead along the way the anchor faces,
///   whichever side of it the creature stood on: for the captured second
///   use, a player's 22 cm and a Minotaur Berserker's 90 put it 412 cm ahead.
/// - yaw: `GetFinalTeleportTransform`'s own, the heading from where it lands
///   toward the anchor: it is turned to face the tank.
/// - z: the rule a GM spawn stands on (`gm_spawn_height_cm`,
///   world/standing_height.h). The landscape's own ground there plus the
///   creature's own standing height, wherever the anchor itself stands on
///   the landscape; else the anchor's own floor, swapped for the creature's
///   height -- feet level with the anchor's, which is the script's own
///   desired z (`halfheight(target) - halfheight(anchor)`) before its ground
///   search.
///
/// Retail's ground search (`FindValidTeleportLocation`, protocol-ref) is not
/// decoded: no collision, line of sight or navmesh is asked here. Where
/// retail would fall back to the anchor's own spot or refuse, this still
/// stands the creature on the ground under the desired point
/// (docs/grapple-pull.md, "Not settled" 3), 2 cm over its half-height where
/// retail's stood 4-5 ("Not settled" 4).
NpcTeleport in_front_of_instigator(const TeleportAnchor& instigator, double creature_radius_cm,
                                   double creature_standing_height_cm, const TerrainHeights& terrain);

/// Whether a pull keeps `to` rather than stand its target where `place_spawn` (world/creature_ground.h) put it:
/// when it found no floor, or only the first floor under feet in the open past `SettleReach`'s reach (`far_out`
/// with none of `was_inside`, `buried`, `cramped`). That last search is a spawn point's, as retail's SnapToGround
/// finds a floor however far down; for a pull it took the landscape 49 m under a town floor the collision files
/// lack, where `to`'s height is the tank's own floor (docs/grapple-pull.md, "Not settled" 3, which quotes the
/// round's log). A floor within the reach, and the way out of a solid, stand as they did.
bool pull_keeps_height(const SpawnGround& placed);

/// Whether `placed` is a floor the pull would stand its target on (known, not `pull_keeps_height`) whose feet lie more
/// than `kInFrontOfInstigatorVerticalToleranceCm` from the anchor's feet (`anchor_feet_cm`). Retail's search then fails
/// at the spot in front, tries the anchor's own spot, and failing that does not teleport (`GetFinalTeleportTransform`,
/// docs/grapple-pull.md:136-146). #1719: a tank facing up Tangled Post's stairs had the spot ahead settle 33.6 m down,
/// under the stairs, onto the mountain inside the ruin.
bool pull_floor_too_far(const SpawnGround& placed, double anchor_feet_cm, double standing_cm);

/// Where a pull stands its target: `to` when `pull_keeps_height`, else where `placed` says.
NpcTeleport pull_destination(const NpcTeleport& to, const SpawnGround& placed);

/// Stands `npc` where `to` says and turns it to `to.yaw_deg`, the facing
/// `facing` (GameServer's `npc_facing_`, keyed by actor) records, and ends
/// whatever walk it was on: its entry in `walks` (GameServer's
/// `npc_walkers_`) goes, a chase, a walk home, a leash walk, a lunge or a
/// GM's `!walk` alike. A walk in flight keeps its own position
/// (`NpcWalk::x`, world/npc_walk.h) and would step the creature on from
/// where it stood; with it gone, the fight's next `chase`, `lunge` or
/// `walk_to_leash_point` starts afresh from where it now stands
/// (docs/grapple-pull.md, "What this server has to do", 4). A template only
/// for the walker's own type, which is the caller's.
template <typename Walks>
void apply_teleport(NpcCombatant& npc, const NpcTeleport& to, Walks& walks, std::map<uint64_t, double>& facing) {
    npc.x = to.x_cm;
    npc.y = to.y_cm;
    npc.z = to.z_cm;
    facing[npc.actor_guid] = to.yaw_deg;
    walks.erase(npc.actor_guid);
}

}  // namespace aoc::world
