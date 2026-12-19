// Holds the bodies moved out of active_target_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/active_target_codec.h"

#include "protocol/wire/ue5_primitives.h"

namespace aoc::protocol::emit {

std::optional<FIntrepidNetworkGUID> ActiveTargetCodec::decode(const uint8_t* data, size_t data_len,
                                                              size_t payload_start, size_t payload_bits) {
    namespace ue5 = aoc::protocol::wire;
    if (payload_bits < 1) return std::nullopt;
    if (!ue5::read_bits_at(data, data_len, payload_start, 1)) return std::nullopt; // not sent: cleared
    if (payload_bits < 1 + 128) return std::nullopt;
    FIntrepidNetworkGUID target;
    target.ObjectId = ue5::read_bits_at(data, data_len, payload_start + 1, 64);
    target.ServerId = static_cast<uint32_t>(ue5::read_bits_at(data, data_len, payload_start + 65, 32));
    target.Randomizer = static_cast<uint32_t>(ue5::read_bits_at(data, data_len, payload_start + 97, 32));
    return target.ObjectId ? std::optional(target) : std::nullopt;
}

ActiveTargetCall ActiveTargetCodec::decode_call(const uint8_t* data, size_t data_len,
                                                size_t payload_start, size_t payload_bits) {
    namespace ue5 = aoc::protocol::wire;
    ActiveTargetCall call;
    call.target = decode(data, data_len, payload_start, payload_bits);
    // [1 sent] then the 128-bit reference when sent; then [1 written][3 enum].
    const bool sent = payload_bits >= 1 && ue5::read_bits_at(data, data_len, payload_start, 1);
    constexpr size_t kReferenceBits = 128, kSlotBits = 1 + 3;
    // Only a payload too short for the reference has no slot to read; a full reference naming
    // ObjectId 0 decodes to no target but still carries its slot.
    if (sent && payload_bits < 1 + kReferenceBits) return call;
    const size_t slot_offset = 1 + (sent ? kReferenceBits : 0);
    if (payload_bits < slot_offset + kSlotBits) return call;
    if (!ue5::read_bits_at(data, data_len, payload_start + slot_offset, 1)) return call;
    if (ue5::read_bits_at(data, data_len, payload_start + slot_offset + 1, 3)
        == static_cast<uint64_t>(ActiveTargetSlot::Defensive))
        call.slot = ActiveTargetSlot::Defensive;
    return call;
}

}  // namespace aoc::protocol::emit
