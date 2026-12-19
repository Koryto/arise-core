// Holds the bodies moved out of item_activation_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/item_activation_codec.h"

#include <cstdio>
#include <stdexcept>

namespace aoc::protocol::emit {

ItemActivationWire ItemActivationCodec::decode(const uint8_t* data, size_t bit_count, size_t& pos) {
    const size_t bytes = (bit_count + 7) / 8;
    auto bits = [&](int n) {
        if (pos + static_cast<size_t>(n) > bit_count) throw std::invalid_argument("Item activation truncated");
        return ue5::read_bits(data, bytes, pos, n);
    };
    ItemActivationWire request;
    // RPC parameters: each non-bool parameter is prefixed by a "sent" bit;
    // an unsent parameter keeps its zero default.
    if (bits(1)) request.storage = static_cast<uint8_t>(bits(kLocationBits));
    if (bits(1)) request.slot = static_cast<int32_t>(bits(32));
    if (bits(1)) {
        char text[33];
        for (int i = 0; i < 4; ++i) std::snprintf(text + i * 8, 9, "%08x", static_cast<uint32_t>(bits(32)));
        request.expected_item.assign(text, 32);
    }
    request.requested_equip_slot = 0;
    if (bits(1)) request.requested_equip_slot = static_cast<int32_t>(bits(32));
    return request;
}

}  // namespace aoc::protocol::emit
