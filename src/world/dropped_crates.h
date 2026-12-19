#pragma once
// ============================================================================
//  world/dropped_crates.h
//
//  Crates on the ground (docs/trading.md 4.8, "M5 as built"): what a
//  player's General_DropCrate leaves at their feet, until someone picks it
//  up or it has lain `dropped_crate_seconds`. Pure: no I/O, no clock of its
//  own, no wire -- net/game_server/crate_drop.inl drives it, and
//  protocol/emit/cargo_actor_codec.h and net/emitters/cargo_actor_emitter.h
//  put each crate on the wire.
//
//  The server's rules, retail's where a capture shows them:
//  * A crate dropped keeps the item it was: its instance GUID, CrateGuid,
//    NodeGuidPurchasedFrom and quality (retail's drop and pick-up carry the
//    same instance: drop_commodity_crate_b pkt172, pickup pkt168).
//  * It lies where retail's lie: 70 cm ahead of the dropper at the
//    dropper's yaw, 70.4 cm below the pawn's location (CoA's drop, exact),
//    and it settles 30 cm above that, level (CrateMovement, pkt184).
//  * Anyone may pick it up, the dropper or another player -- retail's own
//    crates are taken by whoever reaches them (a killed caravan's cargo is
//    picked up by its killer, pickup_crate), the base for PvP loss later.
//    One pick-up at a time; a back with a crate on it is refused with
//    ICD_CargoActor's own FailMessage.
//  * It vanishes `dropped_crate_seconds` after it touched the ground
//    (config/trade.json, 43200 -- 12 hours -- by default): one clock for every
//    crate, whatever put it there -- a drop, a character that logged out with
//    it on the back, a crate mule that went with its owner's connection, a
//    death -- and nothing restarts it, the owner coming back or going again
//    least of all (the user's rule of 2026-11-01 on #646: "crates dont
//    disapear, they should exist in the world, like a 12 hour timer").
//    Others may pick it up meanwhile. Retail's lifetime is not captured
//    (AAoCCargoActor has a TimeToExpire, never replicated).
//  * It lives in memory, and in a row of item.ground_crates beside it (`stored`,
//    net/game_server/crate_drop.inl, features/commodity_crates/net/crate_ground.h):
//    a relog does not lose it, the crate is the world's, not the character's.
//  * A crate mule that despawns lays the crates in its saddle bags on the
//    ground beside where it stood, on the floor nearest its feet within 3 m
//    (a dock or a bridge before the landscape under it), as these same crates
//    (world/mule_cargo_drop.h; `mule_despawn_drops_crates`, on by default).
//    When the mule died (`GameServer::mount_dies`), its crates wait out the
//    mule's 10-minute self-revive cooldown (`kMountReviveCooldownSeconds`)
//    plus `dropped_crate_seconds` (`dropped_crate_lifetime_seconds`), so they
//    do not despawn before the mule can be resummoned.
//  * A player who dies with a crate on their back has it laid on the ground
//    where they died, on that same floor, as this same crate
//    (world/death_crate_drop.h; `death_drops_crate`, on by default).
// ============================================================================
#include "items/inventory.h"
#include "protocol/emit/intrepid_netguid.h"
#include "world/mount_vitals.h"

#include <nlohmann/json.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::world {

/// General_DropCrate (design/ability-definitions.json): every character has
/// it (AbilityLoadout's General actives), and its activation requirement is
/// `HasValidEquipment(GetInstigator(), EEquipSlot::CargoHold)`.
inline constexpr uint64_t kDropCrateAbility = 0x5429e8494c3b0154ULL;

