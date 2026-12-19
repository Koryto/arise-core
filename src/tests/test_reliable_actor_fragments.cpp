// ReliableActorFragments::encode: the bunch header walked back bit-for-bit by
// the independent decoders, the 4096-bit chunk split and its partial sub-flags,
// the adaptive BunchDataBits field at its 31/32-bit edge, the 10-bit channel
// sequence wrap, and every input the guard refuses.
#include "protocol/emit/reliable_actor_fragments.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <vector>

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::ReliableActorFragments;

namespace {

// The header's own constants: the payload one fragment carries, and the most encode takes. The tests below are written for
// 512-byte fragments and 64 of them, so the numbers are stated here too; a change to either makes this fail by name.
constexpr size_t kChunkBits = ReliableActorFragments::kChunkBits;
constexpr size_t kMaxPayloadBits = ReliableActorFragments::kMaxPayloadBits;
static_assert(kChunkBits == 512 * 8 && ReliableActorFragments::kMaxFragments == 64 &&
                  kMaxPayloadBits == 64 * kChunkBits && kMaxPayloadBits == 262144,
              "the tests below are written for 512-byte (4096-bit) fragments, 64 of them, 262144 bits at most");

// Bytes ue5::write_sip emits for `v`: 7 payload bits per byte, at least one
// (its do/while always writes the first byte).
size_t sip_bytes(uint64_t v) {
    size_t n = 1;
    for (v >>= 7; v; v >>= 7) ++n;
    return n;
}

// Width ue5::write_serialize_int(count, kBunchDataBitsMax = 1028*8 = 8224)
// emits: the loop stops once partial_value + mask >= 8224, and 8224 = 8192 + 32,
// so counts below 32 still need the mask=8192 bit and take 14 fields while
// counts from 32 up stop at 13. docs/bunch-header-data-bits.md:
// "| 0 .. 31 | 14 bits |", "| 32 .. 8191 | 13 bits |".
size_t bdb_width(size_t count) { return count < 32 ? 14u : 13u; }

// Bits written before the payload, from the writer's own statement order:
// 3 control/paused/reliable + write_sip(channel) + 3 PME/mapped/partial
// + 10 sequence + (partial ? 3 sub-flags : 0) + 1 hardcoded-ChName
// + write_sip(102) + the BunchDataBits field.
size_t header_bits(uint32_t channel, bool partial, size_t count) {
    return 3 + 8 * sip_bytes(channel) + 3 + 10 + (partial ? 3u : 0u) + 1 + 8 +
           bdb_width(count);
}

struct Header {
    uint64_t control = 0, paused = 0, reliable = 0;
    uint64_t channel = 0;
    uint64_t pme = 0, mapped_guids = 0, partial = 0;
    uint64_t sequence = 0;
    bool has_sub_flags = false;
    uint64_t sub_first = 0, sub_middle = 0, sub_last = 0;
    uint64_t chname_hardcoded = 0, chname_index = 0;
    uint32_t data_bits = 0;
    size_t at = 0;  // first payload bit
};

Header parse(const BunchWriter& f) {
    const uint8_t* d = f.data();
    const size_t len = f.byte_size();
    Header h;
    size_t at = 0;
    h.control = ue5::read_bits(d, len, at, 1);
    h.paused = ue5::read_bits(d, len, at, 1);
    h.reliable = ue5::read_bits(d, len, at, 1);
    h.channel = ue5::read_sip(d, len, at);
    h.pme = ue5::read_bits(d, len, at, 1);
    h.mapped_guids = ue5::read_bits(d, len, at, 1);
    h.partial = ue5::read_bits(d, len, at, 1);
    h.sequence = ue5::read_bits(d, len, at, 10);
    h.has_sub_flags = h.partial != 0;
    if (h.has_sub_flags) {
        h.sub_first = ue5::read_bits(d, len, at, 1);
        h.sub_middle = ue5::read_bits(d, len, at, 1);
        h.sub_last = ue5::read_bits(d, len, at, 1);
    }
    h.chname_hardcoded = ue5::read_bits(d, len, at, 1);
    h.chname_index = ue5::read_sip(d, len, at);
    h.data_bits = ue5::read_serialize_int(d, len, at, ue5::kBunchDataBitsMax);
    h.at = at;
    return h;
}

// Deterministic bit pattern: no clock, no randomness, same every run.
BunchWriter pattern(size_t bits) {
    BunchWriter p;
    for (size_t i = 0; i < bits; ++i)
        p.write_bit(static_cast<int>((i * 1103515245u + 12345u) >> 16) & 1);
    return p;
}

// A payload with bits 0 and `hi` set, so a length field one bit too short shows
// up: the reader would swallow a payload bit as a length bit.
BunchWriter with_bits_set(size_t bits, size_t hi) {
    BunchWriter p;
    for (size_t i = 0; i < bits; ++i)
        p.write_bit((i == 0 || i == hi) ? 1 : static_cast<int>(i & 1));
    return p;
}

void check_fragment(const BunchWriter& frag, const BunchWriter& payload,
                    size_t offset, size_t count, uint32_t channel,
                    uint64_t sequence, bool partial, bool sub_first,
                    bool sub_last) {
    const Header h = parse(frag);
    assert(h.control == 0);            // not a control bunch
    assert(h.paused == 0);
    assert(h.reliable == 1);           // reliable data on an open channel
    assert(h.channel == channel);
    assert(h.pme == 0);
    assert(h.mapped_guids == 0);
    assert(h.partial == (partial ? 1u : 0u));
    assert(h.sequence == sequence);    // the low 10 bits of the sequence
    assert(h.has_sub_flags == partial);
    if (partial) {
        assert(h.sub_first == (sub_first ? 1u : 0u));   // offset == 0
        assert(h.sub_middle == 0);
        assert(h.sub_last == (sub_last ? 1u : 0u));     // offset + count == end
    } else {
        assert(h.sub_first == 0 && h.sub_middle == 0 && h.sub_last == 0);
    }
    assert(h.chname_hardcoded == 1);   // NAME_Actor on every fragment
    assert(h.chname_index == 102);
    assert(h.data_bits == count);
    assert(h.at == header_bits(channel, partial, count));
    assert(h.at + count == frag.bit_pos());
    assert(frag.byte_size() == (frag.bit_pos() + 7) / 8);

    // The payload slice is copied out of the source verbatim, bit for bit.
    for (size_t i = 0; i < count; ++i) {
        size_t dst = h.at + i, src = offset + i;
        assert(ue5::read_bits(frag.data(), frag.byte_size(), dst, 1) ==
               ue5::read_bits(payload.data(), payload.byte_size(), src, 1));
    }
}

// Every fragment's payload, in order, reassembles the source payload.
void check_reassembly(const std::vector<BunchWriter>& frags,
                      const BunchWriter& payload) {
    BunchWriter rebuilt;
    for (const auto& f : frags) {
        const Header h = parse(f);
        assert(h.data_bits > 0);
        rebuilt.write_bit_range(f.data(), h.at, h.data_bits);
    }
    assert(rebuilt.bit_pos() == payload.bit_pos());
    assert(rebuilt.byte_size() == payload.byte_size());
    assert(std::memcmp(rebuilt.data(), payload.data(), payload.byte_size()) == 0);
}

bool refuses(const BunchWriter& payload, uint32_t channel,
             uint16_t first_sequence) {
    try {
        (void)ReliableActorFragments::encode(payload, channel, first_sequence);
    } catch (const std::invalid_argument&) {
        return true;
    } catch (...) {
        return false;
    }
    return false;
}

}  // namespace

