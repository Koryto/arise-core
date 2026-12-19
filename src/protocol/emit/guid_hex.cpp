#include "protocol/emit/guid_hex.h"

#include "protocol/emit/character_guid_codec.h"

#include <cstdio>
#include <stdexcept>

namespace aoc::protocol::emit {

std::string GuidHex::format(const std::array<uint32_t, 4>& words) {
    if (!(words[0] | words[1] | words[2] | words[3])) return {};
    char text[33];
    for (size_t i = 0; i < words.size(); ++i) std::snprintf(text + i * 8, 9, "%08x", words[i]);
    return std::string(text, 32);
}

std::string GuidHex::format_upper(const std::array<uint32_t, 4>& words) {
    if (!(words[0] | words[1] | words[2] | words[3])) return {};
    char text[33];
    std::snprintf(text, sizeof text, "%08X%08X%08X%08X", words[0], words[1], words[2], words[3]);
    return std::string(text, 32);
}

void GuidHex::write(BunchWriter& out, const std::string& hex) {
    // CharacterGuidCodec::parse rejects the all-zero guid, so the zero text is handled here.
    if (hex.empty() || hex == std::string(32, '0')) {
        out.write_uint64(0);
        out.write_uint64(0);
        return;
    }
    const auto words = CharacterGuidCodec::parse(hex);
    if (!words) throw std::invalid_argument("Invalid GUID text");
    for (const auto word : *words) out.write_uint32(word);
}

}  // namespace aoc::protocol::emit
