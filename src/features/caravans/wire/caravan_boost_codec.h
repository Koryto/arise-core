#pragma once
// ============================================================================
//  features/caravans/wire/caravan_boost_codec.h
//
//  The wagon's speed boost, as the client is told of it (docs/caravans.md, "M7.7d as built"). What the ability does -- for 15 s, +1.5 on the
//  move speed's modifier and +500 on the acceleration's base -- is BasicCaravan's (features/caravans/data/basic_caravan.h); this file writes
//  the two things the client is sent that are not the cooldown (CooldownCodec's, with the numbers below):
//
//    public_change   the StatRepInt32EveryoneProxy array (field 6 of the wagon's StatsComponent), which every connection that has the wagon open
//                    holds from the open (CaravanOpenCodec: key 24, eleven items): the two speeds the wagon's movement reads, Caravan_MoveSpeed and
//                    Caravan_MoveSpeedWater, as a delta that builds on the key the connection holds;
//    owner_change    the StatRepInt32Owner array (field 3), which only the DRIVER holds, from the ride (CaravanRideCodec::owner_stats: key 154):
//                    the three items the boost changes, as a delta on that key.
//
//  Both are the framing of the blocks they change -- the stat component's custom-delta field, flag bit set, the legacy FastArray delta with
//  complete items -- and test_caravan_boost_codec holds them bit for bit against retail's own: written whole (base 0, every item) they are the
//  open's field 6 (caravan_open_pkt733 .. pkt117) and the ride's owner sheet (ride_wagon_lance_pkt429, 122 items). What no capture holds is a
//  CHANGE of a wagon's stats while it is out: that a delta chained onto the key the client holds is taken, as the mount's sprint is (GameServer::
//  set_mount_speed, whose delta has the flag bit clear, as the player-side components' have), and that the flag bit of a wagon's runtime delta
//  is the 1 of every other stat block of a wagon, are inferences of this file, and a live round is what tells them.
// ============================================================================
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/wire/stat_int32_delta.h"

#include <cstdint>
#include <vector>

namespace aoc::protocol::emit {

class CaravanBoostCodec {
public:
    /// `Caravan_SpeedBoost`'s cooldown: design/ability-definitions.json:5797 (`"cooldown": "1"`, its one cost 50 Mana at :5799-:5806) -- one second, against the five of the two
    /// conversions (CaravanConversionCodec::kCooldownSeconds).
    static constexpr float kCooldownSeconds = 1.0f;
    /// The ReplicationID of the boost's FIRST entry in the wagon's `Cooldowns` array; every boost after it takes the next one (`Wagon::boost_cooldowns`),
    /// and each is taken out when its second is up (CaravanService::take_out_boost_cooldown). Retail numbers a new entry for every use of an
    /// ability and removes it at the cooldown's end (the Dash's items 7, 8, 9, pcaps/mounts.zip pkts 178/2306/2515/4853, docs/mounts.md "What
    /// retail answers"); none of its captures holds a boost, so the 64 is this server's choice: above every fixed entry of the wagon's array --
    /// the conversions' 1 and 2, the Unstuck's 4, Collect Cargo's 5 and the utilities' 6 + slot, of which there are fewer than 32
    /// (`reconcile_unstuck_cooldown`) -- which the array's one key, `Wagon::cooldown_key`, counts with them. Until #1698 the boost reused entry 3.
    static constexpr uint32_t kFirstCooldownItem = 64;

    /// The stat component's custom-delta field of StatRepInt32EveryoneProxy: 6 (the field of the open's first block, caravan_open_codec.cpp;
    /// StatRepInt32Owner, field 3, is CaravanRideCodec::kStatRepInt32Owner).
    static constexpr uint32_t kStatRepInt32EveryoneProxy = 6;

    /// The wagon's StatsComponent (its actor + 14) with `items` changed in the public array: ArrayReplicationKey `array_key` against
    /// BaseReplicationKey `base_key`, which must be the key the connection holds (the open's is CaravanOpenCodec::kStatsArrayKey; 0 is the whole
    /// array, as the open writes it). Throws std::invalid_argument for no items, a key that is not a positive int32, or a base that is not older.
    static BunchWriter public_change(const FIntrepidNetworkGUID& actor, const std::vector<aoc::wire::StatArrayItem>& items,
                                     uint32_t array_key, uint32_t base_key);
    /// The same, with `after` behind it in the one block: custom-delta fields already framed by CaravanOpenCodec::append_stats_field, the way A's death tick adds the road effect's removal (field 11) behind the Health
    /// (kill_death_a_pkt432 `wagon_stats`, 459 payload bits). The stats key chain is the one `array_key` and `base_key` name: Health, Caravan_MoveSpeed and the speed boost are all items of it (CaravanDeathCodec).
    static BunchWriter public_change(const FIntrepidNetworkGUID& actor, const std::vector<aoc::wire::StatArrayItem>& items,
                                     uint32_t array_key, uint32_t base_key, const BunchWriter& after);

    /// The same for the driver's owner-only array (the ride's is BasicCaravan::kOwnerStatsArrayKey).
    static BunchWriter owner_change(const FIntrepidNetworkGUID& actor, const std::vector<aoc::wire::StatArrayItem>& items,
                                    uint32_t array_key, uint32_t base_key);
};

}  // namespace aoc::protocol::emit
