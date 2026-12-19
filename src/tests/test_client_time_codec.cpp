// The clock the client reads an absolute time on (docs/cooldown-clock.md).
#include "protocol/emit/client_time_codec.h"
#undef NDEBUG
#include <cassert>
#include <cstring>
#include <iostream>

using aoc::protocol::emit::ClientTimeCodec;

// The values do not start on a byte: each sits behind the bit that says the
// parameter was written, so they are read out bit by bit.
static double double_at_bit(const uint8_t* data, size_t bit) {
    uint64_t bits = 0;
    for (size_t i = 0; i < 64; ++i)
        if (data[(bit + i) / 8] >> ((bit + i) % 8) & 1) bits |= uint64_t{1} << i;
    double value = 0;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}
static bool bit_at(const uint8_t* data, size_t bit) {
    return data[bit / 8] >> (bit % 8) & 1;
}

int main() {
    // The value a real capture states a cooldown on: `Fighter_Berserk` starts
    // at 14102264.824934365 on the game instance's clock, not on the game
    // state's world time. A clock this server sets has to be that kind of
    // number (src/tests/test_cooldown_codec.cpp holds the same capture).
    constexpr double kGame = 14102264.824934365;
    constexpr double kSynchronized = 14102264.824934365;

    const auto block = ClientTimeCodec::set_time(kGame, kSynchronized);
    // Two doubles, each behind its written bit: 1 + 64 twice. The bare 128
    // this first sent is what the client rejects with
    // `ReceivePropertiesForRPC - Mismatch read`.
    assert(block.bit_pos() == 130);
    assert(bit_at(block.data(), 0));
    assert(double_at_bit(block.data(), 1) == kGame);
    assert(bit_at(block.data(), 65));
    assert(double_at_bit(block.data(), 66) == kSynchronized);

    // Declaration order is the wire order, and the two are not interchangeable:
    // the first drives day and night, the second is what a cooldown is measured
    // against.
    const auto ordered = ClientTimeCodec::set_time(1.0, 2.0);
    assert(double_at_bit(ordered.data(), 1) == 1.0);
    assert(double_at_bit(ordered.data(), 66) == 2.0);

    // The client keeps the larger of the previous and the current value, so a
    // clock at zero would freeze it at whatever it already held rather than
    // setting it. Refuse rather than send a no-op.
    bool refused = false;
    try { ClientTimeCodec::set_time(0.0, kSynchronized); } catch (const std::invalid_argument&) { refused = true; }
    assert(refused);
    refused = false;
    try { ClientTimeCodec::set_time(kGame, -1.0); } catch (const std::invalid_argument&) { refused = true; }
    assert(refused);

    std::cout << "client time codec: " << block.bit_pos() << " bits, field "
              << ClientTimeCodec::kClientSetTimeField << "\n";
    return 0;
}
