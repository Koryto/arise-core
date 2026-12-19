#include "features/warehouse/wire/warehouse_component_codec.h"

#include "protocol/emit/component_block.h"
#include "protocol/emit/resource_storage_replication_codec.h"

namespace aoc::protocol::emit {

namespace {
constexpr uint32_t kItemLocationType = 3;  // as ResourceStorageReplicationCodec::kItemLocationType
constexpr uint32_t kArea = 5, kNode = 6, kTabPlayer = 7, kIndex = 11, kTabRecord = 12, kSpecialized = 13, kStorageType = 14;
constexpr uint32_t kWithdrawOnly = 15, kReadOnly = 16, kMemberStorage = 17;
constexpr uint32_t kChunkPlayer = 5, kChunkRecord = 13;
constexpr int kAreaBits = 3, kStorageTypeBits = 2;  // EWarehouseArea MAX 5, EResourceStorageType MAX 3

void write_player(BunchWriter& out, uint32_t first_handle, const std::array<uint32_t, 4>& player) {
    for (size_t i = 0; i < player.size(); ++i) {
        if (player[i] == 0) continue;
        out.write_sip(first_handle + i);
        out.write_uint32(player[i]);
    }
}
}  // namespace

// Both classes are exported by the resource bags' builder, with the no-load flag set (flags 3, no checksum: docs/warehouse.md:115-116).
ExportEntry WarehouseComponentCodec::tab_class_export() {
    return ResourceStorageReplicationCodec::component_class_export(kTabClassGuid, kTabClassName, true);
}
ExportEntry WarehouseComponentCodec::chunk_class_export() {
    return ResourceStorageReplicationCodec::component_class_export(kChunkClassGuid, kChunkClassName, true);
}

uint8_t WarehouseComponentCodec::location_of(uint8_t area) {
    return area == kAreaFreehold ? kFreeholdResourceWarehouse : kResourceWarehouse;
}

AreaLists WarehouseComponentCodec::lists_for(uint8_t area) {
    using Lists = OwnerInfoCodec::WarehouseContainers;
    AreaLists row;
    if (area == kAreaNode) {
        row.resource = &Lists::resource;
        row.crates = &Lists::crates;
        row.items = &Lists::items;
        row.material_ids = &Lists::material_ids;
        row.crate_ids = &Lists::crate_ids;
    } else if (area == kAreaFreehold) {
        // INFERRED, the whole row; no capture holds an area-2 window. The tab goes in h67, the property the SDK gives the freehold's
        // material warehouse (client type layout), the type of h69, AND in h69 with the same component: the client's grid reads h67, but its
        // right-click Fill (protocol-ref) and the Claim's Fit (protocol-ref) read only h69 for resources (client protocol analysis, #216), and the component's
        // bIsMemberStorage (comp+0x313) stays 0, so the area record needs no equal CitizenNodeGuid. The chunks stay in h71, the only item list
        // OwnerInfo has (:56915-56924); h73 names {2, estate}, its element shape itself inferred (owner_info_codec.h). Config 9 has
        // no crate bit (client type layout), so the area has no crate list and no h74.
        row.resource = &Lists::freehold_resource;
        row.resource_also = &Lists::resource;
        row.items = &Lists::items;
        row.material_ids = &Lists::material_ids;
    }
    return row;
}

BunchWriter WarehouseComponentCodec::tab_properties(const WarehouseTabComponent& c) {
    BunchWriter out;
    out.write_bit(0);
    out.write_sip(kItemLocationType);
    out.write_bits(location_of(c.area), kLocationBits);
    ResourceStorageReplicationCodec::write_stack_modifiers(out, c.modifiers);  // handle 4, between the location and the area; nothing when empty
    out.write_sip(kArea);
    out.write_bits(c.area, kAreaBits);
    if (c.node) { out.write_sip(kNode); out.write_uint64(static_cast<uint64_t>(c.node)); }
    write_player(out, kTabPlayer, c.player);
    if (c.index) { out.write_sip(kIndex); out.write_int32(c.index); }
    if (c.tab_record) { out.write_sip(kTabRecord); out.write_uint64(static_cast<uint64_t>(c.tab_record)); }
    if (c.specialized) { out.write_sip(kSpecialized); out.write_uint64(static_cast<uint64_t>(c.specialized)); }
    if (c.crates) { out.write_sip(kStorageType); out.write_bits(1, kStorageTypeBits); }  // EResourceStorageType::Crates
    if (c.read_only) { out.write_sip(kReadOnly); out.write_bit(1); }
    if (c.member) { out.write_sip(kMemberStorage); out.write_bit(1); }
    out.write_sip(0);
    return out;
}

BunchWriter WarehouseComponentCodec::chunk_properties(const NodeChunkComponent& c) {
    BunchWriter out;
    out.write_bit(0);
    out.write_sip(kItemLocationType);
    out.write_bits(kItemWarehouse, kLocationBits);
    write_player(out, kChunkPlayer, c.player);
    if (c.chunk_record) { out.write_sip(kChunkRecord); out.write_uint64(static_cast<uint64_t>(c.chunk_record)); }
    out.write_sip(0);
    return out;
}

BunchWriter WarehouseComponentCodec::read_only_properties(bool read_only) {
    BunchWriter out;
    out.write_bit(0);
    out.write_sip(kReadOnly);
    out.write_bit(read_only);
    out.write_sip(0);
    return out;
}

BunchWriter WarehouseComponentCodec::tab_block(const FIntrepidNetworkGUID& guid, const WarehouseTabComponent& c) {
    BunchWriter out;
    append_dynamic_component_block(out, tab_properties(c), guid, {kTabClassGuid, 0, 0});
    return out;
}
BunchWriter WarehouseComponentCodec::chunk_block(const FIntrepidNetworkGUID& guid, const NodeChunkComponent& c) {
    BunchWriter out;
    append_dynamic_component_block(out, chunk_properties(c), guid, {kChunkClassGuid, 0, 0});
    return out;
}
BunchWriter WarehouseComponentCodec::read_only_block(const FIntrepidNetworkGUID& guid, bool read_only) {
    BunchWriter out;
    append_dynamic_component_block(out, read_only_properties(read_only), guid, {kTabClassGuid, 0, 0});
    return out;
}

}  // namespace aoc::protocol::emit
