#pragma once
// ============================================================================
//  features/caravans/wire/caravan_death_codec.h
//
//  A loaded wagon that is hit until it dies, as the attacker's client is told of it (docs/caravans-kill.md; the fixtures are design generator*.json, cut by extract_blocks.py from
//  L = Lance Bulk Pcap Feb 5 "Killed Other Players Caravan" and A = pcap_zip_all "aoc action kill loaded caravan"). WIRE WRITERS ONLY: nothing here decides when a wagon is hit, dies or fails; the service that
//  does (CaravanService) calls these in the order below. test_caravan_death_codec writes every block again and holds it bit for bit against L, then against A.
//
//  THE WAGON'S ONE STATS KEY CHAIN. The wagon's StatRepInt32EveryoneProxy array (field 6 of its StatsComponent, +14) is opened at key 24 (CaravanOpenCodec::kStatsArrayKey) and every delta that follows builds on
//  the key the connection holds: key = base + the number of items the delta changes, base = the key before. A hit changes Health (21), the first hit of a fight also Caravan_MoveSpeed (19), the speed boost
//  (CaravanBoostCodec) its two speeds, a death Health again. They are ONE chain (L: 1260 -> 1262 -> 1263 -> 1264 -> 1265, A: 1906 -> 1907 -> ... -> 1911 -> 1912), so the caller keeps one counter per wagon and every
//  delta is CaravanBoostCodec::public_change on the items built here (`health_item`, `move_speed_item`) with the key and the base the caller holds. Which items one view is owed is the service's (CaravanService::reconcile_boost).
//
//  WHAT A CONNECTED VIEWER IS SENT, in order (each key is a parameter; the sources are the fixtures named):
//
//   a hit      public_change(actor, {health_item(Health after the hit)}, key, base)              kill_hits_a `health_first` .. `health_crit`, kill_hits_lance `health_second`, `health_third`
//              (the first hit of a fight:  combat_state(actor, true) and  public_change(actor, {health_item(Health), move_speed_item(100.2)}, key, base)    kill_hits_lance `combat_info_in_combat`, `health_first`)
//   the death  death_tick(...)  ONE bunch on the wagon's channel, six blocks in this order (kill_death_lance_pkt321 / kill_death_a_pkt432):
//                CaravanRideCodec::handed_back_in_place()    the wagon's actor released where it stands: AuthServerIDReplicated 0, RemoteRole, Owner / PlayerState / Controller null (A's 468 bits; L's was 457, without
//                                         RemoteRole, and is not written)
//                rider_cleared            InteractInfo.RiderPtr null
//                CaravanOpenCodec::combat_info(actor, true)        bIsDead
//                stats                    Health 0 on the chain; A adds the road effect's removal (field 11)
//                interactable             the four inputs Busy, the ride's StateGuids the owner; A's block holds the two FastMaps behind them too, which are not written (docs/caravans-kill.md section 8)
//                quest_attacked           the wagon's QC field 4: its item again, the Attack objective's Count 0 -> 1
//              then ~30 ms later  second_actor_block()                       A: AuthServerIDReplicated alone (49 bits); L sent RemoteRole in a block of its own 31 ms after the tick (60 bits), which is not written
//   the failure tick, 0.43 s (A) to 0.96 s (L) later, the crate's open being CargoActorCodec's:
//              quest_deleted            the wagon's QC field 2 and field 4 deleted (identical in L and A)
//              fade_start(actor, clock) UCaravanVehicleComponent's FadeStart = the world clock of that packet + 597.0 s
//              the Failed toast         controller field 115, CalloutCodec::added with the "Caravan!" / NCS / Event_Toast_Failed callout: CaravanEvent::finish(Failed) sends it (sink_.event_toast); not written here, but
//                                       held against both captures by test_caravan_death_codec
//   5.04 s after the death tick (A pkt870, the last wagon blocks of either capture):
//              combat_state(actor, false) and public_change(actor, {move_speed_item(210.847)}, key, base)    kill_restore_a_pkt870
//
//  WHAT A LATE VIEWER IS SENT. No capture holds it (docs/caravans-kill.md section 6); every part below is INFERRED from the connected viewer's blocks:
//     CaravanOpenCodec::build_payload with CaravanOpenParams{ stats.health = the wagon's Health (0 when dead), attack_count = kAttackCountAtDeath when dead, dead = true when it is dead,
//     road_effect_record = 0 once the effect was removed, loaded = whether the event still runs, the quest for as long as it does };
//     the stats array of EVERY open opens at CaravanOpenCodec::kStatsArrayKey (24), the connection's own chain starting there whatever the wagon's other views hold (INFERRED: no capture of a late viewer), so that a
//     wagon that is in combat is brought to the halved speed by the delta that follows the open (combat_state(true) and move_speed(100.2), key 25 against 24), as any view that lags;
//     for a dead wagon then `interactable(actor, owner)` (the open writes the inputs as an idle owner's wagon has them) and, once the failure tick has passed,
//     CaravanTurnInCodec::fade_start(actor, the FadeStart the failure tick stored: clock + 597.0). A viewer who comes after the death tick is sent no death tick and no second actor block.
//
//  WHAT STAYS INFERRED. The QC of an open between the death tick and the failure tick (the Attack Count there is 1 for the connected viewer; the open of a dead wagon carries 1 as well: `CaravanOpenParams::attack_count`); the dead wagon's input states for a late viewer; which
//  of L's and A's actor blocks the retail server of the day sent (the two captures differ in where RemoteRole goes; this server writes A's); the order of the stats items of the first hit when it is not L's (Health, then Caravan_MoveSpeed).
// ============================================================================
#include "features/caravans/wire/caravan_event_codec.h"
#include "features/caravans/wire/caravan_open_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/wire/stat_int32_delta.h"

