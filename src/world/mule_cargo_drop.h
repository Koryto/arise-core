#pragma once
// ============================================================================
//  world/mule_cargo_drop.h
//
//  A crate mule's cargo when the mule despawns (docs/trading.md 4.6 and
//  section 6, "Mule cargo"): the user's rule of 2026-10-03, "when despawning
//  a crate mule the crates on the mule should drop onto the ground". Every
//  way a summoned mule ends -- dismissed with its item or ServerDesummonMount,
//  replaced by another summon, failed to spawn on the client, its rider
//  dead, its owner's connection gone -- lays each crate in its saddle bags
//  on the ground beside where it stood, as the crate it was
//  (world/dropped_crates.h: the same ground actor and pick-up, the same
//  instance GUID, CrateGuid, node and quality), and stores the
//  bags empty. Retail's rule for a dismissed mule is not captured;
//  config/trade.json's `mule_despawn_drops_crates` (on by default) turns
//  this off, and the bags then keep their crates for the next summon, the
//  rule M3 was built with.
//
//  Pure: whether a despawn lays anything down, where each crate lands, and
//  what the writes leave in the bags. net/game_server/crate_drop.inl
//  (`drop_mule_cargo`) does the writes. The search for a clear spot is
//  `crate_spot_along`, which a killed wagon's crates share
//  (`wagon_crate_spot`: a ring round the wagon, one spot per crate slot;
//  features/caravans/net/wagon_cargo_drop.h lays them).
//
//  The order of the writes (M3's rule, docs/trading.md 4.6: a crate is in
//  one place, never in none):
//  1. Each loaded bag's crate is laid on the ground -- in memory only, as
//     every crate on the ground is; nothing stored changes.
//  2. The bags are stored without the crates laid down, and each of those
//     crates' row of item.ground_crates (#646, migration 190) is written,
//     all in one transaction (CharacterPersistence::store_mule_cargo_emptied,
//     MuleCargoStore::save with the rows as its companion). Each crate's bag
//     row goes, and with it its instance's entry in item.instances
//     (migration 48's trigger), while its ground row registers the instance
//     there again, in that commit: the crate is in its bag or in its ground
//     row, never in two tables (`mule_ground_rows` says which crates get a
//     row). The pick-up that puts it in an inventory takes the row in its
//     own transaction.
//  A server stopped between the two finds each crate in its bag, where the
//  store still has it. A store that fails takes the crates off the ground
//  again, before anyone can have picked one up, and they stay in the bags:
//  `PutBack`; no row exists, the transaction having gone back with the rest.
//  A store whose outcome cannot be read afterwards (`Unknown`) puts them
//  back in memory too and leaves the rows alone: the crate is in its bag row
//  or in its ground row, and the next start finds it where the database has
//  it. A crate that cannot be laid down (no NetGUID block for it) stays in
//  its bag: `StaysInBag`. Once the store has taken the empty bags, the
//  crate is the ground's alone and stands from its row after a restart; one
//  whose owner's bags are memory only has no row and is lost with the
//  restart, as it loses those bags (docs/trading.md "M5 as built").
// ============================================================================
#include "items/mule_cargo.h"
#include "world/dropped_crates.h"
#include "world/terrain_heights.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <optional>
#include <string_view>
#include <vector>

