// Holds the bodies moved out of owner_info_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/owner_info_codec.h"
#include "protocol/emit/component_block.h"
#include "protocol/emit/intrepid_netguid.h"
#include <cstdint>
#include <stdexcept>

namespace aoc::protocol::emit {

BunchWriter OwnerInfoCodec::resource_containers_properties(const ResourceContainers& containers) {
    BunchWriter out;
    out.write_bit(0);
    out.write_sip(kResourceContainers);
    out.write_uint16(static_cast<uint16_t>(kResourceBagSlots));
    for (size_t i = 0; i < containers.size(); ++i) {
        if (!containers[i]) continue;
        out.write_sip(static_cast<uint64_t>(i + 1));
        write_intrepid_guid(out, {*containers[i], 0, 0});
    }
    out.write_sip(0);
    out.write_sip(0);
    return out;
}

BunchWriter OwnerInfoCodec::warehouse_properties(const WarehouseContainers& lists) {
    BunchWriter out;
    out.write_bit(0);
    const auto write = [&](uint32_t handle, const std::optional<ContainerList>& list) {
        if (!list) return;
        out.write_sip(handle);
        out.write_uint16(list->size);
        for (const auto& [index, guid] : list->changed) {
            out.write_sip(index);
            write_intrepid_guid(out, guid);
        }
        out.write_sip(0);
    };
    write(kFreeholdResourceWarehouse, lists.freehold_resource);  // 67 before 69: handles go out in ascending order
    write(kNodeResourceWarehouse, lists.resource);
    write(kNodeCrateWarehouse, lists.crates);
    write(kNodeItemContainers, lists.items);
    if (lists.stabled_cache) {
        out.write_sip(kNodeStabledVehicleStorageCache);
        out.write_uint64(lists.stabled_cache->node);
        out.write_uint32(static_cast<uint32_t>(lists.stabled_cache->containers.size()));
        for (const auto& entry : lists.stabled_cache->containers) {
            for (const auto word : entry.vehicle) out.write_uint32(word);
            write_intrepid_guid(out, entry.container);
        }
    }
    const auto write_ids = [&](uint32_t handle, const std::optional<WarehouseIdList>& list) {
        if (!list) return;
        out.write_sip(handle);
        out.write_uint16(static_cast<uint16_t>(list->ids.size()));
        for (size_t i = 0; i < list->ids.size(); ++i) {
            out.write_sip(2 * i + 1);
            out.write_bits(list->ids[i].first, kWarehouseAreaBits);
            out.write_sip(2 * i + 2);
            out.write_uint64(static_cast<uint64_t>(list->ids[i].second));
        }
        out.write_sip(0);
    };
    write_ids(kWarehouseMaterialTabsByIds, lists.material_ids);
    write_ids(kWarehouseCrateTabsByIds, lists.crate_ids);
    out.write_sip(0);
    return out;
}

BunchWriter OwnerInfoCodec::stabled_cache_properties(uint64_t node, const std::vector<StabledContainer>& containers) {
    WarehouseContainers lists;
    lists.stabled_cache = StabledCache{node, containers};
    return warehouse_properties(lists);
}

BunchWriter OwnerInfoCodec::known_recipes_properties(const std::vector<uint64_t>& recipes) {
    if (recipes.size() > UINT16_MAX) throw std::invalid_argument("more known recipes than the u16 array size holds");
    BunchWriter out;
    out.write_bit(0);
    out.write_sip(kPlayerKnownRecipeIds);
    out.write_uint16(static_cast<uint16_t>(recipes.size()));
    for (size_t i = 0; i < recipes.size(); ++i) {
        out.write_sip(i + 1);
        out.write_uint64(recipes[i]);
    }
    out.write_sip(0);  // end of the array
    out.write_sip(0);  // end of the stream
    return out;
}

BunchWriter OwnerInfoCodec::known_recipes_block(uint64_t owner_info_guid, const std::vector<uint64_t>& recipes) {
    return subobject_block(owner_info_guid, known_recipes_properties(recipes));
}

BunchWriter OwnerInfoCodec::member_status_properties(MemberStatus status) {
    BunchWriter out;
    out.write_bit(0);
    out.write_sip(kMemberStatus);
    out.write_bits(static_cast<uint64_t>(status), kMemberStatusBits);
    out.write_sip(0);
    return out;
}

BunchWriter OwnerInfoCodec::member_status_block(uint64_t owner_info_guid, MemberStatus status) {
    return subobject_block(owner_info_guid, member_status_properties(status));
}

BunchWriter OwnerInfoCodec::weapon_skill_line_properties(uint64_t record_id, uint64_t type_id) {
    BunchWriter out;
    out.write_bit(0);
    out.write_sip(kWeaponSkillLineGuid);
    out.write_uint64(record_id);
    out.write_sip(kWeaponSkillLineType);
    out.write_uint64(type_id);
    out.write_sip(kWeaponSkillLineName);
    out.write_bit(1); out.write_sip(0); // FName NAME_None
    out.write_sip(0);
    return out;
}

BunchWriter OwnerInfoCodec::weapon_skill_line_block(uint64_t owner_info_guid, uint64_t record_id, uint64_t type_id) {
    return subobject_block(owner_info_guid, weapon_skill_line_properties(record_id, type_id));
}

BunchWriter OwnerInfoCodec::node_roles_properties(std::optional<int64_t> mayor, std::optional<int64_t> citizen) {
    BunchWriter out;
    out.write_bit(0);
    if (mayor) { out.write_sip(kMayorNode); out.write_uint64(static_cast<uint64_t>(*mayor)); }
    if (citizen) { out.write_sip(kCitizenNodeGuid); out.write_uint64(static_cast<uint64_t>(*citizen)); }
    out.write_sip(0);
    return out;
}

BunchWriter OwnerInfoCodec::node_roles_block(uint64_t owner_info_guid, std::optional<int64_t> mayor, std::optional<int64_t> citizen) {
    return subobject_block(owner_info_guid, node_roles_properties(mayor, citizen));
}

BunchWriter OwnerInfoCodec::citizenship_properties(int64_t citizen_node, std::optional<int64_t> cooldown_end) {
    BunchWriter out;
    out.write_bit(0);
    out.write_sip(kCitizenNodeGuid);
    out.write_uint64(static_cast<uint64_t>(citizen_node));
    out.write_sip(kCharactersNodeData);
    out.write_uint16(1);
    out.write_sip(kCharacterNodeDataCitizenLeaf);
    out.write_uint64(static_cast<uint64_t>(citizen_node));
    out.write_sip(0);  // end of the element
    if (cooldown_end) {
        out.write_sip(kCitizenCooldownEndDate);
        out.write_uint64(static_cast<uint64_t>(*cooldown_end));
    }
    out.write_sip(0);
    return out;
}

BunchWriter OwnerInfoCodec::citizenship_block(uint64_t owner_info_guid, int64_t citizen_node,
                                              std::optional<int64_t> cooldown_end) {
    return subobject_block(owner_info_guid, citizenship_properties(citizen_node, cooldown_end));
}

BunchWriter OwnerInfoCodec::currencies_fields(uint32_t array_key, uint32_t base_key,
                                              const std::vector<std::pair<int64_t, uint64_t>>& entries) {
    BunchWriter delta;
    delta.write_bit(1); // delta struct support, as guid_bool_map_codec.h:write_guid_bool_map
    delta.write_uint32(array_key);
    delta.write_uint32(base_key);
    delta.write_uint32(0); // NumDeleted
    delta.write_uint32(static_cast<uint32_t>(entries.size()));
    uint32_t rep_id = 1;
    for (const auto& [key, value] : entries) {
        delta.write_uint32(rep_id++);
        delta.write_uint64(value);
        delta.write_uint64(static_cast<uint64_t>(key));
    }
    BunchWriter fields;
    fields.write_serialize_int(kCurrencies, kCurrenciesMax);
    fields.write_sip(delta.bit_pos());
    fields.write_bit_range(delta.data(), 0, delta.bit_pos());
    return fields;
}

BunchWriter OwnerInfoCodec::currencies_block(uint64_t owner_info_guid, uint32_t array_key, uint32_t base_key,
                                             const std::vector<std::pair<int64_t, uint64_t>>& entries) {
    if (!owner_info_guid) throw std::invalid_argument("OwnerInfo GUID must be set");
    BunchWriter out;
    append_component_block(out, currencies_fields(array_key, base_key, entries), owner_info_guid, /*rep_layout=*/false);
    return out;
}

BunchWriter OwnerInfoCodec::resource_containers_block(uint64_t owner_info_guid, const ResourceContainers& containers) {
    return subobject_block(owner_info_guid, resource_containers_properties(containers));
}

BunchWriter OwnerInfoCodec::subobject_block(uint64_t owner_info_guid, const BunchWriter& properties) {
    if (!owner_info_guid) throw std::invalid_argument("OwnerInfo GUID must be set");
    return write_subobject_rep_layout_block({owner_info_guid, 0, 0}, properties);
}

}  // namespace aoc::protocol::emit