int main() {
    // ── One fragment, not partial: the whole header, byte for byte. ──
    {
        const BunchWriter payload = pattern(300);
        const auto f =
            ReliableActorFragments::encode(payload, /*channel=*/3, /*first_sequence=*/957);
        assert(f.size() == 1);
        // 3 + sip(3)=8 + 3 + 10 + 1 + sip(102)=8 + 13 + 300.
        assert(f[0].bit_pos() == 346);
        assert(f[0].byte_size() == 44);
        check_fragment(f[0], payload, 0, 300, 3, 957, false, false, false);

        // The header, bit for bit, as the writer emits it. Fields in order:
        // 001 (control, paused, reliable), sip(3) = (3 & 0x7f) << 1 = 0x06,
        // 000 (PME, mapped GUIDs, partial), 957 in 10 bits, 1 (the hardcoded
        // ChName flag), sip(102) = (102 & 0x7f) << 1 = 0xCC, and 300 in the
        // 13 bits SerializeInt(300, 8224) emits. Bits are packed LSB-first,
        // so a field's first bit is the byte's lowest bit.
        //
        //   bit 0..2   001
        //   bit 3..10  sip(3) = 0x06
        //   bit 11..13 000
        //   bit 14..23 957 = 0b1110111101
        //   bit 24     1
        //   bit 25..32 sip(102) = 0xCC
        //   bit 33..45 300 = 0b010011100
        const auto& b = f[0].bytes();
        // byte 0: the 001 flags, then sip(3)'s low 5 bits.
        assert(b[0] == ((1u << 2) | ((0x06u & 0x1Fu) << 3)));
        // byte 1: sip(3)'s top 3 bits, the 000, then sequence bits 0 and 1.
        assert(b[1] == (((0x06u >> 5) & 0x7u) | ((957u & 0x3u) << 6)));
        // byte 2: sequence bits 2..9.
        assert(b[2] == ((957u >> 2) & 0xFFu));
        // byte 3: the hardcoded-ChName bit, then sip(102)'s low 7 bits.
        assert(b[3] == (1u | ((0xCCu & 0x7Fu) << 1)));
        // byte 4: sip(102)'s top bit, then length bits 0..6.
        assert(b[4] == (((0xCCu >> 7) & 1u) | ((300u & 0x7Fu) << 1)));
        // byte 5: length bits 7..12, then the first two payload bits, which
        // the header length says start at bit 46.
        assert(b[5] == (((300u >> 7) & 0x3Fu) |
                        (ue5::read_bits_at(f[0].data(), f[0].byte_size(), 46, 2) << 6)));
    }

    // Same input, same bytes: the writer is a pure function of its arguments.
    {
        const BunchWriter payload = pattern(64);
        const auto a = ReliableActorFragments::encode(payload, 1, 0);
        const auto b = ReliableActorFragments::encode(payload, 1, 0);
        assert(a.size() == 1 && b.size() == 1);
        assert(a[0].bit_pos() == b[0].bit_pos());
        assert(std::memcmp(a[0].data(), b[0].data(), a[0].byte_size()) == 0);
        assert(parse(a[0]).channel == 1);
        assert(parse(a[0]).sequence == 0);
    }

    // ── BunchDataBits is SerializeInt(count, 8224), so 31 and 32 data bits
    // take different widths -- 14 against 13. Both bunches come out the same
    // size (one bit moves from the payload into the header), and the bit just
    // past the field is the first payload bit either way, which is what a fixed
    // 13-bit field gets wrong. ──
    {
        const BunchWriter small = with_bits_set(31, 13);
        const auto fs = ReliableActorFragments::encode(small, 3, 100);
        assert(fs.size() == 1);
        const Header hs = parse(fs[0]);
        assert(hs.data_bits == 31);
        assert(hs.at == 47);  // 33 header bits + the 14th length bit
        assert(fs[0].bit_pos() == 78);
        const uint8_t* d = fs[0].data();
        const size_t len = fs[0].byte_size();
        size_t at = 33;
        assert(ue5::read_bits(d, len, at, 13) == 31);  // the 13 low field bits
        assert(ue5::read_bits(d, len, at, 1) == 0);    // the 14th field bit
        assert(ue5::read_bits(d, len, at, 1) == 1);    // payload bit 0, still set
        check_fragment(fs[0], small, 0, 31, 3, 100, false, false, false);

        const BunchWriter big = with_bits_set(32, 13);
        const auto fl = ReliableActorFragments::encode(big, 3, 100);
        assert(fl.size() == 1);
        const Header hl = parse(fl[0]);
        assert(hl.data_bits == 32);
        assert(hl.at == 46);  // 13 length bits only
        assert(fl[0].bit_pos() == 78);
        size_t at2 = 33;
        assert(ue5::read_bits(fl[0].data(), fl[0].byte_size(), at2, 13) == 32);
        assert(ue5::read_bits(fl[0].data(), fl[0].byte_size(), at2, 1) == 1);
        check_fragment(fl[0], big, 0, 32, 3, 100, false, false, false);
    }

    // The smallest payload the guard lets through: one bit, and its length
    // still takes the 14-bit field.
    {
        const BunchWriter one = with_bits_set(1, 0);
        const auto f = ReliableActorFragments::encode(one, 1, 1023);
        assert(f.size() == 1);
        assert(f[0].bit_pos() == 48);  // 33 + 14 + 1
        check_fragment(f[0], one, 0, 1, 1, 1023, false, false, false);
    }

    // ── The chunk boundary. 4095 and 4096 bits are a single, non-partial
    // bunch; 4097 is two -- the predicate is strictly `> chunk_bits`, so a
    // payload of exactly one chunk does not set the partial flag. ──
    {
        const BunchWriter p4095 = pattern(kChunkBits - 1);
        const auto f = ReliableActorFragments::encode(p4095, 3, 100);
        assert(f.size() == 1);
        assert(f[0].bit_pos() == 46 + kChunkBits - 1);
        check_fragment(f[0], p4095, 0, kChunkBits - 1, 3, 100, false, false,
                       false);

        const BunchWriter p4096 = pattern(kChunkBits);
        const auto g = ReliableActorFragments::encode(p4096, 3, 100);
        assert(g.size() == 1);
        assert(g[0].bit_pos() == 46 + kChunkBits);
        check_fragment(g[0], p4096, 0, kChunkBits, 3, 100, false, false, false);

        const BunchWriter p4097 = pattern(kChunkBits + 1);
        const auto h = ReliableActorFragments::encode(p4097, 3, 100);
        assert(h.size() == 2);
        assert(h[0].bit_pos() == 49 + kChunkBits);  // 3 sub-flags, 13 length bits
        assert(h[1].bit_pos() == 50 + 1);          // 1 data bit -> 14 length bits
        check_fragment(h[0], p4097, 0, kChunkBits, 3, 100, true, true, false);
        check_fragment(h[1], p4097, kChunkBits, 1, 3, 101, true, false, true);
        check_reassembly(h, p4097);
    }

    // Three fragments: only the first sets "first" and only the last sets
    // "last", the middle one carries neither, and the sequences step by one.
    {
        const size_t total = 2 * kChunkBits + 100;
        const BunchWriter payload = pattern(total);
        const auto f = ReliableActorFragments::encode(payload, /*channel=*/7,
                                                       /*first_sequence=*/600);
        assert(f.size() == 3);
        assert(f[0].bit_pos() == 49 + kChunkBits);
        assert(f[1].bit_pos() == 49 + kChunkBits);
        assert(f[2].bit_pos() == 49 + 100);
        check_fragment(f[0], payload, 0, kChunkBits, 7, 600, true, true, false);
        check_fragment(f[1], payload, kChunkBits, kChunkBits, 7, 601, true,
                       false, false);
        check_fragment(f[2], payload, 2 * kChunkBits, 100, 7, 602, true, false,
                       true);
        check_reassembly(f, payload);
        // Sum of the parts: two full chunks plus the remainder, nothing lost.
        size_t sum = 0;
        for (const auto& x : f) sum += parse(x).data_bits;
        assert(sum == total);
    }

    // The remainder chunk takes the 14-bit length field at 31 bits and the
    // 13-bit one at 32 -- the same edge inside a multi-fragment payload.
    {
        const size_t total = kChunkBits + 31;
        const BunchWriter payload = with_bits_set(total, total - 1);
        const auto f = ReliableActorFragments::encode(payload, 3, 500);
        assert(f.size() == 2);
        assert(f[1].bit_pos() == 50 + 31);
        assert(parse(f[1]).data_bits == 31);
        check_fragment(f[1], payload, kChunkBits, 31, 3, 501, true, false, true);

        const size_t total2 = kChunkBits + 32;
        const BunchWriter payload2 = with_bits_set(total2, total2 - 1);
        const auto g = ReliableActorFragments::encode(payload2, 3, 500);
        assert(g.size() == 2);
        assert(g[1].bit_pos() == 49 + 32);
        assert(parse(g[1]).data_bits == 32);
        check_fragment(g[1], payload2, kChunkBits, 32, 3, 501, true, false,
                       true);
        // 31 and 32 remainder bits: same total bunch size, one bit spent on the
        // wider length field instead of the payload.
        assert(f[1].bit_pos() == g[1].bit_pos());
        assert(parse(f[1]).at - parse(g[1]).at == 1);
    }

    // ── The 10-bit sequence field, and its wrap. first_sequence 1023 with two
    // fragments: 1023, then (1023 + 1) & 1023 == 0. ──
    {
        const BunchWriter payload = pattern(kChunkBits + 5);
        const auto f = ReliableActorFragments::encode(payload, /*channel=*/239,
                                                       /*first_sequence=*/1023);
        assert(f.size() == 2);
        // channel 239 -> sip is two bytes, so every header is 8 bits wider.
        assert(f[0].bit_pos() == 57 + kChunkBits);
        assert(f[1].bit_pos() == 58 + 5);
        check_fragment(f[0], payload, 0, kChunkBits, 239, 1023, true, true,
                       false);
        check_fragment(f[1], payload, kChunkBits, 5, 239, 0, true, false, true);
        // sip(239) is two bytes -- (239 & 0x7f) << 1 | 1 = 0xdf, then 1 << 1 --
        // so each of these headers is 8 bits wider than the same bunch on a
        // one-byte channel, and a fragment still carries at most one chunk of
        // payload (the bound the class documents at its top).
        assert(parse(f[0]).at == 3 + 8 * 2 + 3 + 10 + 3 + 1 + 8 + 13);
        assert(parse(f[1]).at == 3 + 8 * 2 + 3 + 10 + 3 + 1 + 8 + 14);
        // The 8 extra header bits are exactly the channel's second sip byte.
        assert(parse(f[0]).at - (3 + 8 + 3 + 10 + 3 + 1 + 8 + 13) == 8);
    }

    // A sequence just under the wrap and a value that needs all ten bits:
    // a 9-bit field would truncate it.
    {
        const BunchWriter payload = pattern(100);
        const auto f = ReliableActorFragments::encode(payload, 3, 1022);
        assert(f.size() == 1);
        assert(parse(f[0]).sequence == 1022);
        const auto g = ReliableActorFragments::encode(payload, 3, 511);
        assert(parse(g[0]).sequence == 511);
        const auto h = ReliableActorFragments::encode(payload, 3, 1000);
        assert(parse(h[0]).sequence == 1000);
    }

    // ── The channel travels as a SerializeIntPacked, so the header grows by 8
    // bits per byte the index needs. ──
    {
        const BunchWriter payload = pattern(100);
        struct Case { uint32_t channel; size_t bits; };
        const Case cases[] = {
            {1, 146},          {127, 146},        {128, 154},
            {16383, 154},      {16384, 162},      {65535, 162},
            {0xFFFFFFFFu, 178},
        };
        for (const auto& c : cases) {
            const auto f = ReliableActorFragments::encode(payload, c.channel, 7);
            assert(f.size() == 1);
            assert(f[0].bit_pos() == c.bits);
            const Header h = parse(f[0]);
            assert(h.channel == c.channel);
            assert(h.at == c.bits - 100);
        }
    }

    // ── The guard: no payload, no channel, no sequence past 1023, and no
    // payload past 64 chunks. ──
    {
        const BunchWriter empty;
        const BunchWriter one = pattern(1);
        assert(refuses(empty, 3, 100));
        assert(refuses(empty, 0, 0));
        assert(refuses(one, 0, 100));       // channel 0
        assert(refuses(one, 3, 1024));      // first_sequence >= 1024
        assert(refuses(one, 3, 65535));
        assert(!refuses(one, 3, 1023));     // 1023 is inside the window
        assert(!refuses(one, 1, 0));
    }

    // Exactly 64 chunks is allowed and yields exactly 64 fragments; one bit
    // more is refused.
    {
        BunchWriter big;
        for (size_t i = 0; i < kMaxPayloadBits / 32; ++i)
            big.write_bits(0x9E3779B97F4A7C15ull ^ (static_cast<uint64_t>(i) *
                                                   0x100000001B3ull),
                           32);
        assert(big.bit_pos() == kMaxPayloadBits);
        const auto f = ReliableActorFragments::encode(big, 3, 100);
        assert(f.size() == 64);
        for (size_t i = 0; i < f.size(); ++i) {
            assert(f[i].bit_pos() == 49 + kChunkBits);
            check_fragment(f[i], big, i * kChunkBits, kChunkBits, 3,
                           (100u + i) & 1023u, true, i == 0, i == 63);
        }
        size_t sum = 0;
        for (const auto& x : f) sum += parse(x).data_bits;
        assert(sum == kMaxPayloadBits);

        big.write_bit(1);
        assert(big.bit_pos() == kMaxPayloadBits + 1);
        assert(refuses(big, 3, 100));
    }

    std::cout << "reliable actor fragments: chunk " << kChunkBits << " bits, "
              << "346 bits for a 300-bit non-partial bunch on channel 3, "
              << "adaptive BunchDataBits (14 under 32 data bits, 13 above)\n";
    return 0;
}
