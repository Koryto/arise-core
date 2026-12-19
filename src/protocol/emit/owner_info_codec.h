#pragma once
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/component_block.h"
#include "protocol/emit/intrepid_netguid.h"
#include <array>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace aoc::protocol::emit {
// UOwnerInfoComponent, the Pawn's per-owner state subobject exported at
// bootstrap as "OwnerInfo". Its ResourceContainers array (handle 66, verified
// against the protocol observations in docs/resource-bag-wire.md) lists the worn
// resource bags' storage components; the client's OnRep_ResourceContainers
// hands them to the inventory UI.
class OwnerInfoCodec {
public:
    static constexpr uint32_t kResourceContainers = 66;
    static constexpr uint32_t kMemberStatus = 8;
    // WeaponSkillLineId, an FWeaponSkillLinesId flattened into its three
    // leaves by the RepLayout (live 2026-09-12), the last properties before
    // ResourceContainers 66.
    static constexpr uint32_t kWeaponSkillLineGuid = 63;
    static constexpr uint32_t kWeaponSkillLineType = 64;
    static constexpr uint32_t kWeaponSkillLineName = 65;

    // EMemberStatus, the account role the client reads to decide whether a
    // character is a game master (docs/gm-mode.md). AAoCPlayerController::bIsGM
    // compares OwnerOnlyInfo (APlayerCharacter+0x1990) offset 0x141 against 1,
    // and that offset is MemberStatus; the 84 call sites of bIsGM are the whole
    // GM command surface of the client.
    //
    // Width: FEnumProperty::NetSerializeItem (client protocol-ref) writes
    // min(ElementSize * 8, CeilLogTwo(GetMaxEnumValue() + 1)) bits for every
    // engine net version >= 12. EMemberStatus_MAX is 4, so CeilLogTwo(5) = 3
    // bits -- not the 2 that CeilLogTwo(4) suggests. The +1 only matters when
    // the enum's maximum is a power of two, which is why the enums verified
    // before this one (EItemLocation 25 -> 5, EMaxStackSizeAction 3 -> 2,
    // EChatCategory 148 -> 8) never showed it. Two bits made the client read
    // the terminator one bit early and log "Error reading RepIndex" on the
    // OwnerInfo component (live 2026-09-11).
    enum class MemberStatus : uint8_t { Member = 0, Gm = 1, Admin = 2 };
    static constexpr int kMemberStatusBits = 3;
    static constexpr size_t kResourceBagSlots = 3; // EEquipSlot ResourceBag_0..2
    using ResourceContainers = std::array<std::optional<uint64_t>, kResourceBagSlots>;

