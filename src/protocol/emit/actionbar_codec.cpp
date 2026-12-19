#include "protocol/emit/actionbar_codec.h"

namespace aoc::protocol::emit {

std::vector<ActionbarSlot> ActionbarCodec::decode_slots(const uint8_t* data, size_t bit_count, size_t pos) {
    RpcParameterReader in(data, bit_count, pos);
    const auto count = in.array_count();
    if (!count) return {};
    if (*count > kMaxSlots || in.position() > bit_count ||
        *count > (bit_count - in.position()) / kSlotBits)
        throw std::invalid_argument("Invalid action bar slot array");
    std::vector<ActionbarSlot> slots;
    slots.reserve(*count);
    for (uint16_t i = 0; i < *count; ++i) {
        ActionbarSlot slot;
        slot.bank = static_cast<int32_t>(in.leaf(32));
        slot.slot = static_cast<int32_t>(in.leaf(32));
        read_use_data(in, slot);
        slots.push_back(slot);
    }
    return slots;
}

} // namespace aoc::protocol::emit
