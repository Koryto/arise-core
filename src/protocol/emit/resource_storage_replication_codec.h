#pragma once
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/package_map_exporter.h"
#include <stdexcept>
#include <string>
#include <vector>

namespace aoc::protocol::emit {
// A worn resource bag is a UResourceStorageComponent the server creates on
// the Pawn at runtime; the client has no such default subobject, so it is
// replicated as a dynamic subobject (docs/resource-bag-wire.md, retail
// capture packet 107). Two pieces are needed before the container can be
// referenced: the class export and the creation block below; the container
// payload itself travels through ClientReceiveStoragePayload as for the
// backpack and equipment.
class ResourceStorageReplicationCodec {
public:
    // Retail export of the class object, reused verbatim: the checksum is the
    // class's FClassNetCache checksum the client verifies on load. The package
    // GUID is the one the NPC templates already export for the same package.
    static constexpr uint64_t kClassGuid = 11144499416456600109ULL;
    static constexpr uint32_t kClassChecksum = 0xf3927ccdu;
    static constexpr uint64_t kPackageGuid = 158953490572197689ULL;
    static constexpr const char* kClassName = "ResourceStorageComponent";
    static constexpr const char* kPackagePath = "/Script/GameSystemsPlugin";
    // UItemStorageComponent RepLayout: bReplicates 1, bIsActive 2, then
    // ItemLocationType (EItemLocation, five bits) as handle 3; retail sends
    // exactly that one property when it creates the component.
    static constexpr uint32_t kItemLocationType = 3;
    static constexpr int kLocationBits = 5;
    enum class Location : uint8_t { Resource0 = 11, Resource1 = 12, Resource2 = 13 };
    // UResourceStorageComponent::StorageMaxStackSizeModifiers, handle 4: a
    // dynamic array of FStorageMaxStackSizeModifier {FGameplayTag Tag,
    // EMaxStackSizeAction Action, float Value}. The struct has no
    // NetSerialize, so each element expands into three leaf commands with
    // handles 3i+1..3i+3; the tag replicates as an FName because the client's
    // GameplayTagsSettings has FastReplication off, the action in
    // min(1 * 8, CeilLogTwo(EMaxStackSizeAction_MAX + 1 = 4)) = 2 bits, the
    // enum width rule of FEnumProperty::NetSerializeItem (protocol/emit/
    // owner_info_codec.h carries the protocol analysis).
    static constexpr uint32_t kStorageMaxStackSizeModifiers = 4;
    static constexpr int kActionBits = 2;
    static constexpr size_t kCommandsPerModifier = 3;
    struct StackModifier {
        std::string tag; bool multiply = false; float value = 0;
        bool operator==(const StackModifier&) const = default;
    };

    // The handle 4 property as creation_properties writes it: [SIP 4][u16 count][per element: SIP 3i+1, FName tag, SIP 3i+2, 2-bit action, SIP 3i+3, float value][SIP 0].
    // Nothing for an empty array. Shared with WarehouseComponentCodec, whose tab is a UResourceStorageComponent too.
    static void write_stack_modifiers(BunchWriter& out, const std::vector<StackModifier>& modifiers);

    static ExportEntry class_export();
    // The export of the class of a component the server creates as a dynamic subobject and whose class lives in this same package (GameSystemsPlugin): the warehouse's
    // WarehouseResourceStorageComponent and NodeItemStorageComponent (WarehouseComponentCodec) and the caravan's container, which is the first of them (CaravanCargoCodec).
    // By its name, with no checksum (no capture holds these classes' exports, and the client compares a checksum only when it stored one non-zero: client_routine,
    // protocol notes, as docs/mounts.md:1393 reads it), under the package of the bags' own export -- its guid and path above, flags byte 0x05,
    // the checksum 0 following. `no_load` is the entry's bNoLoad flag, the caller's: the warehouse sets it (flags 3: the convention of the generated component exports here,
    // taken over for its two classes, docs/warehouse.md:115-116), the caravan's container's does not (flags 1, as it was built before this builder was shared; the retail
    // export of the bag class above has the bit clear too). test_component_class_export pins the one bit between them,
    // and docs/caravans.md M7.4 says why it is left.
    static ExportEntry component_class_export(uint64_t class_guid, const char* name, bool no_load);
    // Property stream of a component: [0][SIP 3][location], then with
    // modifiers [SIP 4][u16 count][per element: SIP 3i+1, FName tag,
    // SIP 3i+2, 2-bit action, SIP 3i+3, float value][SIP 0], and [SIP 0].
    // Retail creates a bag with the location alone.
    static BunchWriter creation_properties(Location location, const std::vector<StackModifier>& modifiers = {});
    // Content block that removes a created subobject again (UE's subobject
    // delete message): [0 bHasRepLayout][0 subobject][component GUID]
    // [0 not stably named][1 destroy message][u8 delete flags = 0 Destroyed].
    // 140 bits. By the whole NetGUID the subobject was CREATED under: retail
    // destroys a stabled vehicle's container at the launch under the same triple
    // it was created with, 806214 / 33 / 1883470349 in Lance's session and
    // 296692 / 17 / 1235674847 in A's (design generator*.json,
    // container_destroyed, docs/caravans-master.md A.4 row 8): a client that
    // registered an object under ServerId 33 does not find it under ServerId 0.
    static BunchWriter destroy_block(const FIntrepidNetworkGUID& component);
    // The same for a component this server numbered itself, whose ServerId and
    // Randomizer are 0: the resource bags' (deliver_resource_bags). It is the
    // overload above with {component_guid, 0, 0}, so there is one writer.
    static BunchWriter destroy_block(uint64_t component_guid);
    // Content block that creates the subobject on the Pawn channel:
    // [1 bHasRepLayout][0 subobject][component GUID][0 not stably named]
    // [0 not a destroy message][class GUID][1 the actor is the outer][SIP bits][properties].
    // The same block updates a component that exists already: the client
    // looks the GUID up before it creates anything and applies the properties.
    static BunchWriter creation_block(uint64_t component_guid, Location location, const std::vector<StackModifier>& modifiers = {});
};
}