#include <cstdint>
#include <optional>

namespace aoc::protocol::emit {

/// The removal of the wagon's road effect from the StatsComponent's CurrentEffects (field 11): A's death tick, key 3 against base 1, one deleted item, ReplicationID 1 (the open's `Road_T4_Speed_Caravan`:
/// CaravanOpenCodec::kRoadEffectReplicationId, which `stats` writes; the item removed is always that one).
struct CaravanEffectRemoval {
    uint32_t array_key = 0;
    uint32_t base_key = 0;
};

/// What `CaravanDeathCodec::death_tick` is written from.
struct CaravanDeath {
    FIntrepidNetworkGUID actor;
    CaravanGuid owner_guid{};                       // the ride input's StateGuids: the wagon's owner
    uint32_t stats_array_key = 0, stats_base_key = 0;   // Health 0 on the chain: the key after the lethal hit and the one before
    std::optional<CaravanEffectRemoval> road_effect;    // A's; L's wagon had none
    CaravanQuest quest;                                  // the event's: only `instance` is written (the quest's 18 variables are keyed by it)
    EventRowKeys quest_keys;                             // the wagon's QC field 4: key 3 against base 2, ReplicationID 1 in both captures
    /// The viewer holds the wagon's event quest (both captures did). False -- a wagon whose event is over, or that never had one, so that the viewer's QC has no row to change -- leaves the `quest_attacked` block out.
    /// A server choice with no capture (docs/caravans-kill.md section 7); the default is the captures'.
    bool quest_held = true;
};

class CaravanDeathCodec {
public:
    /// UCaravanVehicleComponent's FadeStart minus the world clock of its own packet: exactly 597.0 s in L (pkt391: 413468.8488581963 - 412871.8488581963) and A (pkt465: 311478.93416377157 - 310881.93416377157),
    /// docs/caravans-kill.md P6. Not the turn-in's 5 s (CaravanTurnInCodec::kFadeStartDelaySeconds). 597 = WreckageDuration 600 s less FadeDuration 3 s (docs/caravans-rules.md:65-67) is the reading that fits: INFERRED.
    static constexpr double kFadeStartAfterClockSeconds = 597.0;
    /// Caravan_MoveSpeed while the wagon is in combat: stat-definitions' combatMult is SelectFloat(IsInCombat, 0.5, 1.0) (design/stat-definitions.json, Caravan_MoveSpeed); L pkt176 sends 100.2 = the open's 200.4 x 0.5
    /// in the delta of the first hit, with Health.
    static constexpr float kInCombatSpeedFactor = 0.5f;
    /// The Attack objective's Count the death tick sets (docs/caravans-kill.md section 4.2: variable 16 of 18, 0 to 1).
    static constexpr int32_t kAttackCountAtDeath = 1;

    // ---- the stats items of the wagon's one key chain ---------------------------------------------------------------

