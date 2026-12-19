// Holds the bodies moved out of character_guid_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/character_guid_codec.h"

#include <charconv>

namespace aoc::protocol::emit {

std::optional<std::array<uint32_t, 4>> CharacterGuidCodec::parse(std::string_view id) {
    if (id.size() != 32) return std::nullopt;
    std::array<uint32_t, 4> words{};
    for (size_t i = 0; i < words.size(); ++i) {
        const auto first = id.data() + i * 8;
        const auto [end, error] = std::from_chars(first, first + 8, words[i], 16);
        if (error != std::errc{} || end != first + 8) return std::nullopt;
    }
    if (!(words[0] | words[1] | words[2] | words[3])) return std::nullopt;
    return words;
}

void CharacterGuidCodec::append_properties(BunchWriter& out, std::string_view id) {
    const auto words = parse(id);
    // Legacy/test identities may not be FGuid strings. Never overwrite
    // a receiver identity with an invalid or fabricated zero GUID.
    if (!words) return;
    for (size_t i = 0; i < words->size(); ++i) {
        // PlayerInfo flattened CharacterGuid.A/B/C/D: handles 3 through 6.
        out.write_sip(static_cast<uint32_t>(3 + i));
        out.write_uint32((*words)[i]);
    }
}

}  // namespace aoc::protocol::emit
