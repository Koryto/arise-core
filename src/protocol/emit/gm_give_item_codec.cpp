// Holds the bodies moved out of gm_give_item_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/gm_give_item_codec.h"

#include <stdexcept>

namespace aoc::protocol::emit {

GiveItemRequest GmGiveItemCodec::decode(const uint8_t* data, size_t end, size_t& pos) {
    GiveItemRequest request;
    request.player_name = ChatMessageCodec::read_fstring(data, end, pos);
    request.item_name = ChatMessageCodec::read_fstring(data, end, pos);
    request.stack_count = read_uint32(data, end, pos);
    request.quality = read_uint32(data, end, pos);
    request.variation_name = ChatMessageCodec::read_fstring(data, end, pos);
    return request;
}

std::vector<uint8_t> GmGiveItemCodec::encode(const GiveItemRequest& request, size_t* bit_count) {
    BunchWriter out;
    ChatMessageCodec::write_fstring(out, request.player_name);
    ChatMessageCodec::write_fstring(out, request.item_name);
    out.write_int32(static_cast<int32_t>(request.stack_count));
    out.write_int32(static_cast<int32_t>(request.quality));
    ChatMessageCodec::write_fstring(out, request.variation_name);
    if (bit_count) *bit_count = out.bit_pos();
    return out.bytes();
}

uint32_t GmGiveItemCodec::read_uint32(const uint8_t* data, size_t end, size_t& pos) {
    if (pos + 32 > end) throw std::runtime_error("give-item request ends inside a number");
    const auto bytes = (end + 7) / 8;
    return static_cast<uint32_t>(ue5::read_bits(data, bytes, pos, 32));
}

}  // namespace aoc::protocol::emit
