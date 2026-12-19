// How fast the client's game clock runs (protocol/emit/game_time_codec.h, docs/time-of-day.md).
#include "protocol/emit/game_time_codec.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cmath>
#include <cstring>
#include <iostream>
#include <stdexcept>

using aoc::protocol::emit::GameTimeCodec;

static bool bit_at(const uint8_t* data, size_t bit) { return data[bit / 8] >> (bit % 8) & 1; }

static float float_at(const uint8_t* data, size_t len, size_t& at) {
    const auto raw = static_cast<uint32_t>(ue5::read_bits(data, len, at, 32));
    float value = 0;
    std::memcpy(&value, &raw, sizeof(value));
    return value;
}

int main() {
    assert(GameTimeCodec::kGameTimeScalarHandle == 28);
    assert(GameTimeCodec::kNightScalarHandle == 29);

    // Retail's open: 28 = 6.0 and nothing else.
    {
        const auto block = GameTimeCodec::scalars(6.0f, std::nullopt);
        const auto* data = block.data();
        const auto len = block.bit_pos() / 8 + 1;
        size_t at = 0;
        assert(ue5::read_bits(data, len, at, 1) == 1);   // a rep layout
        assert(ue5::read_bits(data, len, at, 1) == 1);   // on the actor
        const auto payload = ue5::read_sip(data, len, at);
        assert(payload == 1 + 8 + 32 + 8);
        const auto start = at;
        assert(ue5::read_bits(data, len, at, 1) == 0);   // checksums disabled

        // Bit for bit, the fragment retail's GameState open carries after its world time: [sip 28][f32 0x40C00000]
        // (captures.zip unstuck_death_dying/aoc_tank_dying_20260203_172417.pcap pkt 2902), LSB first.
        static constexpr uint8_t kRetail[] = {0x38, 0x00, 0x00, 0xC0, 0x40};
        for (size_t bit = 0; bit < 40; ++bit) assert(bit_at(data, at + bit) == bit_at(kRetail, bit));

        assert(ue5::read_sip(data, len, at) == 28);
        assert(float_at(data, len, at) == 6.0f);
        assert(ue5::read_sip(data, len, at) == 0);       // end of the stream
        assert(at - start == payload);
        assert(at == block.bit_pos());
    }

    // Both, in ascending order: the freeze's 0.0 and a new night factor.
    {
        const auto block = GameTimeCodec::scalars(0.0f, 3.0f);
        const auto* data = block.data();
        const auto len = block.bit_pos() / 8 + 1;
        size_t at = 2;
        const auto payload = ue5::read_sip(data, len, at);
        assert(payload == 1 + 8 + 32 + 8 + 32 + 8);
        assert(ue5::read_bits(data, len, at, 1) == 0);
        assert(ue5::read_sip(data, len, at) == 28);
        assert(float_at(data, len, at) == 0.0f);
        assert(ue5::read_sip(data, len, at) == 29);
        assert(float_at(data, len, at) == 3.0f);
        assert(ue5::read_sip(data, len, at) == 0);
        assert(at == block.bit_pos());
    }

    // The night factor alone.
    {
        const auto block = GameTimeCodec::scalars(std::nullopt, 1.5f);
        const auto* data = block.data();
        const auto len = block.bit_pos() / 8 + 1;
        size_t at = 2;
        ue5::read_sip(data, len, at);
        assert(ue5::read_bits(data, len, at, 1) == 0);
        assert(ue5::read_sip(data, len, at) == 29);
        assert(float_at(data, len, at) == 1.5f);
        assert(ue5::read_sip(data, len, at) == 0);
    }

    // Nothing to carry, a negative scalar, a NaN: refused rather than sent.
    const auto refused = [](std::optional<float> scalar, std::optional<float> night) {
        try { GameTimeCodec::scalars(scalar, night); } catch (const std::invalid_argument&) { return true; }
        return false;
    };
    assert(refused(std::nullopt, std::nullopt));
    assert(refused(-1.0f, std::nullopt));
    assert(refused(std::nullopt, std::nanf("")));

    std::cout << "game time codec: handles " << GameTimeCodec::kGameTimeScalarHandle << " and "
              << GameTimeCodec::kNightScalarHandle << "\n";
    return 0;
}
