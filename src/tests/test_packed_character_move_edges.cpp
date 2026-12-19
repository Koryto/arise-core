// Synthetic moves that land exactly on the reader's stated limits: the 40-bit vector
// width ceiling, the scale flag that an odd width must not trip, the 1000000 timestamp
// bound, and the rule that a refused vector refuses the whole record rather than
// returning the half-decoded move.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "protocol/wire/packed_character_move.h"
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <optional>
#include <vector>

namespace {

// Bits are consumed LSB-first inside each byte, exactly as Reader::bits does.
struct Bits {
    std::vector<uint8_t> bytes;
    size_t n = 0;
    void put(uint64_t value, unsigned count) {
        for (unsigned i = 0; i < count; ++i) {
            if (n / 8 == bytes.size()) bytes.push_back(0);
            if ((value >> i) & 1u) bytes[n / 8] |= uint8_t(1u << (n % 8));
            ++n;
        }
    }
};

// Reader::packed takes 8 bits at a time, seven payload bits per group, low payload bits
// first, with the group's low bit as the continuation flag; the fifth group never
// continues, so a value below 2^28 needs at most four groups.
size_t packed_size(uint64_t value) {
    if (value < (1ull << 7)) return 8;
    if (value < (1ull << 14)) return 16;
    if (value < (1ull << 21)) return 24;
    if (value < (1ull << 28)) return 32;
    return 40;
}

// Writes exactly as many groups as packed_size says, stopping on the same
// continuation rule the reader stops on, so the two always agree on the width
// of an encoded length.
void put_packed(Bits& out, uint64_t value) {
    for (unsigned shift = 0; shift < 35; shift += 7) {
        const auto group = (value >> shift) & 0x7fu;
        const bool more = shift != 28 && (value >> (shift + 7)) != 0;
        out.put((group << 1) | (more ? 1u : 0u), 8);
        if (!more) return;
    }
}

uint32_t float_bits(float value) {
    uint32_t raw = 0;
    std::memcpy(&raw, &value, sizeof(raw));
    return raw;
}

// Modern packed vector: a seven-bit header (scaled flag in bit 6, component width in
// bits 0-5) followed by three signed `width`-bit fields. Reader::vector turns a field
// into (raw ^ sign) - sign and divides by `scale` only when the header's bit 6 is set,
// so an odd width with that bit clear must come out undivided.
void put_vector(Bits& out, unsigned width, bool scaled, const std::array<int64_t, 3>& components) {
    out.put(uint64_t(scaled ? 64u : 0u) | width, 7);
    const uint64_t mask = (1ull << width) - 1;
    for (const auto component : components) out.put(uint64_t(component) & mask, width);
}

void put_tail(Bits& out) {
    out.put(0, 1);          // pitch absent
    out.put(0, 1);          // yaw absent
    out.put(0, 1);          // roll absent
    out.put(0, 1);          // no compressed flags
    out.put(0, 1);          // no movement base
    out.put(0, 1);          // no bone name
    out.put(1, 1);          // movement mode present
    out.put(3, 8);          // ... and it is 3
    out.put(0, 4);          // directional input signs and container flags
}

// A complete, self-consistent record around `body`. Every nested length is written as
// the reader will re-derive it: content equals what is left after the content length,
// parameter what is left after the parameter length, packed what is left after the
// packed length, and the three trailing bits must close on the last bit.
Bits frame(const Bits& body) {
    const size_t body_bits = body.n;
    const size_t packed_len_size = packed_size(body_bits + 3);
    const size_t parameter_len_size = packed_size(packed_len_size + body_bits + 4);
    const size_t content_bits = parameter_len_size + packed_len_size + body_bits + 12;
    const size_t content_len_size = packed_size(content_bits);
    Bits out;
    out.put(2, 2);                                   // actor, no RepLayout
    put_packed(out, content_bits);
    out.put(44, 8);                                  // bounded(field_bound) == ServerMovePacked
    put_packed(out, packed_len_size + body_bits + 4);
    out.put(1, 1);                                   // packed move is present
    put_packed(out, body_bits + 3);                  // the move plus the three tail bits
    for (size_t bit = 0; bit < body.n; ++bit)
        out.put((body.bytes[bit / 8] >> (bit % 8)) & 1u, 1);
    out.put(0, 1);                                   // no pending move
    out.put(0, 1);                                   // no old move
    out.put(0, 1);                                   // no combined scoped move
    assert(out.n == 14 + content_len_size + parameter_len_size + packed_len_size + body_bits);
    assert(out.n >= 100 && out.n <= 1800);
    return out;
}

// A well-formed move: an unscaled acceleration vector of odd width 13 and an unscaled
// location vector of odd width 25, so the divisor has to come from the header's bit 6
// being clear and each field must decode to its own signed value.
Bits move_body(uint32_t timestamp) {
    Bits out;
    out.put(timestamp, 32);
    put_vector(out, 13, false, std::array<int64_t, 3>{100, -200, 300});
    put_vector(out, 25, false, std::array<int64_t, 3>{1234567, -7654321, 5000000});
    put_tail(out);
    return out;
}

// The acceleration header is 64 | 41. Width 41 is past the documented 40-bit ceiling,
// so the vector is refused at its header, before a single field of it is read. The
// fields and the ordinary tail are all still written, so a reader that took width 41
// runs straight through them and closes the record on the last bit: it has to return a
// move for this packet, and refusing it is the only answer.
Bits oversized_acceleration_body() {
    Bits out;
    out.put(float_bits(1.0f), 32);
    put_vector(out, 41, true, std::array<int64_t, 3>{5, -7, 11});
    put_vector(out, 25, false, std::array<int64_t, 3>{1234567, -7654321, 5000000});
    put_tail(out);
    return out;
}

// The location header is 64 | 41 instead, and the move stops right there: the only bits
// left in the record are the three that close it. Nothing read so far was wrong -- the
// 13-bit acceleration above decodes cleanly -- and refusing a vector on its width does
// not consume a bit or clear Reader::ok, so the refusal itself has to reject the record.
// Treating the refused vector as a decoded one would return the prefix as a move.
Bits oversized_location_body() {
    Bits out;
    out.put(float_bits(1.0f), 32);
    put_vector(out, 13, false, std::array<int64_t, 3>{100, -200, 300});
    out.put(64u | 41u, 7);
    return out;
}

std::optional<aoc::wire::PackedCharacterMove> read(const Bits& bits) {
    return aoc::wire::read_packed_character_move(bits.bytes.data(), bits.bytes.size(), bits.n);
}

} // namespace