    /// Health as an item of field 6: ReplicationID 21 (CaravanOpenCodec::kHealthStat), the plain float of HP the open carries (no scale: a Basic wagon opens at Health = MaxHealth = 220681.0 and the damage's
    /// EffectiveValue is in the same unit). A lethal hit's Health is 0, never below: a value below zero is written as 0 (L pkt321, A pkt433). Throws std::invalid_argument for a value that is not finite.
    /// A hit's delta is this item alone (CaravanBoostCodec::public_change, 278 payload bits); the first hit of a fight has Caravan_MoveSpeed behind it (L pkt176: key 1262 against 1260, 406 payload bits).
    static aoc::wire::StatArrayItem health_item(float health);
    /// Caravan_MoveSpeed as an item of field 6 (CaravanOpenCodec::kMoveSpeedStat). Throws std::invalid_argument for a value that is not finite. Alone it is the restore 5.04 s after the death (A pkt870: 210.847, key 1912 against 1911).
    static aoc::wire::StatArrayItem move_speed_item(float move_speed);
    /// `move_speed` while the wagon is in combat: halved (kInCombatSpeedFactor); the speed itself when it is not.
    static float move_speed_in_combat(float move_speed, bool in_combat);


    // ---- the combat state ------------------------------------------------------------------------------------------

    /// The CombatInfo's bInCombat (h16) at actor + 10: true with the first hit (L pkt176, 157 bits with its header), false 5.04 s after the death (A pkt870).
    static BunchWriter combat_state(const FIntrepidNetworkGUID& actor, bool in_combat);

    // ---- the death tick, block by block -------------------------------------------------------------------------------

    /// The second actor block, 30.0 ms after the tick: AuthServerIDReplicated 0 alone, 49 payload bits (A pkt435, kill_death_a_pkt432 `wagon_actor_second`). L's carried RemoteRole in a block of its own 31.0 ms after
    /// a tick without it (60 bits, `wagon_remote_role`); this server writes A's tick, whose first block has RemoteRole, so it sends no such block (docs/caravans-kill.md section 4.2, row 1).
    static BunchWriter second_actor_block();
    /// InteractInfo.RiderPtr null (CaravanRideCodec::rider_ptr): nobody sits on a dead wagon.
    static BunchWriter rider_cleared(const FIntrepidNetworkGUID& actor);
    /// Health 0 on the chain. With `road_effect` the removal of field 11 follows in the same block (A: 459 payload bits; without, L's 278).
    static BunchWriter stats(const FIntrepidNetworkGUID& actor, uint32_t array_key, uint32_t base_key, const std::optional<CaravanEffectRemoval>& road_effect);
    /// The IC's CurrentInputStates with every input Busy, the cached state of the cargo and of the ride Busy and the ride's StateGuids the owner alone (handles 1, 3, 5, 10, 11, 13: 293 payload bits, identical in L and
    /// A). A's block carries the two FastMaps behind them (2383 payload bits); this server does not write those (docs/caravans-kill.md section 8, "the IC FastMaps", has their layout).
    static BunchWriter interactable(const FIntrepidNetworkGUID& actor, const CaravanGuid& owner);
    /// The wagon's own QuestConsumerComponent (+20), field 4 only: the row `keys.replication_id` again with the Attack objective's Count at kAttackCountAtDeath (2069 payload bits).
    static BunchWriter quest_attacked(const FIntrepidNetworkGUID& actor, const CaravanQuest& quest, const EventRowKeys& keys);

    /// The six blocks of the death tick in one bunch's order (the header's list): the bits of kill_death_lance_pkt321's `wagon_actor` .. `wagon_quest_consumer`, or of kill_death_a_pkt432's.
    static BunchWriter death_tick(const CaravanDeath& death);

    // ---- the failure tick --------------------------------------------------------------------------------------------

    /// The wagon's QuestConsumerComponent with its row deleted from field 2 (the instance) and field 4 (its variables), in that order: two deltas of one deleted item and no changed one (362 payload bits, identical in
    /// L and A: keys 3 against 1 and 6 against 3, ReplicationID 1). CaravanEventCodec's row_cache_removed and row_variables_removed are the fields.
    static BunchWriter quest_deleted(const FIntrepidNetworkGUID& actor, const EventRowKeys& cache, const EventRowKeys& variables);
    /// UCaravanVehicleComponent's FadeStart (CaravanTurnInCodec::fade_start) = `clock_seconds` + kFadeStartAfterClockSeconds, where `clock_seconds` is the world clock of the packet it travels in (WorldClockCodec).
    static BunchWriter fade_start(const FIntrepidNetworkGUID& actor, double clock_seconds);
};

}  // namespace aoc::protocol::emit