/// config/trade.json's rules for crates on the ground. Keys the file does
/// not name keep these defaults; TradeSettings reads the same file and
/// passes over these keys.
struct CrateDropSettings {
    /// How long a crate lies before it vanishes, from the moment it touched
    /// the ground: 12 hours, for every crate. The user's rule of 2026-11-01
    /// (#646). Retail's is not captured.
    double dropped_crate_seconds = 12 * 3600.0;
    /// From the trigger to the crate leaving the back: retail's 236 Remove
    /// came 649 ms (drop_crate) and 689 ms (drop_commodity_crate_b) after
    /// ServerTriggerAbility, the drop montage's notify (0.6648 s).
    double drop_delay_seconds = 0.65;
    /// The pick-up's channel, from the 78 to the crate on the back: retail's
    /// took 1.08 s (pickup_crate) and 0.98 s. 0 picks it up at once.
    double pickup_seconds = 1.0;
    /// How far from the crate a 78 is taken: ICD_CargoActor's reach is not
    /// exported; the other ICDs' 400 cm and 100 of tolerance.
    double pickup_reach_cm = 500;
    /// Whether a crate mule that despawns -- dismissed, replaced by another
    /// summon, failed to spawn, its owner dead or gone -- lays the crates in
    /// its saddle bags on the ground where it stood (the user's rule of
    /// 2026-10-03; world/mule_cargo_drop.h). Off, the old rule: the bags
    /// keep them, and the next summon brings them back. Retail's rule is not
    /// captured.
    bool mule_drops_crates = true;
    /// Whether a player who dies with a crate on their back has it laid on
    /// the ground where they died (the user's rule of 2026-10-04;
    /// world/death_crate_drop.h). Off, it stays on the back through the
    /// death and the revive. Retail's rule is not captured.
    bool death_drops_crate = true;
    /// Whether an account on probation (docs/accounts.md "Probation") may
    /// pick up a crate another account laid down on purpose -- a drop, a
    /// logout, a despawning mule's bags -- when that account is not on
    /// probation itself (Round 18 #9, "New players cannot pick up dropped
    /// commodity crates"). A crate somebody lost (`crate_is_loot`: a
    /// carrier's death, a destroyed wagon) stays refused to them, and a crate
    /// an account on probation laid down stays refused to every other
    /// account, so two accounts on probation cannot hand each other one.
    /// INFERRED: retail has no probation and lets anybody pick a crate up;
    /// this keeps the trial's point (a new account hands no value on and
    /// loots no crate) without stopping a crate handed to a new player. It
    /// loosens the owner's rule of 2026-10-28 (an established account can
    /// hand a crate's value to a new one). The owner said yes on 2026-11-07,
    /// so the shipped config/trade.json turns it on. It stays OFF here, so a
    /// file without the key fails closed to that rule: no crate of another
    /// account.
    bool probation_takes_dropped_crates = false;

    static CrateDropSettings from_json(const nlohmann::json& document) {
        CrateDropSettings settings;
        if (!document.is_object()) throw std::runtime_error("trade settings are a JSON object");
        const auto flag = [&](const char* key, bool& into) {
            const auto it = document.find(key);
            if (it == document.end()) return;
            if (!it->is_boolean()) throw std::runtime_error(std::string(key) + " is true or false");
            into = it->get<bool>();
        };
        flag("mule_despawn_drops_crates", settings.mule_drops_crates);
        flag("death_drops_crate", settings.death_drops_crate);
        flag("probation_takes_dropped_crates", settings.probation_takes_dropped_crates);
        const auto number = [&](const char* key, double& into, double low, double high) {
            const auto it = document.find(key);
            if (it == document.end()) return;
            if (!it->is_number() || !(it->get<double>() >= low) || it->get<double>() > high)
                throw std::runtime_error(std::string(key) + " is " + std::to_string(low) + " to " + std::to_string(high));
            into = it->get<double>();
        };
        number("dropped_crate_seconds", settings.dropped_crate_seconds, 1, 30 * 24 * 3600.0);
        number("drop_crate_delay_seconds", settings.drop_delay_seconds, 0, 10);
        number("crate_pickup_seconds", settings.pickup_seconds, 0, 30);
        number("crate_pickup_reach_cm", settings.pickup_reach_cm, 100, 5000);
        return settings;
    }
    static CrateDropSettings load(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) return {};
        return from_json(nlohmann::json::parse(input));
    }
};

/// Where a dropped crate spawns and where it comes to rest.
struct CrateLanding {
    std::array<double, 3> spawn{};  // SerializeNewActor's location
    double yaw_deg = 0;
    std::array<double, 3> rest{};   // CrateMovement's FCrateState.Location
};