    // Property stream: [0][SIP 66][u16 3][per written element: SIP index+1,
    // GUID][SIP 0][SIP 0]. An element left out (nullopt) keeps its value on
    // the client, as retail writes only the worn bag; an element of 0 is a
    // null object reference (an all-zero GUID), which clears the slot of a
    // bag taken off so that OnRep_ResourceContainers reports the change to
    // the Materials tab. The component itself is destroyed separately.
    static BunchWriter resource_containers_properties(const ResourceContainers& containers);
    // The three warehouse container lists (docs/warehouse.md, "Replication"), handles from the live
    // registration (~/.local/share/aoc-re-exports/2026-09-27-mayor-research/re-mayor-gate/cmp_ownerinfo.txt:19-25):
    // NodeResourceWarehouse 69 and NodeCrateWarehouse 70 (an FWarehouseCache, of which only ActiveComponents
    // replicates) and NodeItemContainers 71 (a TArray<UNodeItemStorageComponent*>). Each is the same array shape,
    // [SIP handle][u16 size]{[SIP index + 1][guid128]}*[SIP 0]: the size is the array's, the elements are the
    // slots that changed (put_crate f128: h69 [1: 803814], h70 [1: 803812]; expand_storage_material f133: h69 size 2
    // with element 2 only; f188, the window closed: both size 0).
    static constexpr uint32_t kNodeResourceWarehouse = 69;
    static constexpr uint32_t kNodeCrateWarehouse = 70;
    static constexpr uint32_t kNodeItemContainers = 71;
    struct ContainerList {
        uint16_t size = 0;
        std::vector<std::pair<uint32_t, FIntrepidNetworkGUID>> changed;  // 1-based index, component
    };
    // FreeholdResourceWarehouse 67: the freehold's counterpart of NodeResourceWarehouse, an FWarehouseCache at UOwnerInfoComponent +0x580
    // (Net, RepNotify OnRep_FreeholdResourceWarehouse; client type layout, :56940). The handle number is the shipping
    // client's own registration (`design generator handles`: 66 ResourceContainers, 67 FreeholdResourceWarehouse, 68
    // FreeholdCrateWarehouse, 69 NodeResource). INFERRED: that its elements take h69's array shape, [SIP 67][u16 size]{[SIP index + 1]
    // [guid128]}*[SIP 0] (the two properties are one type), and that the client lists a freehold's tab from it; no capture carries h67.
    // warehouse_properties writes it before 69: handles go out in ascending order.
    static constexpr uint32_t kFreeholdResourceWarehouse = 67;
    // WarehouseMaterialTabsByIds 73 and WarehouseCrateTabsByIds 74: TArray<FWarehouseId>, the nodes the window's Materials and
    // Cargo accordions list (UWarehouseStorageMenu::NodeListItems is a TMap<int64 node, ...>, client type layout;
    // without them the sidebar shows "Items" alone, live 2026-10-02). INFERRED: no capture carries either. An element is the
    // flattened FWarehouseId, [SIP 2i+1][u3 EWarehouseArea][SIP 2i+2][i64 AreaRecordGuid] (the leaf-handle scheme of
    // ResourceStorageReplicationCodec's modifiers), after the u16 array size.
    static constexpr uint32_t kWarehouseMaterialTabsByIds = 73;
    static constexpr uint32_t kWarehouseCrateTabsByIds = 74;
    static constexpr int kWarehouseAreaBits = 3;  // EWarehouseArea MAX 5, as the 1012's
    struct WarehouseIdList {
        std::vector<std::pair<uint8_t, int64_t>> ids;  // (area, node record)
    };
    // NodeStabledVehicleStorageCache (handle 72; UOwnerInfoComponent +0x610, client type layout): an FNodeStabledVehicleStorageCache
    // (client type layout), the node a Caravan window is for and the container of each vehicle stabled there (a TMap<FGuid,
    // UWarehouseResourceStorageComponent*>), written as ONE handle by the struct's own serializer: [i64 NodeRecordGuid][u32 n]{[FGuid vehicle][netguid container]}*n.
    // A purchase's 157 is answered with it (L297, A292: 369 bits with one entry); a launch's block carries it with no entry, in the same stream as the two warehouse lists
    // emptied and the wallet's field after it (docs/caravans-master.md A.3 row 8, A.4 row 6). Bit for bit against design generator/
    // purchase_{lance_pkt249,a_pkt242}.json, owner_info_container_map, and launch_{lance_pkt116,a_pkt190}.json, owner_info_launched (test_stabled_vehicle_codecs).
    static constexpr uint32_t kNodeStabledVehicleStorageCache = 72;
    struct StabledContainer {
        std::array<uint32_t, 4> vehicle{};  // StabledVehicleGuid: the four words of its FGuid, in the wire's order (CharacterGuidCodec::parse's)
        FIntrepidNetworkGUID container;     // the vehicle's UWarehouseResourceStorageComponent, created on the pawn
    };
    struct StabledCache {
        uint64_t node = 0;                           // NodeRecordGuid: the node of the Caravan window
        std::vector<StabledContainer> containers;    // the vehicles stabled there that have a container on this connection: none at a launch of the only one
    };
    struct WarehouseContainers {
        std::optional<ContainerList> resource, crates, items;  // a list left out keeps its value on the client
        std::optional<ContainerList> freehold_resource;        // handle 67, written before 69; INFERRED (kFreeholdResourceWarehouse)
        std::optional<WarehouseIdList> material_ids, crate_ids;
        std::optional<StabledCache> stabled_cache;             // handle 72, between the item containers (71) and the tab-id lists (73): left out, the client keeps its cache
    };
    // [0]{[SIP handle][u16 size]{[SIP index][guid128]}*[SIP 0]}*[SIP 0]; handle 72 is [SIP 72][i64][u32 n]{[FGuid][guid128]}*n with no terminator of its own, as every handle's
    // value is followed by the next handle's SIP and the stream by its closing [SIP 0].
    static BunchWriter warehouse_properties(const WarehouseContainers& lists);
    // Handle 72 alone: [0][SIP 72][i64 node][u32 n]{[FGuid][netguid]}*n[SIP 0] -- the answer to a pawn's 157 (the type and the layout are above, with the lists it shares a stream with).
    static BunchWriter stabled_cache_properties(uint64_t node, const std::vector<StabledContainer>& containers);
    // PlayerKnownRecipeIds (handle 60; UOwnerInfoComponent TArray<int64>, Net + RepNotify OnRep_PlayerKnownRecipes,
    // client type layout, :56950): the recipes the character learned, the whole list on every send.
    // [0][SIP 60][u16 n]{[SIP i][i64 id]}i=1..n[SIP 0][SIP 0], the array shape of the warehouse lists above. Held bit for
    // bit against the four retail blocks in design generator*.bits (the handle's
    // span: SIP 60, size, n elements of 72 bits (80 from index 128 on, where the SIP takes 16), the array's [SIP 0]; test_known_recipes_codec). Every captured send is the whole list;
    // the update after a learn was never captured and is sent the same way (docs/crafting.md "Learning a recipe").
    static constexpr uint32_t kPlayerKnownRecipeIds = 60;
    static BunchWriter known_recipes_properties(const std::vector<uint64_t>& recipes);
    static BunchWriter known_recipes_block(uint64_t owner_info_guid, const std::vector<uint64_t>& recipes);
    // Property stream of the member status alone: [0][SIP 8][2 bits][SIP 0].
    static BunchWriter member_status_properties(MemberStatus status);
    static BunchWriter member_status_block(uint64_t owner_info_guid, MemberStatus status);
    // The skill line of the weapon the character is wielding, the answer to
    // the client's own "which weapon is this?" (docs/abilities.md). Without
    // it every ability with a weapon requirement fails as
    // EAbilityFailureType::InvalidWeapon and the skill tree shows no weapon.
    // The three leaves of the FDesignDataObjectId in handle order; the name
    // is NAME_None, the way every design id the client sends carries it.
    static BunchWriter weapon_skill_line_properties(uint64_t record_id, uint64_t type_id);
    static BunchWriter weapon_skill_line_block(uint64_t owner_info_guid, uint64_t record_id, uint64_t type_id);
    // MayorNode (handle 3) and CitizenNodeGuid (handle 4), UOwnerInfoComponent
    // +0x118/+0x120 (client type layout
    // 56898-56899; handle numbers from protocol notes, "The
    // mayor gate", live against `design generator`). The
    // client's `IsMayor()` (`protocol-ref`, protocol notes)
    // reads both through the pawn and is true only when they agree and are
    // nonzero, so a write always carries both together, never one alone.
    static constexpr uint32_t kMayorNode = 3;
    static constexpr uint32_t kCitizenNodeGuid = 4;

