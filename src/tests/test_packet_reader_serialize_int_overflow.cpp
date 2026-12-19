// The first captured pkt#78 bunch has a 27-bit header ending in a
// 13-bit BunchDataBits=1615 field (captured_pkt78_full_stream.h).
#include "net/captured/captured_pkt78_full_stream.h"
#include "protocol/wire/packet_parser.h"
#include "protocol/wire/ue5_primitives.h"

#undef NDEBUG
#include <cassert>
#include <cstddef>
#include <cstdint>

using aoc::protocol::wire::MAX_PKT_BITS;
using aoc::protocol::wire::PacketReader;

int main() {
    const auto* data = aoc::net::kCapturedPkt78FullStream;
    constexpr std::size_t bytes = aoc::net::kCapturedPkt78FullStreamBytes;
    constexpr std::size_t field_start = 14;
    constexpr std::size_t field_end = 27;

    // The captured field fits exactly, including its adaptive 13-bit length.
    PacketReader complete(data, bytes, field_end);
    complete.set_pos(field_start);
    assert(complete.read_serialize_int(MAX_PKT_BITS) == 1615);
    assert(complete.pos() == field_end);
    assert(!complete.overflowed());

    std::uint8_t encoded[2] = {};
    std::size_t encoded_bits = 0;
    ue5::write_serialize_int(encoded, sizeof encoded, encoded_bits, 1615, MAX_PKT_BITS);
    assert(encoded_bits == field_end - field_start);
    PacketReader original(data, bytes, field_end);
    original.set_pos(field_start);
    PacketReader round_trip(encoded, sizeof encoded, encoded_bits);
    for (std::size_t i = 0; i < encoded_bits; ++i)
        assert(original.read_bit() == round_trip.read_bit());

    // Only the first field bit is effective; later bytes still exist in data.
    PacketReader truncated(data, bytes, field_start + 1);
    truncated.set_pos(field_start);
    assert(truncated.read_serialize_int(MAX_PKT_BITS) == 0);
    assert(truncated.pos() == field_start);
    assert(truncated.remaining_bits() == 1);
    assert(truncated.overflowed());
}