/// Retail's drop geometry (`crate_landing`): a crate spawns 70 cm ahead of
/// the dropper's pawn, 70.4 cm below its location, and rests 30.2 cm above
/// its spawn.
inline constexpr double kCrateAheadCm = 70.0, kCrateBelowPawnCm = 70.4, kCrateRestAboveSpawnCm = 30.2;

/// A yaw in degrees, wrapped into [0, 360).
inline double wrapped_yaw_deg(double yaw_deg) { return std::fmod(std::fmod(yaw_deg, 360.0) + 360.0, 360.0); }

/// Retail's drop geometry, from the dropper's pawn location and yaw
/// (drop_commodity_crate_b: pawn (-1268191.7, -464194.7, 5640.2) yaw
/// 41.078 -> spawn (-1268138.9, -464148.7, 5569.8), rest z 5600 -- 70.0 cm
/// ahead at the yaw, 70.4 below; drop_crate on a slope: 70.1 cm ahead, 67.9
/// below). This server has no terrain, so the crate rests level.
inline CrateLanding crate_landing(const std::array<double, 3>& pawn, double yaw_deg) {
    constexpr double kPi = 3.14159265358979323846;
    const double yaw = wrapped_yaw_deg(yaw_deg);
    CrateLanding landing;
    landing.yaw_deg = yaw;
    landing.spawn = {pawn[0] + kCrateAheadCm * std::cos(yaw * kPi / 180.0),
                     pawn[1] + kCrateAheadCm * std::sin(yaw * kPi / 180.0), pawn[2] - kCrateBelowPawnCm};
    landing.rest = {landing.spawn[0], landing.spawn[1], landing.spawn[2] + kCrateRestAboveSpawnCm};
    return landing;
}

/// One crate on the ground.
struct DroppedCrate {
    uint64_t serial = 0;            // this server's own, never reused
    items::ItemInstance item;       // what it was on the back, unchanged
    std::string dropped_by_id, dropped_by_name;
    /// The dropper's account (32 hex digits) as the server knew it when the crate came down; "" when unknown (a bot, a replay stream). Probation looks at it
    /// (`crate_probation_blocks`).
    std::string dropped_by_account;
    /// Where it came from when not off the dropper's back: "saddle bag 1 of
    /// Alpine Baghorn Crate Mule" for a despawning mule's (the dropper is the
    /// mule's owner). Empty for a crate off a back.
    std::string came_from;
    /// Laid down by its carrier's death rather than by a drop
    /// (world/death_crate_drop.h): still off the dropper's back, so their
    /// pawn is its Instigator as for any drop; `!dropcrate list` says so.
    bool died = false;
    /// Laid down because its crate mule died (`GameServer::mount_dies`):
    /// waits out the mule's self-revive cooldown (`kMountReviveCooldownSeconds`)
    /// on top of `dropped_crate_seconds`, so the crate is still on the ground
    /// when the mule can be resummoned and loaded again. A row keeps it with the expiry that is its own (CrateGround::to_row, row_seconds), so a crate that comes back from its row is the
    /// crate that lay there.
    bool mule_died = false;
    /// Laid down because the wagon it rode on was destroyed
    /// (GameServer::drop_wagon_cargo, docs/caravans-kill.md); `came_from`
    /// names the slot. Loot, as a death's crate is (`crate_is_loot`).
    bool wagon_wrecked = false;
    /// Laid down from the saddle bags of a crate mule that was killed, or
    /// that was put away while its owner lay dead -- a death puts away any
    /// mount that is out, ridden or not (GameServer::drop_despawning_mule_cargo,
    /// `mule_crates_lost`); `came_from` names the bag. Loot, as a death's
    /// crate is (`crate_is_loot`). Wider than `mule_died`, which is the
    /// killed mule alone and sets how long the crate lies, not who may take it. A row keeps it (CrateGround::to_row), so a restart does not turn a lost crate into one laid down on purpose.
    bool mule_lost = false;
    CrateLanding landing;
    std::chrono::steady_clock::time_point expires_at{};   // when it touched the ground + dropped_crate_seconds
    protocol::emit::FIntrepidNetworkGUID actor;  // its NetGUID block's base
    std::string guid_key;                         // the block's key, given back when it goes
    /// Whether the crate has a row in item.ground_crates (#646, CrateGround): written in the transaction that took it off its carrier's back (or out of a despawning mule's saddle bag),
    /// taken in the one that puts it on a back, deleted when its time runs out. False for a crate whose dropper's bags are memory only (`ICrateGroundSink::bags_are_memory_only`), which a restart
    /// loses as it loses those bags.
    bool stored = false;
    /// The drop its row is (GroundCrateRow::dropped_at, the database's microseconds since the epoch): set when the row is written in the commit that lays the crate, or read from the row at the
    /// restore; 0 for a crate with no row. The expiry deletes the row of THIS drop only, so a stale crate whose id was laid again since does not take the later row with it.
    int64_t row_dropped_at = 0;
    /// The IC's updates so far, which its status word counts
    /// (CargoActorCodec::status_word).
    uint32_t ic_updates = 0;
    /// The connection channelling on it -- picking it up or breaking it open -- while that channel runs.
    std::optional<std::string> picker;
    /// Broken open with a crowbar (bCracked, docs/trading.md "Breaking a crate open with a crowbar"): no longer the
    /// item it was and no longer picked up; what it held is `loot`, LootStorage slot by slot, until it is taken.
    bool cracked = false;
    std::string cracked_by_id, cracked_by_name;  // the breaker's character: the loot is theirs (INFERRED, our rule)
    std::map<uint32_t, items::ItemInstance> loot;  // by LootStorage slot
    /// Its loot taken: it goes from the world at `expires_at`, 1 s on (retail's close came 1.0 s after the take,
    /// Lance pkt958 -> pkt1026, CoA pkt1068 -> pkt1152).
    bool emptied = false;
    /// Cached open-water classification and seabed floor (#1972/#1977/#1982), resolved lazily once per crate
    /// because a ground crate never moves after being placed.
    bool water_checked = false;
    bool in_water = false;
    std::optional<double> seabed_z;
};