    // [0][SIP 3][u64][SIP 4][u64][SIP 0], 153 bits with both present -- an
    // absent handle (and its 8+64 bits with it) is left out entirely, which
    // is the only shape retail's own capture ever carries: `CitizenNodeGuid`
    // alone, `MayorNode` absent (fixtures/reference trace packet 1557,
    // byte-identical resend at 1643, the pawn's OwnerInfo on channel 19;
    // protocol notes, "What is actually seen on the wire
    // today"; test_resource_bag_codec.cpp). A caller that means to clear a
    // field the client may already hold nonzero passes 0 for it explicitly,
    // not nullopt -- omitting it leaves the client's own value untouched,
    // and only a changed value re-fires `OnRep_MayorNode`/
    // `OnRep_CitizenNodeGuid`'s "no longer mayor/citizen" toast.
    static BunchWriter node_roles_properties(std::optional<int64_t> mayor, std::optional<int64_t> citizen);
    static BunchWriter node_roles_block(uint64_t owner_info_guid, std::optional<int64_t> mayor, std::optional<int64_t> citizen);
    // CharactersNodeData (handle 6, an FCharacterNodeData array whose fourth leaf is the citizen node)
    // and CitizenCooldownEndDate (handle 84): client type layout,56902,56928,
    // protocol notes:107-121.
    static constexpr uint32_t kCharactersNodeData = 6;
    static constexpr uint32_t kCitizenCooldownEndDate = 84;
    static constexpr uint32_t kCharacterNodeDataCitizenLeaf = 4;

