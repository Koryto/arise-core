#pragma once
#include "protocol/emit/bunch_writer.h"
#include <array>
#include <charconv>
#include <optional>
#include <string_view>

namespace aoc::protocol::emit {
// FGuid's 32-digit representation consists of four hexadecimal uint32 words.
// It is not a UUID wire payload: each word is written little-endian on the wire.
class CharacterGuidCodec {
public:
    static std::optional<std::array<uint32_t, 4>> parse(std::string_view id);
    static void append_properties(BunchWriter& out, std::string_view id);
};
}