/// How long an emptied cracked crate stays before its channel closes (DroppedCrate::emptied).
inline constexpr std::chrono::milliseconds kEmptiedCrateLingers{1000};

/// How long a dropped crate lies on the ground before it vanishes:
/// - `mule_died`: `kMountReviveCooldownSeconds + settings.dropped_crate_seconds`, so a crate spilled by a killed crate
///   mule outlives the mule's 10-minute self-revive lock (`MountVitals::die`) by the full `dropped_crate_seconds`
///   pickup window once the mule can be resummoned.
/// - Any other drop (off a back, a player's death, a dismissed or replaced living mule, a killed wagon):
///   `settings.dropped_crate_seconds`.
inline double dropped_crate_lifetime_seconds(const CrateDropSettings& settings, bool mule_died = false) {
    if (mule_died) return kMountReviveCooldownSeconds + settings.dropped_crate_seconds;
    return settings.dropped_crate_seconds;
}

/// Why a pick-up is refused.
enum class CratePickupRefusal { None, Gone, BackFull, Busy, TooFar, Dead, Probation, Cracked, NoCrowbar };

/// The callout a refusal shows: ICD_CargoActor's own FailMessage for a
/// full back, this server's words for the rest (no capture shows them).
inline std::string_view crate_pickup_callout(CratePickupRefusal why) {
    switch (why) {
    case CratePickupRefusal::None: return "";
    case CratePickupRefusal::Gone: return "The crate is gone.";
    case CratePickupRefusal::BackFull: return "Cannot pickup crate.  Only one crate may be carried.";
    case CratePickupRefusal::Busy: return "Someone else is picking up this crate.";
    case CratePickupRefusal::TooFar: return "You are too far from the crate.";
    case CratePickupRefusal::Dead: return "You cannot pick up a crate now.";
    case CratePickupRefusal::Probation: return "That crate cannot be picked up right now.";
    case CratePickupRefusal::Cracked: return "This crate has been broken open.";
    // ICD_CargoActor input 1's own FailMessage (CargoActorCodec::interactable_state, CoA pkt177).
    case CratePickupRefusal::NoCrowbar: return "A crowbar is required to break open a crate.";
    }
    return "";
}

