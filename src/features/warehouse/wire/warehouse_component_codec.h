#pragma once
// The two dynamic pawn subobjects a warehouse visit creates (docs/warehouse.md, section 3), from the retail
// captures expand_storage_material f133 (a WarehouseResourceStorageComponent), expand_storage_item f231 (a
// NodeItemStorageComponent) and put_crate f128 / f188 (the same components updated: bReadOnly 0 on a visit, 1 on a close).
// Both are created the way a worn resource bag is (docs/resource-bag-wire.md): a class export, then a creation block
// `[1 rep][0 subobject][guid][0 stably named][0 destroy][class guid][1 actor is outer][SIP bits][properties]`; the
// client looks the GUID up first, so the same block updates a component that exists.
//
// Property handles (client type layout UWarehouseResourceStorageComponent, :44892 UNodeItemStorageComponent,
// handle numbers from the decoded streams): the base UItemStorageComponent has bReplicates 1, bIsActive 2, ItemLocationType 3
// (5 bits, EItemLocation MAX 25, :848), UResourceStorageComponent StorageMaxStackSizeModifiers 4.
//   tab:   4 StorageMaxStackSizeModifiers (the tab's only stack limit, the client reads no other: protocol-ref) 5 Area (3 bits) 6 AreaRecordGuid (i64) 7-10 PlayerGuid (4 x u32) 11 ResourceStorageComponentIndex (i32)
//          12 MaterialTabRecordGuid (i64) 13 SpecializedTab (i64; the dropdown header, SetResourceContainerDetails protocol-ref) 14 StorageType (2 bits) 15 bWithdrawOnly 16 bReadOnly
//          17 bIsMemberStorage
//   chunk: 5-8 PlayerGuid 13 ItemChunkRecordGuid (i64) 14 bWithdrawOnly (NodeGuid, handle 4, is never sent: f231)
// A property equal to its default is not written (the streams end `[SIP 0]` right after the last non-default one).
//
// A freehold's tab is the same component with Area 2 (Freehold) and ItemLocationType 19 (FreeholdResourceWarehouse); its
// chunks keep location 15 (EItemLocation has no freehold item location). INFERRED, all of it: no capture holds an area-2
// tab. The sources are the SDK's enums (client type layout, :1203) and the client's own 814 naming
// {2, estate} for a freehold's chest (docs/freeholds.md:768-770, probe 2026-10-14). `lists_for` says which OwnerInfo lists
// a window of each area fills.
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/owner_info_codec.h"
#include "protocol/emit/package_map_exporter.h"
#include "protocol/emit/resource_storage_replication_codec.h"

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::protocol::emit {

/// WarehouseResourceStorageComponent: one material tab or the crate tab of a node, or the material tab of a freehold.
struct WarehouseTabComponent {
    uint8_t area = 1;                       // FWarehouseId.Area: 1 Node (kAreaNode, captured), 2 Freehold (kAreaFreehold, INFERRED)
    int64_t node = 0;                       // FWarehouseId.AreaRecordGuid: the node's record, or the estate's in area 2
    std::array<uint32_t, 4> player{};       // the owner's FGuid words
    int32_t index = 0;                      // ResourceStorageComponentIndex
    int64_t tab_record = 0;                 // WarehouseStorageMaterialTab record
    bool crates = false;                    // StorageType Crates
    bool read_only = false;
    bool member = false;                    // bIsMemberStorage
    int64_t specialized = 0;                // SpecializedWarehouseTabDetailsRecord (SWTD) the tab was specialized to; 0 = none
    std::vector<ResourceStorageReplicationCodec::StackModifier> modifiers;  // StorageMaxStackSizeModifiers; empty = none
};

/// NodeItemStorageComponent: one item chunk.
struct NodeChunkComponent {
    std::array<uint32_t, 4> player{};
    int64_t chunk_record = 0;
};

/// The OwnerInfo lists a window of one area fills, as members of OwnerInfoCodec::WarehouseContainers; nullptr where the
/// area has none. WarehouseComponentCodec::lists_for is the one place that names them.
struct AreaLists {
    using Containers = std::optional<OwnerInfoCodec::ContainerList> OwnerInfoCodec::WarehouseContainers::*;
    using Ids = std::optional<OwnerInfoCodec::WarehouseIdList> OwnerInfoCodec::WarehouseContainers::*;
    Containers resource = nullptr;  // the material tabs' components
    Containers resource_also = nullptr;  // a second list the same components are listed in (a freehold's tab is in h67 and h69), nullptr for none
    Containers crates = nullptr;    // the crate tab's component
    Containers items = nullptr;     // the item chunks' components
    Ids material_ids = nullptr;     // the FWarehouseIds whose material tabs the client lists
    Ids crate_ids = nullptr;        // the FWarehouseIds whose crate tabs the client lists
};

class WarehouseComponentCodec {
public:
    // Class GUIDs of the protocol observations (put_crate f128 / expand_storage_item f231 creation headers).
    static constexpr uint64_t kTabClassGuid = 15406401492712839829ULL;    // WarehouseResourceStorageComponent
    static constexpr uint64_t kChunkClassGuid = 596528838789656347ULL;    // NodeItemStorageComponent
    static constexpr const char* kTabClassName = "WarehouseResourceStorageComponent";
    static constexpr const char* kChunkClassName = "NodeItemStorageComponent";
    // EItemLocation, client type layout; seen in f133 (14) and f231 (15).
    static constexpr uint8_t kResourceWarehouse = 14;
    static constexpr uint8_t kItemWarehouse = 15;
    // INFERRED: a freehold's tab takes the enum's FreeholdResourceWarehouse (client type layout); no capture holds one.
    static constexpr uint8_t kFreeholdResourceWarehouse = 19;
    static constexpr int kLocationBits = 5;
    static constexpr uint8_t kAreaNode = 1;  // EWarehouseArea::Node
    // EWarehouseArea::Freehold (client type layout). INFERRED: the value is the SDK's, but a window and a tab that
    // use it are in no capture; only the client's own 814 {2, estate} is (docs/freeholds.md:768-770).
    static constexpr uint8_t kAreaFreehold = 2;

    /// The EItemLocation a material tab of `area` carries: 14 for a node's (captured, f133), 19 for a freehold's (INFERRED);
    /// any other area keeps 14, as every tab did before area 2 existed.
    static uint8_t location_of(uint8_t area);

    /// The lists a window of `area` fills; an area with no row gets an empty AreaLists (every member nullptr).
    ///   area 1: materials h69, crates h70, items h71, ids h73 and h74 (h69-h71 captured: docs/warehouse.md:105-115; h73/h74 INFERRED).
    ///   area 2: materials h67 and h69 (the same tab component in both), items h71, ids h73, and no crate list, no h74 (INFERRED, see the .cpp).
    static AreaLists lists_for(uint8_t area);

    /// Class exports, flags 3 (path, no-load) and no checksum: the client checks one only when it stored it non-zero
    /// (client_routine.txt:453; the same choice NpcEmitter::mount_mesh_export makes, docs/mounts.md:1395). The classes'
    /// retail checksums are in no capture (the exports precede it). The package is the GameSystemsPlugin one the resource bag exports.
    static ExportEntry tab_class_export();
    static ExportEntry chunk_class_export();

    static BunchWriter tab_properties(const WarehouseTabComponent& c);
    static BunchWriter chunk_properties(const NodeChunkComponent& c);
    /// An update that sets bReadOnly alone: [0][SIP 16][bit][SIP 0], 18 bits (f128: 0, f188: 1).
    static BunchWriter read_only_properties(bool read_only);

    static BunchWriter tab_block(const FIntrepidNetworkGUID& guid, const WarehouseTabComponent& c);
    static BunchWriter chunk_block(const FIntrepidNetworkGUID& guid, const NodeChunkComponent& c);
    static BunchWriter read_only_block(const FIntrepidNetworkGUID& guid, bool read_only);
};

}  // namespace aoc::protocol::emit
