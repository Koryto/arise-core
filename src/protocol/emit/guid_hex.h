#pragma once
// An FGuid as the four little-endian u32 words it travels in, and as the 32 lowercase hex characters the
// server keeps it in (CharacterGuidCodec's form). One rule for the zero guid everywhere: zero <-> "".
#include "protocol/emit/bunch_writer.h"

#include <array>
#include <cstdint>
#include <string>

namespace aoc::protocol::emit {

class GuidHex {
public:
    /// The 32-hex text of `words`; the all-zero guid is "".
    static std::string format(const std::array<uint32_t, 4>& words);
    /// The same text upper-case, as the client writes an FGuid (Character Select's item_guid, a guild storage
    /// item's Guid); the all-zero guid is "" here too.
    static std::string format_upper(const std::array<uint32_t, 4>& words);
    /// Writes 4 words: "" (or an all-zero text) writes the zero guid. Throws std::invalid_argument on
    /// anything else that is not 32 hex characters.
    static void write(BunchWriter& out, const std::string& hex);
};

}  // namespace aoc::protocol::emit
