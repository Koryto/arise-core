#include "features/enchanting/wire/enchanting_rpc_codec.h"

#include "protocol/emit/guid_hex.h"
#include "protocol/emit/rpc_parameters.h"

#include <array>
#include <limits>
#include <stdexcept>

namespace aoc::enchanting {
namespace {

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::GuidHex;
using aoc::protocol::emit::RpcParameterReader;
using aoc::protocol::emit::RpcParameterWriter;

bool zero_guid(const std::string& id) { return id.empty() || id == std::string(32, '0'); }

int32_t checked_int32(int64_t value) {
    if (value < std::numeric_limits<int32_t>::min() || value > std::numeric_limits<int32_t>::max())
        throw std::invalid_argument("Enchantment int32 out of range");
    return static_cast<int32_t>(value);
}

void write_guid(RpcParameterWriter& parameters, const std::string& id) {
    if (zero_guid(id)) parameters.skipped();
    else parameters.structure([&](BunchWriter& out) { GuidHex::write(out, id); });
}

std::string read_guid(RpcParameterReader& parameters) {
    if (!parameters.present()) return {};
    std::array<uint32_t, 4> words{};
    for (auto& word : words) word = static_cast<uint32_t>(parameters.leaf(32));
    return GuidHex::format(words);
}

}  // namespace

EnchantItemRequest EnchantingRpcCodec::decode_enchant_item(const uint8_t* data, size_t bit_count, size_t pos) {
    if (pos > bit_count) throw std::invalid_argument("ServerEnchantItem: invalid parameter range");
    RpcParameterReader parameters(data, bit_count, pos);
    EnchantItemRequest request;
    request.item_id = read_guid(parameters);
    request.scroll_id = read_guid(parameters);
    request.charm_id = read_guid(parameters);
    if (parameters.position() != bit_count) throw std::invalid_argument("ServerEnchantItem: extra parameter bits");
    return request;
}

BunchWriter EnchantingRpcCodec::open_enchantment_ui(const std::string& scroll_id) {
    BunchWriter out;
    RpcParameterWriter parameters(out);
    write_guid(parameters, scroll_id);
    return out;
}

BunchWriter EnchantingRpcCodec::update_item_enchantment(const ItemEnchantmentUpdate& update) {
    const auto slot = checked_int32(update.container_slot);
    const auto level = checked_int32(update.enchantment_level);
    BunchWriter out;
    RpcParameterWriter parameters(out);
    // A default struct leaves its single parameter unwritten.
    if (update.container.object_id == 0 && update.container.server_id == 0 && update.container.randomizer == 0 &&
        slot == 0 && zero_guid(update.item_id) && level == 0) {
        parameters.skipped();
    } else {
        parameters.structure([&](BunchWriter& leaves) {
            leaves.write_uint64(update.container.object_id);
            leaves.write_uint32(update.container.server_id);
            leaves.write_uint32(update.container.randomizer);
            leaves.write_int32(slot);
            GuidHex::write(leaves, update.item_id);
            leaves.write_int32(level);
        });
    }
    return out;
}

BunchWriter EnchantingRpcCodec::item_enchantment_status_result(
    const std::string& item_id, EnchantmentResult result, int64_t gain) {
    const auto wire_gain = checked_int32(gain);
    const auto wire_result = static_cast<uint8_t>(result);
    if (wire_result > static_cast<uint8_t>(EnchantmentResult::Success))
        throw std::invalid_argument("Invalid enchantment result");
    BunchWriter out;
    RpcParameterWriter parameters(out);
    write_guid(parameters, item_id);
    if (wire_result == 0) parameters.skipped();
    else parameters.structure([&](BunchWriter& leaves) { leaves.write_bits(wire_result, 3); });
    if (wire_gain == 0) parameters.skipped();
    else parameters.int32(wire_gain);
    return out;
}

}  // namespace aoc::enchanting
