#pragma once
// ============================================================================
//  features/caravans/wire/caravan_cargo_codec.h
//
//  The wagon's crate window on the wire (docs/caravans.md M7.3, docs/caravans-rpcs.md 3.4): what the client is sent when its player presses
//  F at the wagon -- the window itself (195 on the controller), the container it shows (a dynamic sub-object of the player's pawn, created
//  from a class the client is exported, named in the pawn's OwnerInfo) and the container's contents (108 on the pawn) -- and what moves a
//  crate between the player's back and that container (the client's 808, the server's two 236). Each of them is held bit for bit against
//  the blocks of the five protocol observations that show an F window, which design generator cuts into
//  design generator*.json (test_caravan_cargo_codec):
//
//    cargo_open_lance_pkt253          L__Wagon_Mount_as_Driver    the first F of a session: 195, the pawn bunch with the OwnerInfo and the NEW container,
//                                                                 the wagon's interactable (226 bits), the client's 177 and the 108 it is answered with
//    cargo_equip_wagon_lance_pkt48    L__Equip_Crate_onto_Wagon   a later F (195, interactable 81 bits), the 808 of the crate on the back into slot 0
//                                                                 and the 236 Remove (equipment) and Add (container) that answer it
//    cargo_unequip_wagon_lance_pkt59  L__Unequip_Crate_from_Wagon the F with the crate in slot 0 (195 of 2764 parameter bits), the 808 back and its two 236
//    cargo_equip_raft_lance_pkt192    L__Equip_Crate_onto_Raft    the same on the converted wagon: the same actor, the same container, another status word
//    cargo_unequip_raft_lance_pkt102  L__Unequip_Crate_from_Raft
//
//  The layouts, each decoded to its last bit in every capture that holds it (docs/caravans-rpcs.md 3.4):
//
//    195 ClientOpenDeployedVehicleMenu(UWarehouseResourceStorageComponent* VehicleStorage, FItemStorageData StorageData, FGuid StabledVehicleGuid,
//        FString VehicleOwnerName): [1][the container's guid, 128 bits] then [1][StorageData] exactly as ItemStorageCodec::parameters writes them
//        -- name "", weight 0, MaximumItems 3, three slots, Dimension 3.0 x 1.0 as doubles, no matrix: 1371 bits empty -- then [1][the four words of
//        the caravan's guid][1][the owner's name as an ANSI FString]. 1669 bits for the empty store (the owner's name 16 letters), 2764 with one crate in slot 0.
//    108 ClientReceiveStoragePayload (the PAWN's, not the controller's 237): the first 1371 bits of the 195, nothing else.
//    container    created on the pawn's channel by the block [1 rep layout][0 sub-object][guid, 128 bits][0 not stably named][0 not a destroy][the class's guid,
//        128 bits][1 the actor is the outer][SIP length][the properties]: ItemLocationType (handle 3, five bits) 17 = EItemLocation::Caravan, PlayerGuid (7..10) the
//        owner's CharacterGuid, StorageType (14, two bits) 1 = Crates. 192 bits. The class is UWarehouseResourceStorageComponent (a
//        UResourceStorageComponent: the resource bags' class), 0xd5ce8887f0325a95 in every capture; the container's id is the wagon's actor + 24 under the
//        actor's own server id and randomizer (806250 -> 806274 in the Lance session, 296754 -> 296778 in A__RIDE).
//    OwnerInfo    ActiveStabledVehicleStorage: [0][SIP 75][u64 node][SIP 76..79][the four words of the caravan's guid][SIP 80][the container's guid][SIP 0], 377 bits.
//    interactable the cargo input (0) used: InputEffectStatuses[0] -- SaddleBagCodec::input_effect, the saddle bag's own record -- the use counted in the top five
//        bits of the status word (0x08000004 the first use, 0x28000004 the fifth, 0x48000004 the ninth), and with the first the player's pawn.
//    808 / 236    a Move of the crate between the equipment container's slot 53 and the wagon container's slot 0, and the server's Remove and Add (the two a
//        player's own moves are answered with, StorageEventReplies): no toast, the item and the instigator carried, the status unset (14).
//
//  What no capture holds, and this file therefore infers:
//    * The class's EXPORT. Every capture's session had it already; the server exports it (class_export) without a checksum -- the mount emitter's exports
//      carry none either, and the client took that (docs/mounts.md) -- under the package the resource bags' class is exported under.
//    * The node (OwnerInfo handle 75) of a GM's wagon: retail's is the node it was stabled at (Winstead, 0x62d024b45678). A GM's wagon has none and writes 0.
//    * Every refusal's status. Retail's answer to a crate that cannot move is in no capture; the statuses are EItemStorageErrors' own
//      (client type layout) the way the player's own storage path answers a request it refuses -- the request echoed with the status.
// ============================================================================
#include "features/caravans/data/crate_store.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/item_storage_event_codec.h"
#include "protocol/emit/package_map_exporter.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace aoc::protocol::emit {

class CaravanCargoCodec {
public:
    // ---- the fields (held against net/rpc/net_function_table.inc by the test; the captures' blocks are these fields) ----

