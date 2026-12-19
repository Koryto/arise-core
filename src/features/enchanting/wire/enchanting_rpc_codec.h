#pragma once
// AAoCPlayerController's enchanting RPC parameters (docs/enchanting.md section 2).
// These four layouts are SDK-derived; no enchanting RPC is captured.
#include "features/enchanting/data/enchanting_catalog.h"  // EnchantmentResult
#include "protocol/emit/active_ability_codec.h"           // ObjectReference
#include "protocol/emit/bunch_writer.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace aoc::enchanting {

struct EnchantItemRequest {
    std::string item_id;
    std::string scroll_id;
    std::string charm_id;  // GuidHex's empty string represents the zero guid.

    bool has_charm() const { return !charm_id.empty(); }
};

struct ItemEnchantmentUpdate {
    aoc::protocol::emit::ObjectReference container;
    int64_t container_slot = 0;
    std::string item_id;
    int64_t enchantment_level = 0;
};

class EnchantingRpcCodec {
public:
    static constexpr uint32_t kServerEnchantItem = 502;               // ServerEnchantItem
    static constexpr uint32_t kClientOpenEnchantmentUI = 196;         // ClientOpenEnchantmentUI
    static constexpr uint32_t kClientUpdateItemEnchantment = 303;     // ClientUpdateItemEnchantment
    static constexpr uint32_t kClientItemEnchantmentStatusResult = 176; // ClientItemEnchantmentStatusResult

    // 502: BackpackEquipmentGuid, EnchantmentScrollGuid, EnchantmentCharmGuid.
    // bit_count is the absolute end of the parameter block, as for RpcParameterReader.
    static EnchantItemRequest decode_enchant_item(const uint8_t* data, size_t bit_count, size_t pos = 0);

    // 196: EnchantmentScrollGuid.
    static aoc::protocol::emit::BunchWriter open_enchantment_ui(const std::string& scroll_id);
    // 303: ItemEnchantmentUpdate, one flattened FItemEnchantmentUpdate.
    static aoc::protocol::emit::BunchWriter update_item_enchantment(const ItemEnchantmentUpdate& update);
    // 176: ItemGuid, EnchantmentResult, EnchantmentGain.
    static aoc::protocol::emit::BunchWriter item_enchantment_status_result(
        const std::string& item_id, EnchantmentResult result, int64_t gain);
};

}  // namespace aoc::enchanting
