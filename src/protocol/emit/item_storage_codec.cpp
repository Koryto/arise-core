// Holds the bodies moved out of item_storage_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/item_storage_codec.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>

namespace aoc::protocol::emit {

BunchWriter ItemStorageCodec::parameters(const FIntrepidNetworkGUID& target,
                                         const PlainStorageWireState& storage,
                                         VectorFormat vectors) {
        if (!target.is_valid() || !storage.capacity)
            throw std::invalid_argument("Missing storage target or capacity");
        if (storage.container_name.size()>128 ||
            std::any_of(storage.container_name.begin(),storage.container_name.end(),
                [](unsigned char c){return c<32 || c>126;}))
            throw std::invalid_argument("Unsupported storage container name");
        std::set<std::string> ids;
        for (const auto& [slot,item] : storage.occupied_slots) {
            if (slot>=storage.capacity || !ids.insert(item.instance.id).second)
                throw std::invalid_argument("Invalid or duplicate storage item");
            // Validate before producing the message. No partial snapshot escapes.
            (void)ItemInstanceCodec::encode_plain(item);
        }
        BunchWriter out;
        out.write_bit(1);write_intrepid_guid(out,target); // TargetStorage parameter.
        out.write_bit(1); // NewStorageData parameter; flattened struct follows.
        if (storage.container_name.empty()) out.write_uint32(0);
        else out.write_fstring_ansi(storage.container_name);
        out.write_uint32(0);out.write_uint32(storage.capacity); // Weight / MaximumItems.
        out.write_bit(0); // bLootFountainOnDeath.
        out.write_uint32(0);out.write_uint32(0); // Drop percentages.
        const int coordinate_bits=vectors==VectorFormat::Float64?64:32;
        for (int i=0;i<6;++i) out.write_bits(0,coordinate_bits); // Impulses.
        out.write_bit(0); // bRandomizeAngular.
        // Standard RPC dynamic arrays use raw uint16 counts (protocol-ref),
        // unlike the raw uint32 arrays inside ItemInstance's native serializer.
        out.write_uint16(storage.capacity);
        for (uint32_t slot=0;slot<storage.capacity;++slot) {
            const auto found=storage.occupied_slots.find(slot);
            const auto item=found==storage.occupied_slots.end()
                ?ItemInstanceCodec::empty():ItemInstanceCodec::encode_plain(found->second);
            out.write_bit_range(item.data(),0,item.bit_pos());
            out.write_uint32(storage.empty_slot_index_zero && found==storage.occupied_slots.end() ? 0 : slot);
            out.write_uint64(0);out.write_uint64(0); // TransactionIDLock.
            const auto own = storage.slot_loot_permission.find(slot);
            const auto* permission = own != storage.slot_loot_permission.end() ? &own->second
                                   : storage.loot_permission ? &*storage.loot_permission : nullptr;
            if (permission) {
                out.write_bit(1); out.write_uint16(1);
                for (const auto word : *permission) out.write_uint32(word);
            } else {
                out.write_bit(0); out.write_uint16(0); // Loot check and permission array.
            }
        }
        out.write_bit(storage.client_retrieve_only ? 1 : 0); // bClientRetrieveOnly.
        write_coordinate(out,storage.dimension.width,vectors); // Dimension: the grid of a
        write_coordinate(out,storage.dimension.height,vectors); // resource bag, else zero.
        // OverrideMatrix: TArray<FTetrisColumn{TArray<int32> Column}>, RPC arrays
        // with uint16 counts. ItemSlotLookupByGuid is RepSkip.
        if (storage.override_matrix.size()>64) throw std::invalid_argument("Bag matrix too large");
        out.write_uint16(static_cast<uint16_t>(storage.override_matrix.size()));
        for (const auto& column:storage.override_matrix) {
            if (column.size()>64) throw std::invalid_argument("Bag matrix column too large");
            out.write_uint16(static_cast<uint16_t>(column.size()));
            for (const auto cell:column) out.write_int32(cell);
        }
        return out;
}

BunchWriter ItemStorageCodec::storage_payload(const FIntrepidNetworkGUID& loot_actor,
                                             const PlainStorageWireState& storage,
                                             VectorFormat vectors,
                                             const FLootAllocationMethods& methods) {
        auto out = parameters(loot_actor, storage, vectors);
        out.write_bit(1); // send LootAllocationMethods
        out.write_bits(methods.default_method, 2);
        for (const auto method : methods.rarity_method) out.write_bits(method, 3);
        return out;
}

void ItemStorageCodec::write_coordinate(BunchWriter& out,double value,VectorFormat vectors) {
        if (!std::isfinite(value) || value<0) throw std::invalid_argument("Invalid storage dimension");
        if (vectors==VectorFormat::Float64) out.write_double(value);
        else out.write_float(static_cast<float>(value));
}

}  // namespace aoc::protocol::emit
