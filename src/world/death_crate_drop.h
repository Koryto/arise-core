#pragma once
// ============================================================================
//  world/death_crate_drop.h
//
//  A crate on the back when its carrier dies (docs/trading.md section 6,
//  "A carrier's death", and "M5 as built"): the user's rule of 2026-10-04,
//  "when dying crates need to drop off back". A player who dies with a trade
//  crate in EquipSlot::CargoHold (53) has it laid on the ground where they
//  died, as the crate it was -- the same ground actor (AAoCCargoActor) and
//  pick-up (F), the same instance GUID, CrateGuid, node and quality
//  (world/dropped_crates.h) -- through the path a General_DropCrate
//  takes (features/inventory/net/carried_crate_transfer.h `lay_down`):
//  off the back and into its row of item.ground_crates (#646) in one stored
//  write, then onto the ground in memory, so it is in one place, never two,
//  never none, and a restart stands it again from its row. A crate mule out
//  at the death keeps its own rule: put away first, its saddle bags' crates
//  beside where it stood (world/mule_cargo_drop.h).
//
//  Retail's rule is not captured: no captured player death carries a crate.
//  The tank's in town (aoc_tank_dying pkt2067-2070) and the corrupted
//  rogue's (pkt312-313), decoded 2026-10-04, lose backpack items into a
//  PlayerLootPile and nothing from slot 53 (docs/gathering-wire.md); the
//  one cargo actor either capture opens (the rogue's, pkt2196) is a crate
//  lying 500 m from the corpse, shown 16 s after the death. The client's own
//  `UCrateFunctionLibrary::DropCrates(World, CrateStorageComponent,
//  WorldLocation, WorldQuat, Instigator)` -- every crate of a storage
//  dropped at a point -- says the game has the means. config/trade.json's
//  `death_drops_crate` (on by default) turns it off: the crate then stays
//  on the back through the death and the revive.
//
//  A character that LEAVES the world with a crate on the back (a logout, a
//  time-out, a restart) has it laid on the ground the same way
//  (features/inventory/net/carried_crate_transfer.h `drop_departed`): where the server
//  last had them, 70 cm ahead at their facing, on the floor there
//  (`crate_floor_landing`), so one that left from a jump or a door frame does
//  not leave it hanging in the air. Z only: no door or line check -- a
//  pick-up has no wall rule either (`pickup_reach_cm`).
//
//  Pure: when a death's crate is looked at, what it comes to, and where it
//  lands. features/inventory/net/carried_crate_transfer.h (`settle_death`)
//  reads the inventory and does the writes; GameServer::settle_player_death
//  and `revive_player` ask it.
// ============================================================================
#include "world/death_crate_ledger.h"
#include "world/dropped_crates.h"
#include "world/terrain_heights.h"

#include <array>
#include <optional>
#include <string_view>
#include <vector>