namespace aoc::world {

// ---- Whether a despawn lays anything down ---------------------------------

enum class MuleCargoDrop {
    Drop,          // lay the crates down
    NoBags,        // not a crate mule
    NotRead,       // the stored cargo was not read this session: nothing is known to lay down
    Empty,         // nothing in the bags
    Off,           // `mule_despawn_drops_crates` is off: the bags keep them
    OutElsewhere,  // the same mule is out on another connection of the character: its bags are that one's
};

/// What a despawning mule's bags come to. `out_elsewhere`: another
/// connection has the character's same mule item out and not leaving -- a
/// relog that summoned it again before the old connection went -- whose
/// open already showed these bags, so they stay with it.
inline MuleCargoDrop decide_mule_cargo_drop(bool rule_on, bool saddle_bags, bool cargo_read, size_t loaded,
                                            bool out_elsewhere) {
    if (!saddle_bags) return MuleCargoDrop::NoBags;
    if (!cargo_read) return MuleCargoDrop::NotRead;
    if (!loaded) return MuleCargoDrop::Empty;
    if (!rule_on) return MuleCargoDrop::Off;
    if (out_elsewhere) return MuleCargoDrop::OutElsewhere;
    return MuleCargoDrop::Drop;
}

/// The reason a decision gives, for the log.
inline std::string_view mule_cargo_drop_reason(MuleCargoDrop decision) {
    switch (decision) {
    case MuleCargoDrop::Drop: return "its crates are laid on the ground";
    case MuleCargoDrop::NoBags: return "it has no saddle bags";
    case MuleCargoDrop::NotRead: return "its stored cargo was not read this session";
    case MuleCargoDrop::Empty: return "its saddle bags are empty";
    case MuleCargoDrop::Off: return "mule_despawn_drops_crates is off: they stay in the bags for the next summon";
    case MuleCargoDrop::OutElsewhere:
        return "the same mule is out again on another connection of the character: they stay in its bags";
    }
    return "";
}

/// Whether a despawning mule's crates are loot rather than laid down on
/// purpose (DroppedCrate::mule_lost, world::crate_is_loot; docs/accounts.md
/// "Crates"): the mule was killed (`mule_dead`), or it was put away while
/// its owner lay dead (`owner_dead`). A death puts away any mount that is
/// out, ridden or not (PlayerDeathReconciler's PutMountAway when the
/// connection has a mount out), so every crate mule out at its owner's
/// death counts, not only one the owner rode. A dismissal, another summon,
/// a failed spawn or the owner leaving the world, while alive, are not.
inline bool mule_crates_lost(bool mule_dead, bool owner_dead) { return mule_dead || owner_dead; }

// ---- Where each crate lands -------------------------------------------------

/// From the mule's middle to a crate beside its flank.
inline constexpr double kMuleCrateSideCm = 100.0;
/// Two crates closer than this, centre to centre, overlap: a starter crate
/// is under 80 cm across.
inline constexpr double kMuleCrateClearCm = 90.0;
/// How many spots out along its side a crate tries before it takes the
/// first one anyway.
inline constexpr int kMuleCrateTries = 5;
/// A crate on the ground counts against a spot only on the mule's own floor:
/// within this much of the mule's height (world/standing_height.h's
/// `kGmOnLandscapeBandCm`, the same 300 cm).
inline constexpr double kMuleCrateSameFloorCm = 300.0;

struct MuleCrateSpot {
    double x = 0, y = 0;
    double yaw_deg = 0;
};

/// The first spot out along `heading_deg` from `origin` that is clear of the
/// crates on the ground: `first_cm` out, then `kMuleCrateClearCm` further at a
/// time. A spot is taken by a crate (`occupied`, each crate's spawn) on the
/// origin's floor (within `kMuleCrateSameFloorCm` of its height) closer than
/// `kMuleCrateClearCm`. After `kMuleCrateTries` the first spot is taken
/// anyway, since a crate lying on another is better than one not laid down.
/// The crate faces `yaw_deg`. The one search a mule's bags and a wagon's slots
/// share.
inline MuleCrateSpot crate_spot_along(const std::array<double, 3>& origin, double heading_deg, double yaw_deg,
                                      double first_cm, const std::vector<std::array<double, 3>>& occupied) {
    constexpr double kPi = 3.14159265358979323846;
    const double heading = heading_deg * kPi / 180.0;
    const auto at = [&](double out) {
        return MuleCrateSpot{origin[0] + out * std::cos(heading), origin[1] + out * std::sin(heading), yaw_deg};
    };
    const auto clear = [&](const MuleCrateSpot& spot) {
        for (const auto& other : occupied)
            if (std::abs(other[2] - origin[2]) <= kMuleCrateSameFloorCm &&
                std::hypot(other[0] - spot.x, other[1] - spot.y) < kMuleCrateClearCm)
                return false;
        return true;
    };
    for (int tried = 0; tried < kMuleCrateTries; ++tried) {
        const auto spot = at(first_cm + tried * kMuleCrateClearCm);
        if (clear(spot)) return spot;
    }
    return at(first_cm);
}

/// Where saddle bag `bag`'s crate (0 or 1) lands beside a mule standing at
/// `mule` and facing `facing_deg`: bag 1's to its left, bag 2's to its right
/// (which bag hangs on which flank is not captured; this server's choice),
/// `kMuleCrateSideCm` out from its middle, square to the way it faced -- so
/// the two crates of one mule lie 2 m apart. A spot within
/// `kMuleCrateClearCm` of a crate already on the ground on the mule's floor
/// moves out along that side (`crate_spot_along`). The crate faces the way
/// the mule did.
inline MuleCrateSpot mule_crate_spot(const std::array<double, 3>& mule, double facing_deg, size_t bag,
                                     const std::vector<std::array<double, 3>>& occupied) {
    const double yaw = wrapped_yaw_deg(facing_deg);
    // UE's yaw turns from +X towards +Y, so the mule's left is its yaw less
    // 90 degrees (the summon's "a little to its left" is a yaw less 8).
    return crate_spot_along(mule, bag == 0 ? yaw - 90.0 : yaw + 90.0, yaw, kMuleCrateSideCm, occupied);
}

/// How far from a killed wagon's middle its crates land. SERVER CHOICE, from
/// one measurement: in both retail kills a crate opened 6.3-6.6 m from the
/// point the lethal hit struck the wagon, in no consistent direction
/// (docs/caravans-kill.md P8, section 4.5: 6.60 m in L, 6.27 m in A). Where it
/// lies from the wagon's own middle is NOT ANSWERED (neither capture holds the
/// wagon's position), so this is the middle of that band, round the wagon.
/// Reachable by what the server has: a hand pick-up measures from the picker
/// to the crate, 500 cm by default (CrateDropSettings::pickup_reach_cm), so a
/// player walks up to a crate and takes it, and the wagon's own Collect Cargo
/// reaches 1500 cm round the wagon (CaravanCollect::kReachCm); every spot
/// `wagon_crate_spot` can give, stepped out as far as it goes, is inside that.
/// A wagon that is a raft (docs/caravans-rules.md) lands its crates by
/// `crate_floor_z` too: over deep water that finds no floor, and the crate is
/// laid at the wagon's height over the water -- possibly out of reach. No
/// capture holds a raft's kill: a risk, not a finding.
inline constexpr double kWagonCrateRingCm = 650.0;

/// Where crate slot `slot` of `slots` lands round a killed wagon standing at
/// `wagon` and facing `facing_deg`: on the ring of `kWagonCrateRingCm`, slot
/// 0 to the wagon's left (as a mule's bag 1), the others evenly round it --
/// so a wagon of two slots has the mule's two flanks, and one of three (a
/// Basic caravan's 3 x 1) lies 120 degrees apart, 11 m between any two. A
/// spot taken by a crate already on the ground moves out along its heading
/// (`crate_spot_along`), so no two crates of one wagon share a spot however
/// many slots it has. The crate faces the way the wagon does. SERVER CHOICE:
/// the direction of each slot is not captured (P8).
inline MuleCrateSpot wagon_crate_spot(const std::array<double, 3>& wagon, double facing_deg, size_t slot,
                                      size_t slots, const std::vector<std::array<double, 3>>& occupied) {
    const double yaw = wrapped_yaw_deg(facing_deg);
    const double of = static_cast<double>(slots ? slots : 1);
    return crate_spot_along(wagon, yaw - 90.0 + 360.0 * static_cast<double>(slot) / of, yaw, kWagonCrateRingCm,
                            occupied);
}

/// A crate's landing at `spot`. On the floor there (`ground_cm`, the one
/// `crate_floor_z` picks within `kMuleCrateSameFloorCm` of the mule's
/// feet), as high over it as a crate dropped from a back lands over its
/// dropper's ground: `kCrateBelowPawnCm` under a pawn's middle, which stands
/// `kCapsuleMiddleAboveGroundCm` over its ground. Without a floor, from the
/// mule's own z taken as a pawn's location, as `crate_landing` takes the
/// dropper's -- a mule is summoned at its owner's height. Either way it
/// rests `kCrateRestAboveSpawnCm` above its spawn, level.
inline CrateLanding mule_crate_landing(const MuleCrateSpot& spot, double mule_z, std::optional<double> ground_cm) {
    const double z = ground_cm ? *ground_cm + TerrainHeights::kCapsuleMiddleAboveGroundCm - kCrateBelowPawnCm
                               : mule_z - kCrateBelowPawnCm;
    CrateLanding landing;
    landing.yaw_deg = spot.yaw_deg;
    landing.spawn = {spot.x, spot.y, z};
    landing.rest = {spot.x, spot.y, z + kCrateRestAboveSpawnCm};
    return landing;
}

// ---- What the writes leave ---------------------------------------------------

using MuleBagsLaid = std::array<bool, items::MuleCargo::kBags>;

/// The bags as they are stored once the crates of `laid` lie on the ground:
/// those bags empty, the others as they were.
inline items::MuleCargo cargo_after_drop(const items::MuleCargo& before, const MuleBagsLaid& laid) {
    auto after = before;
    for (size_t bag = 0; bag < after.bags.size(); ++bag)
        if (laid[bag]) after.bags[bag].reset();
    return after;
}

/// Whether the bags are stored at all: only when a crate was laid down.
inline bool mule_drop_stores(const items::MuleCargo& before, const MuleBagsLaid& laid) {
    for (size_t bag = 0; bag < before.bags.size(); ++bag)
        if (laid[bag] && before.bags[bag]) return true;
    return false;
}

/// The bags whose crate gets a row of item.ground_crates in the commit that stores the bags without it (#646): the
/// crates laid down and taken out of their bag, and only when the crates have rows at all (`rows`: false when the
/// owner's bags are memory only, world::DroppedCrate::stored). A crate that stays in its bag keeps its bag row, and a
/// ground row as well would put the instance in two tables at COMMIT (migration 31, 23505), which refuses the whole
/// store: never a row for a bag that is not emptied.
inline MuleBagsLaid mule_ground_rows(const items::MuleCargo& before, const MuleBagsLaid& laid, bool rows) {
    MuleBagsLaid out{};
    for (size_t bag = 0; bag < before.bags.size(); ++bag)
        out[bag] = rows && laid[bag] && before.bags[bag].has_value();
    return out;
}

/// What the mule's rows, read once more after a store whose outcome is unknown (the commit threw, perhaps after
/// Postgres had committed), say about the crates laid on the ground. Only the laid bags are looked at, by instance id:
/// a crate that stayed in its bag round-trips through Postgres (a float durability may come back a bit different)
/// and says nothing about this store.
enum class EmptiedBagsRead {
    Stored,     // every laid bag is empty in the rows: the commit landed, the crates stay on the ground
    NotStored,  // every laid bag still holds the same crate: it did not land, they go back into the bags
    Unknown,    // the rows cannot be read, or say neither: they go back into the bags, and the ids are logged
};
inline EmptiedBagsRead emptied_bags_read(const std::optional<items::MuleCargo>& reread, const items::MuleCargo& before,
                                         const MuleBagsLaid& laid) {
    if (!reread) return EmptiedBagsRead::Unknown;
    bool all_empty = true, all_kept = true;
    for (size_t bag = 0; bag < before.bags.size(); ++bag) {
        if (!laid[bag] || !before.bags[bag]) continue;
        const auto& row = reread->bags[bag];
        all_empty = all_empty && !row;
        all_kept = all_kept && row && row->id == before.bags[bag]->id;
    }
    return all_empty ? EmptiedBagsRead::Stored : all_kept ? EmptiedBagsRead::NotStored : EmptiedBagsRead::Unknown;
}

/// Where each bag's crate ends up.
enum class MuleBagOutcome {
    Empty,       // there was none
    OnGround,    // laid down, and the bag stored empty
    StaysInBag,  // it could not be laid down: the bag keeps it
    PutBack,     // laid down, but the store refused the empty bag: taken off the ground again, the bag keeps it
};

/// Each bag's end, from the bags before, the crates laid on the ground and
/// whether the store took the bags without them. Never a crate in two
/// places once it is over, never in none: `OnGround` is the ground's alone,
/// `StaysInBag` and `PutBack` the bag's alone.
inline std::array<MuleBagOutcome, items::MuleCargo::kBags> mule_drop_outcome(const items::MuleCargo& before,
                                                                             const MuleBagsLaid& laid, bool stored) {
    std::array<MuleBagOutcome, items::MuleCargo::kBags> out{};
    for (size_t bag = 0; bag < before.bags.size(); ++bag)
        out[bag] = !before.bags[bag] ? MuleBagOutcome::Empty
                   : !laid[bag]      ? MuleBagOutcome::StaysInBag
                   : stored          ? MuleBagOutcome::OnGround
                                     : MuleBagOutcome::PutBack;
    return out;
}

/// The bags as they are in memory once it is over: those whose crate is on
/// the ground empty, the rest -- a crate put back, one never laid down --
/// as they were.
inline items::MuleCargo cargo_after_outcome(const items::MuleCargo& before,
                                            const std::array<MuleBagOutcome, items::MuleCargo::kBags>& outcome) {
    auto after = before;
    for (size_t bag = 0; bag < after.bags.size(); ++bag)
        if (outcome[bag] == MuleBagOutcome::OnGround) after.bags[bag].reset();
    return after;
}

}  // namespace aoc::world
