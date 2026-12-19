#pragma once
// AAoCPlayerController::ClientUpdateItemDurability(const FItemDurabilityUpdate&) -- controller field 302
// (net/rpc/net_function_table.inc: AAoCPlayerController base 117 + 185), S>C reliable.
//
//   FItemDurabilityUpdate { TWeakObjectPtr<UItemStorageComponent> TargetContainer;
//                           TArray<FItemDurabilityData> ItemDurabilityData; }
//   FItemDurabilityData   { FGuid ItemGuid; int32 Slot; float Durability; }
//   (client type layout, FItemDurabilityUpdate / FItemDurabilityData)
//
// One struct parameter, flattened the way every RPC parameter is (protocol/emit/rpc_parameters.h): its written
// bit, the container as a 128-bit object reference (ObjectId 64, ServerId 32, Randomizer 32), the array's raw
// u16 count, then per element the FGuid's four words, the slot and the durability. 337 bits for one element --
// bit for bit against the four captured_fishing_durability_302_* fixtures (an AFK fishing cast wears the rod
// down by one, retail's tank/lvl39/coa captures) in test_fishing_wire, and the boats lane's Rowboat 302
// (design generator) has the same shape. docs/fishing.md "Durability".
#include "protocol/emit/active_ability_codec.h"   // ObjectReference
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/rpc_parameters.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace aoc::protocol::emit {

struct ItemDurability {
    std::array<uint32_t, 4> item_guid{};   // the item instance: CharacterGuidCodec::parse(item.id)
    int32_t slot = 0;                      // the equip slot (35 FishingRod) or the container slot
    float durability = 0.0f;               // the new value, not the loss
    bool operator==(const ItemDurability&) const = default;
};

class ItemDurabilityCodec {
public:
    static constexpr const char* kFunction = "ClientUpdateItemDurability";
    static constexpr uint32_t kField = 302;   // held against NetFunctionTable in test_fishing_wire
    static constexpr size_t kOneItemBits = 1 + 128 + 16 + 128 + 32 + 32;   // 337

    static BunchWriter parameters(const ObjectReference& container, const std::vector<ItemDurability>& items) {
        if (items.size() > 0xFFFF) throw std::invalid_argument("Too many durability entries");
        BunchWriter out;
        RpcParameterWriter(out).structure([&](BunchWriter& w) {
            w.write_uint64(container.object_id);
            w.write_uint32(container.server_id);
            w.write_uint32(container.randomizer);
            w.write_uint16(static_cast<uint16_t>(items.size()));
            for (const auto& item : items) {
                for (const auto word : item.item_guid) w.write_uint32(word);
                w.write_int32(item.slot);
                w.write_float(item.durability);
            }
        });
        return out;
    }

    struct Decoded {
        ObjectReference container;
        std::vector<ItemDurability> items;
    };
    // Reads what `parameters` writes, from bit `pos` of `data` up to bit `bit_count` (an absolute end, as
    // RpcParameterReader takes it). Throws on a short payload or a parameter that was not written.
    static Decoded decode(const uint8_t* data, size_t bit_count, size_t pos = 0) {
        RpcParameterReader r(data, bit_count, pos);
        if (!r.present()) throw std::invalid_argument("ClientUpdateItemDurability: parameter not written");
        Decoded out;
        out.container.object_id = r.leaf(64);
        out.container.server_id = static_cast<uint32_t>(r.leaf(32));
        out.container.randomizer = static_cast<uint32_t>(r.leaf(32));
        const auto n = static_cast<size_t>(r.leaf(16));
        for (size_t i = 0; i < n; ++i) {
            ItemDurability item;
            for (auto& word : item.item_guid) word = static_cast<uint32_t>(r.leaf(32));
            item.slot = static_cast<int32_t>(static_cast<uint32_t>(r.leaf(32)));
            const auto bits = static_cast<uint32_t>(r.leaf(32));
            std::memcpy(&item.durability, &bits, sizeof bits);
            out.items.push_back(item);
        }
        return out;
    }
};

}  // namespace aoc::protocol::emit
