// The one property that makes an absolute time mean anything to the client.
#include "protocol/emit/world_clock_codec.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cmath>
#include <cstring>
#include <iostream>

using aoc::protocol::emit::WorldClockCodec;

int main() {
    // The value and the shape retail sends: 307936.559 seconds of server
    // uptime, in a block of exactly 81 bits.
    const double seconds = 307936.5590000004;
    const auto block = WorldClockCodec::world_time(seconds);
    assert(block.bit_pos() == 2 + 8 + 1 + 8 + 64 + 8);   // flags, size, stream

    const auto* data = block.data();
    const auto len = block.bit_pos() / 8 + 1;
    size_t at = 0;
    assert(ue5::read_bits(data, len, at, 1) == 1);   // a rep layout
    assert(ue5::read_bits(data, len, at, 1) == 1);   // on the actor
    const auto payload = ue5::read_sip(data, len, at);
    assert(payload == 81);                           // what the captures carry
    const auto start = at;
    assert(ue5::read_bits(data, len, at, 1) == 0);   // checksums disabled
    assert(ue5::read_sip(data, len, at) == WorldClockCodec::kWorldTimeHandle);
    assert(WorldClockCodec::kWorldTimeHandle == 23); // measured, not counted

    const auto raw = ue5::read_bits(data, len, at, 64);
    double read = 0;
    std::memcpy(&read, &raw, sizeof(read));
    assert(read == seconds);
    assert(ue5::read_sip(data, len, at) == 0);       // end of the stream
    assert(at - start == payload);
    assert(at == block.bit_pos());

    // A clock is a clock: two readings a second apart differ by a second, and
    // the block does not change size with the value.
    const auto later = WorldClockCodec::world_time(seconds + 1.0);
    assert(later.bit_pos() == block.bit_pos());
    assert(std::memcmp(later.data(), block.data(), len) != 0);

    std::cout << "world clock: handle " << WorldClockCodec::kWorldTimeHandle << ", "
              << block.bit_pos() << " bits, " << seconds << " s\n";
    return 0;
}