/// A crate somebody lost rather than laid down: its carrier died with it on their back, its wagon was destroyed, or its mule was killed or was
/// put away while its owner lay dead (a death puts away any mount that is out, ridden or not). What a fight leaves on the ground.
inline bool crate_is_loot(const DroppedCrate& crate) {
    return crate.died || crate.wagon_wrecked || crate.mule_lost;
}

/// Whether a crate not yet shown to a viewer is opened for it now: in range, not cracked (no capture shows a cracked crate's open), and never while the viewer's world loads
/// (`PlayerTeleport::world_may_be_loading`: a login's hold, a teleport's). The client drops a crate onto the ground itself (UCrateMovementComponent) and does not take the server's
/// settled FCrateState for where it lies. Client round of 2026-11-23: a crate laid at logout was opened 0.08 s after its dropper's first move of the login, 11.6 s before the hold
/// let the pawn fall; read from the client's memory in the ten minutes after, the actor had its mesh, was not hidden, held CrateState (z 18308, bSettled) as sent, and its root stood
/// at z -1 379 739, then -1 511 552, then -1 764 495: falling (docs/trading.md, "A crate waits for the viewer's ground").
inline bool crate_opens_for(const DroppedCrate& crate, double distance_cm, double radius_cm, bool viewer_world_loading) {
    return !viewer_world_loading && distance_cm <= radius_cm && !crate.cracked;
}

/// Probation (docs/accounts.md "Probation"): whether a crate dropped by ANOTHER account may not change hands. `own` is the crate of the picker's own character or account: always
/// fine. A crate whose dropper's account is on probation never changes hands (a mule passing crates out of a new account). A picker on probation may take a crate laid down on
/// purpose (`loot` false) when `picker_takes_dropped` (config/trade.json `probation_takes_dropped_crates`, Round 18 #9), never one somebody lost (`crate_is_loot`); with
/// `picker_takes_dropped` off, none at all (the rule of 2026-10-28). The defaults are that old rule.
inline bool crate_probation_blocks(bool own, bool picker_restricted, bool dropper_restricted, bool loot = true, bool picker_takes_dropped = false) {
    if (own) return false;
    if (dropper_restricted) return true;
    return picker_restricted && (loot || !picker_takes_dropped);
}

/// Whether `picker` may start picking `crate` up. `probation_blocked` is crate_probation_blocks for this picker and this crate.
inline CratePickupRefusal decide_crate_pickup(const DroppedCrate* crate, const std::string& picker, bool dead,
                                              bool back_full, std::optional<double> distance_cm, double reach_cm, bool probation_blocked = false) {
    if (!crate) return CratePickupRefusal::Gone;
    if (crate->cracked) return CratePickupRefusal::Cracked;
    if (dead) return CratePickupRefusal::Dead;
    if (probation_blocked) return CratePickupRefusal::Probation;
    if (crate->picker && *crate->picker != picker) return CratePickupRefusal::Busy;
    if (back_full) return CratePickupRefusal::BackFull;
    if (!distance_cm || *distance_cm > reach_cm) return CratePickupRefusal::TooFar;
    return CratePickupRefusal::None;
}

/// Whether `breaker` may start breaking `crate` open (ICD_CargoActor input 1, CaravanLootPileInteraction): the pick-up's
/// rules with a crowbar in the place of a free back -- its ActivePredicate is `HasValidEquipment(GetPlayerGuid(),
/// EEquipSlot::Crowbar)` (CacheDB t223) -- so a crate cracked already, a dead breaker, probation, another's channel and the
/// reach refuse it as they refuse a pick-up.
inline CratePickupRefusal decide_crate_break_open(const DroppedCrate* crate, const std::string& breaker, bool dead,
                                                  bool crowbar_worn, std::optional<double> distance_cm, double reach_cm,
                                                  bool probation_blocked = false) {
    if (crate && !crate->cracked && !crowbar_worn) return CratePickupRefusal::NoCrowbar;
    return decide_crate_pickup(crate, breaker, dead, false, distance_cm, reach_cm, probation_blocked);
}

