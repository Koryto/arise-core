// Holds the bodies moved out of respawn_choices_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/respawn_choices_codec.h"

#include <stdexcept>

namespace aoc::protocol::emit {

BunchWriter RespawnChoicesCodec::parameters(const Choices& choices) {
        if (choices.closest.size() > 0xFFFF) throw std::invalid_argument("too many respawn choices");
        BunchWriter out;
        // `SendPropertiesForRPC` compares the whole struct with its default
        // and writes only the bit when they are the same.
        if (choices.empty()) {
            out.write_bit(0);
            return out;
        }
        RpcParameterWriter(out).structure([&](BunchWriter& leaves) {
            leaves.write_uint16(static_cast<uint16_t>(choices.closest.size()));
            for (const auto id : choices.closest) leaves.write_uint64(id);
            leaves.write_uint64(choices.home);
            leaves.write_uint64(choices.selection);
            leaves.write_bit(choices.previous_choice_invalid);
            leaves.write_bit(choices.home_attune_on_cooldown);
        });
        return out;
}

std::optional<RespawnChoicesCodec::Choices> RespawnChoicesCodec::read(const uint8_t* data, size_t position, uint64_t bits) {
        try {
            RpcParameterReader in(data, position + static_cast<size_t>(bits), position);
            Choices out;
            if (!in.present()) return out;
            const auto count = in.leaf(16);
            for (uint64_t i = 0; i < count; ++i) out.closest.push_back(in.leaf(64));
            out.home = in.leaf(64);
            out.selection = in.leaf(64);
            out.previous_choice_invalid = in.leaf(1) != 0;
            out.home_attune_on_cooldown = in.leaf(1) != 0;
            return out;
        } catch (const std::exception&) {
            return std::nullopt;
        }
}

BunchWriter RespawnChoicesCodec::choice_parameters(uint64_t choice) {
        BunchWriter out;
        if (!choice) out.write_bit(0);
        else RpcParameterWriter(out).int64(choice);
        return out;
}

std::optional<uint64_t> RespawnChoicesCodec::read_choice(const uint8_t* data, size_t position, uint64_t bits) {
        try {
            RpcParameterReader in(data, position + static_cast<size_t>(bits), position);
            return in.int64();
        } catch (const std::exception&) {
            return std::nullopt;
        }
}

}  // namespace aoc::protocol::emit
