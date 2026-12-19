#pragma once
// ============================================================================
//  features/caravans/wire/caravan_collect_codec.h
//
//  The wagon's Collect Cargo button on the wire (docs/caravans.md M7.3 "Collect Cargo", docs/caravans-rpcs.md 3.5). The retail flow is L__Wagon_Collect_Crates and L__Raft_Collect_Crates (pcaps/Lance Bulk Pcap Feb 5.zip,
//  transport_caravans/Wagon Collect Crates/ and Raft Collect Crates/: the wagon 806250 on channel 200, its AbilityComponent 806262 and its crate container 806274 in the one session, the raft 808648 on channel 5, its
//  AbilityComponent 808660, in the other), cut into design generator and collect_raft_pkt233.json. In the order the client sees it, each block read to its last bit
//  (test_caravan_collect_codec):
//
//    C>S  AbilityComponent 28 ServerTriggerAbility(Caravan_CollectCargo)       pkt252 / pkt233  830 parameter bits (the raft's client also writes its ClientInstanceId, 862)
//    C>S  AbilityComponent 22 RequestHitVerification_Server                    same packet      471 parameter bits, the bookkeeping block that follows every trigger of the wagon's abilities
//    S>C  controller 234 ClientReceiveStabledVehicleLootCrates                 pkt260 / pkt240  8017 parameter bits: the vehicle and the crates near it            (`loot_crates`)
//    S>C  AbilityComponent 3 Cooldowns                                         pkt261 / pkt241  the ability's 3 s, 439 bits                                          (CooldownCodec::cooldown_at)
//    C>S  pawn 157 ServerFetchStabledVehicleInventoriesAtNode and 156 ServerFetchActiveStabledVehicleInventory   pkt262 / pkt242   nothing answers either
//    C>S  controller 990 ServerTryAddNearbyCrateToActiveVehicleStorage(NearbyCrateGuid)   pkt430 / pkt319   the crate picked, 129 parameter bits          (`read_nearby_crate`)
//    S>C  controller 236 ClientReceiveStorageEvent                             pkt434 / pkt326  the Add of the crate into the vehicle's container, with its "Acquired" toast
//    C>S  controller 438 ServerCloseCaravansary                                pkt435 / pkt333  the list's window closed
//    S>C  AbilityComponent 3 Cooldowns                                         pkt444 / pkt440  3.0 s after the entry began, the entry is removed (182 bits)
//
//  WHAT THE TRIGGER CARRIES. ServerTriggerAbility(int64 AbilityGuid, int32 ClientInstanceId, int32 AnimationIndex, FVector2D InputVector, bool bPvPForceFlag, TArray<UPrimitiveComponent*> Targets, TArray<FTransform>
//  TargetTransforms, FItemAbilityData ItemData; client type layout). The wagon's: the ability, no ClientInstanceId and no AnimationIndex, the InputVector (0, 0) written, no PvP flag, no Targets, ONE
//  TargetTransform -- rotation (0, 0, 0), translation (-614314.2, 385242.37, 12618.51), scale (1, 1, 1) -- and ItemData {slot -1, no item, location 24}. The raft's: ClientInstanceId 1, translation (-553840.31, 439649.53,
//  10681.53). THE TRANSLATION IS THE VEHICLE'S OWN PLACE, to the digit: the driver's ServerMovePacked on either side of each trigger (pkt241 and pkt256; pkt221 and pkt235) name the same. The ability aims on the ground (design/ability-aim.json:
//  mode ground, point_source cursor, range_cm 0, targeting Default_Self), and a range of 0 leaves the cursor nowhere but at its caster. The server reads the ability and the instance as it does for every ability
//  (aoc::net::rpc::read_triggered_ability) and the wagon's own place for where the crates are looked for; it reads no more of it.
//
//  THE 492-BIT BLOCK is RequestHitVerification_Server(FAbilityHitRequest; classes.hpp:55592, structs.hpp:45908), 471 parameter bits -- the shape docs/caravans-turn-in.md A.2 decodes for Vehicle_TurnIn: one hit component (a level
//  component of the client's, with a timestamp), the ability, the targeting record Default_Self 0x5429e3ea44f20002, the hit record Caravan_CollectCargo_Trigger 0x5429e5a856c50000, the actor's location as a packed vector
//  (header 85, the centimetre codes -614314, 385242, 12619: the aim, rounded) and its yaw and pitch. The server answers it with nothing and decides nothing from it.
//
//  THE LIST. ClientReceiveStabledVehicleLootCrates(FStabledVehicleClientData StabledVehicleClientData, TArray<FItemInstance> Crates; classes.hpp:11317): [1][the vehicle][1][u16 n][n x FItemInstance], with ONE crate in both captures
//  (8017 parameter bits = 1 + 6903 + 1 + 16 + 1096). The vehicle is the element of a 235 for the wagon's own record -- the same six parts, the same node, State Active -- and IS the 235's element bit for bit but for ONE bit:
//  its EAoCStabledVehicleType is 0 where the 235's is 1 (Caravan), in both captures (the 234's struct leaves the type at its default). The crates are the items as they are -- instance guid, CrateGuid, node purchased from,
//  quality, durability, creation time: the same bits the 236 and the 195 carry -- and what "near the vehicle" means is the server's: no capture holds a crate's place, and the ability's area is in no design file.
//  Nothing is captured of a list with no crate in it: an empty TArray is the parameter's default and is not written, as the 235's empty list is not.
//
//  THE PICK. The 990's parameter is `[1][FGuid]`, and the guid is the crate's CrateGuid -- the 234's item `crate` words (9040149d-7def47c9-a288bfa7-e85e1212 for the wagon's, 28dd0b23-ca6f48f6-a9aa9a41-24406753 for the raft's) --
//  and not its instance guid (the item's `guid`). The answer is the 236 that adds the crate to the vehicle's container -- the one the client was given when the window first opened: the wagon's actor + 24 (806274,
//  the rule CaravanCargoCodec::container_guid keeps for the containers this server makes) in the wagon's session, and 809808 in the raft's, opened much later -- in slot 0, the instigator the character's own guid, with the
//  "Acquired" toast (ItemStorageEventCodec's loot callout, LootCalloutWire::kLoot); the crate's own channel (an AAoCCargoActor) is closed 100 ms after the Add (reason 0).
//
//  THE COOLDOWN. Caravan_CollectCargo's `cooldown` is 3 (design/ability-definitions.json:5691) and both captures' Cooldowns blocks say 3.0 s, triggered, with the synchronized clock's start and end and no charges
//  (ReplicationID 1 on the wagon and 2 on the raft: the entries are numbered by the retail server as the conversions' are; this server's own number is `kCooldownItem`). 3.0 s after it began retail removes the entry --
//  182 bits, a delta of key 3 against base 1 on the wagon and 6 against 4 on the raft with one item deleted. That removal is NOT sent here, as the conversions' and the Unstuck's entries are never removed at their end
//  (their `end` lies in the past on the synchronized clock the client reads it against); `CaravanUnstuckCodec::cooldown_removed` writes the same block, with its base one key behind where retail's is the key the entry
//  was sent on.
//
//  Every number below is a capture's, and says which; the ones that are not are named as the server's.
// ============================================================================
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/item_instance_codec.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::protocol::emit {

class CaravanCollectCodec {
public:
    /// The ability: Caravan_CollectCargo, 0x5429e5a8525b02c1 (design/ability-definitions.json:5687; slot 4 of the vehicle bar, CaravanOpenCodec::kAbilities[3]), in both captures' trigger, bookkeeping block and Cooldowns entry.
    static constexpr uint64_t kAbility = 0x5429e5a8525b02c1ULL;

    /// The controller's fields (held against net/rpc/net_function_table.inc by the test): the server's list, and the client's pick.
    static constexpr uint32_t kClientReceiveStabledVehicleLootCrates = 234;
    static constexpr uint32_t kServerTryAddNearbyCrateToActiveVehicleStorage = 990;

    /// The ability's cooldown: 3 s, design/ability-definitions.json:5691 and the 3.0 of both captures' Cooldowns blocks. The entry it takes in the wagon's `Cooldowns` array is this server's own number: 1 and 2 are the
    /// conversions', 3 the speed boost's and 4 the Unstuck's (the array's one key is the wagon's `cooldown_key`).
    static constexpr float kCooldownSeconds = 3.0f;
    static constexpr uint32_t kCooldownItem = 5;

    /// EAoCStabledVehicleType of the vehicle in the 234: 0 in both captures, where the 235's is 1 (Caravan).
    static constexpr uint8_t kLootVehicleType = 0;

    /// The 234's parameters: `vehicle` -- FStabledVehicleClientData as a 235's element has it (the bits CaravanMaster::vehicle_data writes) -- and `crates`, each as the whole item. No crate is the TArray's default: it is not
    /// written. Throws std::invalid_argument for more crates than a u16 counts and what ItemInstanceCodec::encode_plain refuses.
    static BunchWriter loot_crates(const BunchWriter& vehicle, const std::vector<PlainItemWireState>& crates);

    /// The 990's parameter, `[1][FGuid]`: the four words of the CrateGuid it names. A parameter left at its default -- not written, or no parameter bits at all -- is the zero guid, which names no crate. Nothing when it says it
    /// holds a guid and the bits do not: fewer than the 129 it takes in the parameter or in the buffer. `pos` is where the parameters start, in bits from `data`, `parameter_bits` how many there are.
    static std::optional<std::array<uint32_t, 4>> read_nearby_crate(const uint8_t* data, size_t data_len, size_t pos, uint64_t parameter_bits);
};

}  // namespace aoc::protocol::emit