/// The floor a crate lands on, among the floors within `reach_cm` of the
/// carrier's feet. The nearest wins, and a tie goes to the higher floor, so
/// a dock or a bridge the carrier stands on beats the landscape under it
/// and the crate is not left under the dock. A corpse in the air still
/// lands on the floor within reach. Nothing when no floor is within reach:
/// the caller then uses the living-drop height, which keeps the crate at
/// the carrier rather than burying it in a floor that is not there.
///
/// Water has no surface of its own in the heights or the collision
/// (FindWaterPlane is not a height here). A drop whose only floor within
/// reach is a seabed still uses that floor; one over deeper water, with no
/// floor within reach, stays at the living-drop height.
///
/// `structures` are the other floors there -- docks, bridges, a walkway
/// under a dock -- with any the landscape is drawn over left out.
inline std::optional<double> crate_floor_z(double feet_z, double reach_cm, std::optional<double> landscape,
                                           const std::vector<double>& structures) {
    std::optional<double> best;
    double best_gap = 0;
    const auto consider = [&](std::optional<double> floor) {
        if (!floor) return;
        const double gap = std::abs(*floor - feet_z);
        if (gap > reach_cm) return;
        if (!best || gap < best_gap || (gap == best_gap && *floor > *best)) {
            best = floor;
            best_gap = gap;
        }
    };
    consider(landscape);
    for (const double structure : structures) consider(structure);
    return best;
}

/// Whether `picker` may take `crate` off the ground now that their channel
/// is done. Only the player whose channel holds it finishes; anyone else,
/// and a crate already gone or whose lock was dropped, takes nothing. The
/// crate stays until the caller removes it, so a second finisher still sees
/// it held and cannot take a copy.
inline bool crate_pickup_finishes(const DroppedCrate* crate, const std::string& picker) {
    return crate && crate->picker && *crate->picker == picker;
}

/// The IC status ticks a pick-up's channel sends: one every 67 ms after the
/// start (retail's fifteen over 1.0 s), none past the channel's end.
inline constexpr std::chrono::milliseconds kPickupTick{67};
inline uint32_t pickup_ticks_due(std::chrono::steady_clock::duration elapsed,
                                 std::chrono::steady_clock::duration channel) {
    if (elapsed >= channel) elapsed = channel;
    if (elapsed <= std::chrono::steady_clock::duration::zero()) return 0;
    return static_cast<uint32_t>(elapsed / kPickupTick);
}

/// Every crate on the ground, by serial.
class DroppedCrates {
public:
    DroppedCrate& add(DroppedCrate crate) {
        crate.serial = ++last_serial_;
        return crates_[crate.serial] = std::move(crate);
    }
    void remove(uint64_t serial) { crates_.erase(serial); }
    DroppedCrate* find(uint64_t serial) {
        const auto it = crates_.find(serial);
        return it == crates_.end() ? nullptr : &it->second;
    }
    /// The crate whose InteractableComponent (actor + 8) a 78 names.
    DroppedCrate* by_interactable(const protocol::emit::FIntrepidNetworkGUID& ic, uint64_t offset) {
        for (auto& [serial, crate] : crates_)
            if (crate.actor.ObjectId + offset == ic.ObjectId && crate.actor.ServerId == ic.ServerId &&
                crate.actor.Randomizer == ic.Randomizer)
                return &crate;
        return nullptr;
    }
    /// The crates whose time is up at `now`.
    std::vector<uint64_t> expired(std::chrono::steady_clock::time_point now) const {
        std::vector<uint64_t> out;
        for (const auto& [serial, crate] : crates_)
            if (now >= crate.expires_at && !crate.picker) out.push_back(serial);
        return out;
    }
    const std::map<uint64_t, DroppedCrate>& all() const { return crates_; }
    std::map<uint64_t, DroppedCrate>& all() { return crates_; }
    bool empty() const { return crates_.empty(); }
    size_t size() const { return crates_.size(); }

private:
    std::map<uint64_t, DroppedCrate> crates_;
    uint64_t last_serial_ = 0;
};

}  // namespace aoc::world