int main() {
    // An odd component width with the scale flag clear must divide by one: the location
    // is each signed field itself, not the field scaled by 100.
    {
        const Bits packet = frame(move_body(float_bits(1.0f)));
        const auto move = read(packet);
        assert(move);
        assert(!move->has_yaw);
        assert(move->yaw_deg == 0.0);
        assert(move->movement_mode == 3);
        assert(move->location[0] == 1234567.0);
        assert(move->location[1] == -7654321.0);
        assert(move->location[2] == 5000000.0);
    }

    // The timestamp bound is `>= 1000000`, and 1000000.0f is exact in binary32, so this
    // is the first value the guard turns away.
    {
        const Bits packet = frame(move_body(float_bits(1000000.0f)));
        assert(!read(packet));
    }

    // A width of 41 is over the ceiling for the first vector, and the record goes with it.
    {
        const Bits packet = frame(oversized_acceleration_body());
        assert(!read(packet));
    }

    // Same ceiling, reached on the second vector: nothing before it was wrong, and the
    // remaining bits are exactly the ones that close the record, so the refusal has to
    // reject the record instead of returning the decoded prefix.
    {
        const Bits packet = frame(oversized_location_body());
        assert(!read(packet));
    }

    std::cout << "Packed move vector width, scale flag and timestamp bounds checked\n";
    return 0;
}