    // What the Citizenship Manager's become and renounce send: [0][SIP 4][u64 node][SIP 6][u16 1]
    // [SIP 4][u64 node][SIP 0] and, on a renounce, [SIP 84][u64 cooldown end] before the closing [SIP 0].
    // Become (node != 0): 185 bits, captured_citizenship_owner_info_f180; renounce (node 0, a cooldown end,
    // the send time with a 0 s cooldown): 257 bits, captured_citizenship_owner_info_f315
    // (test_citizenship_codec).
    static BunchWriter citizenship_properties(int64_t citizen_node, std::optional<int64_t> cooldown_end);
    static BunchWriter citizenship_block(uint64_t owner_info_guid, int64_t citizen_node,
                                         std::optional<int64_t> cooldown_end);

    // Player wallet: UOwnerInfoComponent.Currencies, an FFMapint64uint64
    // (element {u64 Value; i64 Key}, Value first on the wire), a custom-delta
    // field. Field 27 of max 33: 31 Net properties + 2 UActorComponent
    // (client type layout; rule at
    // guid_bool_map_codec.h:61-68); Currencies is the 26th -> 2+25.
    // Wire shape and both retail samples: docs/player-wallet.md,
    // ~/.local/share/aoc-re-exports/2026-09-30-wallet/NOTES.md,
    // src/protocol/tools/captured_wallet_{sell_p123,craft_f712}.bin
    // (test_owner_info_currencies.cpp).
    static constexpr uint32_t kCurrencies = 27, kCurrenciesMax = 33;
    // CurrencyDef "Copper" id, CacheDB.dbc (NOTES.md "Design ids").
    static constexpr int64_t kCopperCurrencyDef = 0x5429e4107d6e0000;

    // The field body: [SerializeInt 27, 33][SIP 129+160*N][1][ArrayRepKey]
    // [BaseRepKey][NumDeleted 0][NumChanged N]{[RepID][Value][Key]}*N.
    // Base is the previous ArrayRepKey (0 on the first send). Entries are
    // (currency def, value in copper); RepIDs count from 1.
    static BunchWriter currencies_fields(uint32_t array_key, uint32_t base_key,
                                         const std::vector<std::pair<int64_t, uint64_t>>& entries);
    // Component block with rep_layout 0 (component_block.h:append_component_block).
    static BunchWriter currencies_block(uint64_t owner_info_guid, uint32_t array_key, uint32_t base_key,
                                        const std::vector<std::pair<int64_t, uint64_t>>& entries);
    // Stably named subobject block carrying one of the streams above.
    static BunchWriter resource_containers_block(uint64_t owner_info_guid, const ResourceContainers& containers);

    // Public for a caller that already holds the properties (CitizenshipService's sink).
    static BunchWriter subobject_block(uint64_t owner_info_guid, const BunchWriter& properties);
};
}