namespace aoc::world {

/// How far up or down from the carrier's feet the floor under the crate --
/// the landscape's own ground, world/terrain_heights.h -- is looked for:
/// the 3 m band a despawning mule's crates take the landscape within
/// (world/mule_cargo_drop.h, kMuleCrateSameFloorCm). A death in the air
/// past a jump, or in the saddle, finds its floor; a node town's own
/// landscape, which the heights file does not have, finds none and keeps
/// the carrier's own height.
inline constexpr double kDeathCrateFloorReachCm = 300.0;

/// What a death's look at the back comes to.
enum class DeathCrateFate {
    NoCrate,       // nothing on the back: settled
    Off,           // `death_drops_crate` is off: it stays on the back, settled
    NowhereKnown,  // where the character died is not known: tried again
    Drop,          // lay it on the ground where they died
};

inline DeathCrateFate decide_death_crate(bool rule_on, bool crate_on_back, bool position_known) {
    if (!crate_on_back) return DeathCrateFate::NoCrate;
    if (!rule_on) return DeathCrateFate::Off;
    if (!position_known) return DeathCrateFate::NowhereKnown;
    return DeathCrateFate::Drop;
}

/// Whether a fate settles the death by itself (`Drop` settles it only once
/// the crate is on the ground).
inline bool death_crate_settles(DeathCrateFate fate) {
    return fate == DeathCrateFate::NoCrate || fate == DeathCrateFate::Off;
}

/// The reason a fate gives, for the log.
inline std::string_view death_crate_reason(DeathCrateFate fate) {
    switch (fate) {
    case DeathCrateFate::NoCrate: return "no crate is on the back";
    case DeathCrateFate::Off: return "death_drops_crate is off: it stays on the back";
    case DeathCrateFate::NowhereKnown: return "where the character died is not known";
    case DeathCrateFate::Drop: return "it is laid on the ground where they died";
    }
    return "";
}

/// Where the feet are of a pawn whose reported location (its capsule's
/// middle) is `pawn_z`: TerrainHeights::kCapsuleMiddleAboveGroundCm under it.
inline double death_crate_feet_z(double pawn_z) { return pawn_z - TerrainHeights::kCapsuleMiddleAboveGroundCm; }

/// Where a dead carrier's crate lands: where a General_DropCrate of theirs
/// would have put it (`crate_landing`: 70 cm ahead at their yaw), and as
/// high over the floor there (`floor_z`, found within
/// `kDeathCrateFloorReachCm` of their feet) as a living drop lands over its
/// dropper's floor -- `kCrateBelowPawnCm` under a pawn's middle, which stands
/// `kCapsuleMiddleAboveGroundCm` over it -- so a corpse that was in the air
/// or in the saddle still leaves its crate on the ground. With no floor
/// known there, from the carrier's own height, as a living drop. It rests
/// `kCrateRestAboveSpawnCm` above its spawn, level.
inline CrateLanding death_crate_landing(const std::array<double, 3>& pawn, double facing_deg,
                                        std::optional<double> floor_z) {
    auto landing = crate_landing(pawn, facing_deg);
    if (floor_z) {
        const double z = *floor_z + TerrainHeights::kCapsuleMiddleAboveGroundCm - kCrateBelowPawnCm;
        landing.spawn[2] = z;
        landing.rest[2] = z + kCrateRestAboveSpawnCm;
    }
    return landing;
}

/// Where a crate lands for a carrier who is no longer there to put it down:
/// the landing, and what it was found against.
struct CrateFloorLanding {
    CrateLanding landing;
    std::optional<double> floor_z;  // the floor found within kDeathCrateFloorReachCm of the feet, if any
    double feet_z = 0;              // where the carrier's feet were (`death_crate_feet_z` of their location)
};

/// The one rule for the floor under a crate laid down for a carrier who died
/// or left the world (#646): 70 cm ahead of `pawn` at `facing_deg` (a
/// General_DropCrate's spot, `crate_landing`), on the floor there within
/// `kDeathCrateFloorReachCm` of their feet -- the nearest of `landscape_at(x,
/// y)` and `structures_at(x, y)`, a tie going to the higher (`crate_floor_z`)
/// -- else from their own height, as a living drop. Z only. `landscape_at`
/// answers the landscape's ground at a point (nothing where it has none),
/// `structures_at` the docks and bridges there; the server hands in its
/// terrain and its world ground (CarriedCrateTransfer, whose sink has both).
template <typename LandscapeAt, typename StructuresAt>
CrateFloorLanding crate_floor_landing(const std::array<double, 3>& pawn, double facing_deg,
                                      const LandscapeAt& landscape_at, const StructuresAt& structures_at) {
    CrateFloorLanding found;
    const auto ahead = crate_landing(pawn, facing_deg);
    found.feet_z = death_crate_feet_z(pawn[2]);
    found.floor_z = crate_floor_z(found.feet_z, kDeathCrateFloorReachCm, landscape_at(ahead.spawn[0], ahead.spawn[1]),
                                  structures_at(ahead.spawn[0], ahead.spawn[1]));
    found.landing = death_crate_landing(pawn, facing_deg, found.floor_z);
    return found;
}

}  // namespace aoc::world