    /// Controller, S>C: the window (docs/caravans-rpcs.md 3.4).
    static constexpr uint32_t kClientOpenDeployedVehicleMenu = 195;
    /// Controller, S>C: a change of a container's contents, one per slot that changed (Remove, Add).
    static constexpr uint32_t kClientReceiveStorageEvent = 236;
    /// Controller, S>C, no parameters: the vehicle's inventory window closes. Retail sends it when a caravan is deleted
    /// (L__Delete_Caravans pkt260, A__DELETE pkt376, caravans-rpcs.md 2.1).
    static constexpr uint32_t kRequestVehicleInventoryClose = 370;
    /// Controller, C>S: the client's fetch of its deployed vehicles, ~100 ms after every F. Retail answers with a 235 this server does not build.
    static constexpr uint32_t kServerFetchDeployedVehicles = 507;
    /// Pawn, S>C: a container's whole contents, the answer to a 177.
    static constexpr uint32_t kPawnClientReceiveStoragePayload = 108;

    // ---- the container ----

    /// The container is the wagon's actor + 24, under the actor's server id and randomizer: 806250 -> 806274 (Lance), 296754 -> 296778 (A__RIDE)
    /// -- every F capture, caravans-rpcs.md 3.4. The wagon's own components take +4 .. +22 (CaravanOpenCodec), the next even id is the container's.
    static constexpr uint64_t kContainerOffset = 24;
    static FIntrepidNetworkGUID container_guid(const FIntrepidNetworkGUID& actor);

    /// The export of UWarehouseResourceStorageComponent's class (WarehouseComponentCodec::kTabClassGuid, the one every capture's creation block names: the F captures, the purchase and the node
    /// warehouses, caravans-rpcs.md 1.2). Its checksum is in no capture, and the export writes none.
    static ExportEntry class_export();

    /// The component's replicated properties a creation writes (UItemStorageComponent 1 bReplicates, 2 bIsActive, 3 ItemLocationType -- ResourceStorageReplicationCodec's --; the
    /// warehouse's own 7..10 PlayerGuid, 14 StorageType: design generator against the installed client).
    static constexpr uint32_t kPlayerGuid = 7, kStorageType = 14;
    static constexpr int kStorageTypeBits = 2;
    /// EItemLocation::Caravan, and EResourceStorageType::Crates (General is 0).
    static constexpr uint8_t kCaravanLocation = 17, kCratesStorage = 1;

    /// [0][SIP 3][5 bits][SIP 7..10][the owner's four words][SIP 14][2 bits][SIP 0]: 192 bits.
    static BunchWriter container_properties(const std::array<uint32_t, 4>& owner);
    /// The content block that creates the container on the pawn's channel (the framing above). Throws std::invalid_argument for an id that is not a
    /// dynamic (even) NetGUID.
    static BunchWriter container_creation(const FIntrepidNetworkGUID& container, const std::array<uint32_t, 4>& owner);

    // ---- the pawn's OwnerInfo ----

    /// UOwnerInfoComponent's ActiveStabledVehicleStorage (h75-80, client type layout): the node record, the four words of the
    /// caravan's guid and the container.
    static constexpr uint32_t kActiveNode = 75, kActiveVehicleGuid = 76, kActiveContainer = 80;
    struct ActiveStorage {
        uint64_t node = 0;                          // NodeRecordGuid: the node the caravan was stabled at (retail's); 0 for a GM's wagon
        std::array<uint32_t, 4> vehicle{};          // StabledVehicleGuid
        FIntrepidNetworkGUID container;             // StabledVehicleContainer
    };
    static BunchWriter active_storage_properties(const ActiveStorage& active);

    // ---- the window and its contents ----

    /// The 195's parameters: the container, the store's contents as FItemStorageData, the caravan's guid and the owner's name. Throws
    /// std::invalid_argument for a store that has no slots, a crate without creation state or a name that is not ASCII.
    static BunchWriter menu(const FIntrepidNetworkGUID& container, const aoc::net::CrateStore& store, const std::array<uint32_t, 4>& vehicle,
                            const std::string& owner_name);
    /// The 108's parameters: the container and its contents (ItemStorageCodec::parameters, the first 1371 bits of the 195 when the store is empty).
    static BunchWriter storage_payload(const FIntrepidNetworkGUID& container, const aoc::net::CrateStore& store);

    /// The wagon's interactable, the cargo input used for the `uses`-th time (1 the first): the status word counts, and with the first the player's pawn
    /// is named (SaddleBagCodec::input_effect_block).
    static BunchWriter input_used(const FIntrepidNetworkGUID& actor, uint32_t uses, const std::optional<FIntrepidNetworkGUID>& player);

    // ---- moving a crate ----

    /// The Add that tells the client a crate arrived in `container`'s slot `slot` and the Remove that tells it one left: the source unset (guid 0, no
    /// slots, status 14), the whole item, the instigator, one target holding the slot reference, no toast -- the shape of the captures' two 236 of a
    /// load and of an unload. Throws std::invalid_argument for a crate without creation state.
    static ItemStorageEventWire added(const FIntrepidNetworkGUID& container, uint32_t slot, const items::ItemInstance& crate,
                                      const std::string& instigator);
    static ItemStorageEventWire removed(const FIntrepidNetworkGUID& container, uint32_t slot, const items::ItemInstance& crate,
                                        const std::string& instigator);

    // ---- what the client asks ----

    /// The 177's parameter: `[1][the container's guid]`. Nothing when it is not sent or `payload_bits` is short of the 129 bits it takes.
    static std::optional<FIntrepidNetworkGUID> read_storage_request(const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits);
};

}  // namespace aoc::protocol::emit
