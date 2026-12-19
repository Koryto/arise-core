#pragma once
// A bounds-checked bit reader for the guild codecs: every read past `bit_count` throws std::invalid_argument, which the codecs' public
// readers turn into nullopt. Reads in the order the writers write (LSB-first, protocol/wire/ue5_primitives.h).
#include "features/guilds/data/guild_types.h"
#include "protocol/emit/chat_message_codec.h"
#include "protocol/wire/ue5_primitives.h"

#include <cstdint>
#include <stdexcept>
#include <string>

namespace aoc::protocol::emit {

struct GuildCursor {
    const uint8_t* data;
    size_t bit_count;
    size_t& pos;

    uint64_t bits(int n) {
        if (pos + static_cast<size_t>(n) > bit_count) throw std::invalid_argument("guild wire truncated");
        return ue5::read_bits(data, (bit_count + 7) / 8, pos, n);
    }
    bool bit() { return bits(1) != 0; }
    /// An RPC parameter's "was written" bit (rpc_parameters.h).
    bool present() { return bit(); }
    std::string fstring() { return ChatMessageCodec::read_fstring(data, bit_count, pos); }
    aoc::guilds::Guid guid() {
        aoc::guilds::Guid g;
        for (auto& word : g) word = static_cast<uint32_t>(bits(32));
        return g;
    }
    aoc::guilds::DesignId design_id() {
        aoc::guilds::DesignId id;
        id.guid = bits(64);
        id.type_id = bits(64);
        return id;
    }
    /// An element count that the bits left could hold at all, so a hostile count cannot reserve gigabytes.
    size_t count(uint64_t value, size_t min_element_bits) {
        if (value * min_element_bits > bit_count - pos) throw std::invalid_argument("guild array too long");
        return static_cast<size_t>(value);
    }
    size_t count32(size_t min_element_bits) { return count(bits(32), min_element_bits); }
    uint64_t sip() {
        const auto value = ue5::read_sip(data, (bit_count + 7) / 8, pos);
        if (pos > bit_count) throw std::invalid_argument("guild wire truncated");
        return value;
    }
};

}  // namespace aoc::protocol::emit
