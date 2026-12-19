// ============================================================================
//  protocol/emit/replayout/encoders/fstring_codec.cpp
//
//  FString encoder + decoder -- see .h for wire format spec.
// ============================================================================
#include "protocol/emit/replayout/encoders/fstring_codec.h"

#include "protocol/emit/chat_message_codec.h"

#include "spdlog/spdlog.h"

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>

namespace aoc { namespace protocol { namespace emit { namespace replayout {

PropertyValue decode_fstring(::aoc::protocol::wire::PacketReader& reader) {
    if (reader.overflowed()) return PropertyValue{};
    size_t end = reader.pos();
    std::string text;
    try {
        text = ::aoc::protocol::emit::ChatMessageCodec::read_fstring(
            reader.data(), reader.effective_bits(), end);
    } catch (const std::invalid_argument& error) {
        spdlog::warn("[replayout/decode_fstring] {}", error.what());
        // Nothing after a string that could not be followed can be trusted:
        // leave the reader overflowed, which is what stops decode_farray from
        // pushing one Unknown per remaining element and what tells a caller
        // not to read the next property out of these bits.
        reader.set_pos(reader.effective_bits());
        (void)reader.read_bits(1);
        return PropertyValue{};
    }
    reader.set_pos(end);
    return PropertyValue::make_string(std::move(text));
}

bool encode_fstring(const PropertyValue& value, BunchWriter& writer) {
    const auto* str = std::get_if<std::string>(&value.payload);
    if (!str) {
        spdlog::error("[replayout/encode_fstring] PropertyValue payload is not a string");
        return false;
    }
    ::aoc::protocol::emit::ChatMessageCodec::write_fstring(writer, *str);
    return true;
}

}}}} // namespace aoc::protocol::emit::replayout
