// The 128-bit AoC NetGUID: the exact field order of its 16 bytes, the exact
// 128-bit advance of its reader, the SIP width of the subobject rep-layout
// block that wraps it, and writer/reader agreement off a byte boundary.
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <iostream>

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::FIntrepidNetworkGUID;
using aoc::protocol::emit::read_intrepid_guid;
using aoc::protocol::emit::write_intrepid_guid;
using aoc::protocol::emit::write_subobject_rep_layout_block;

namespace {

// A properties stream of exactly `nbits` bits, a pure function of `nbits`:
// word k holds k+1, so every payload is distinguishable from a run of zeros.
BunchWriter props_of_bits(size_t nbits) {
    BunchWriter p;
    size_t k = 0;
    for (; k + 32 <= nbits; k += 32) p.write_uint32(static_cast<uint32_t>(k + 1));
    if (nbits % 32) p.write_bits(0x5A5A5A5A5A5A5A5Aull, static_cast<int>(nbits % 32));
    assert(p.bit_pos() == nbits);
    return p;
}

}  // namespace

int main() {
    // ── The 128-bit struct itself ────────────────────────────────────────
    // The wire image is "4 consecutive 4-byte reads" (client_routine), so the
    // in-memory order of the three fields is the order they go on the wire.
    static_assert(sizeof(FIntrepidNetworkGUID) == 16, "the GUID is 128 bits");
    assert(offsetof(FIntrepidNetworkGUID, ObjectId) == 0);
    assert(offsetof(FIntrepidNetworkGUID, ServerId) == 8);
    assert(offsetof(FIntrepidNetworkGUID, Randomizer) == 12);
    static_assert(sizeof(uint64_t) == 8 && sizeof(uint32_t) == 4, "LE layout");

    const FIntrepidNetworkGUID zero;      // every default member init is 0
    assert(zero.ObjectId == 0 && zero.ServerId == 0 && zero.Randomizer == 0);
    assert(!zero.is_valid());
    assert(zero.is_default());

    // is_valid() is exactly `ObjectId != 0`.  is_default() needs all three
    // fields zero, so a zero ObjectId carrying a ServerId or a Randomizer is
    // neither valid nor default -- the pair a `&&` -> `||` break collapses.
    const FIntrepidNetworkGUID srv_only{0, 1, 0};
    assert(!srv_only.is_valid());
    assert(!srv_only.is_default());
    const FIntrepidNetworkGUID rnd_only{0, 0, 1};
    assert(!rnd_only.is_default());
    const FIntrepidNetworkGUID both{0, 7, 9};
    assert(!both.is_valid() && !both.is_default());

    const FIntrepidNetworkGUID one{1, 0, 0};
    assert(one.is_valid());
    assert(!one.is_default());          // a non-zero ObjectId defeats it too
    const FIntrepidNetworkGUID full{0xFFFFFFFFFFFFFFFFull, 0xFFFFFFFFu, 0xFFFFFFFFu};
    assert(full.is_valid() && !full.is_default());
    const FIntrepidNetworkGUID max_server{0, 0xFFFFFFFFu, 0};
    assert(!max_server.is_valid() && !max_server.is_default());
    const FIntrepidNetworkGUID max_randomizer{0, 0, 0xFFFFFFFFu};
    assert(!max_randomizer.is_valid() && !max_randomizer.is_default());

    // from_u64 fills ObjectId only; ServerId and Randomizer stay 0, which is
    // what makes a stock 32-bit NetGUID a valid bootstrap GUID.
    const FIntrepidNetworkGUID a = FIntrepidNetworkGUID::from_u64(0x0123456789ABCDEFull);
    assert(a.ObjectId == 0x0123456789ABCDEFull);
    assert(a.ServerId == 0);
    assert(a.Randomizer == 0);
    assert(a.is_valid() && !a.is_default());
    const FIntrepidNetworkGUID z = FIntrepidNetworkGUID::from_u64(0);
    assert(!z.is_valid() && z.is_default());
    // 2^32 is the first value whose high half is non-zero: the smallest input
    // where dropping the `>> 32` half is visible.
    const FIntrepidNetworkGUID over32 = FIntrepidNetworkGUID::from_u64(0x100000000ull);
    assert(over32.ObjectId == 0x100000000ull);
    assert(over32.is_valid() && !over32.is_default());
    const FIntrepidNetworkGUID max64 = FIntrepidNetworkGUID::from_u64(0xFFFFFFFFFFFFFFFFull);
    assert(max64.ObjectId == 0xFFFFFFFFFFFFFFFFull);
    assert(max64.is_valid() && !max64.is_default());

    // ── write_intrepid_guid: 128 bits, four uint32s, low half first ─────
    // ObjectId 0x0123456789ABCDEF splits into lo 0x89ABCDEF, hi 0x01234567,
    // and write_bits is LSB-first per byte, so the 16 bytes are those four
    // words little-endian.  Transpose any two fields and these bytes move.
    const FIntrepidNetworkGUID g{0x0123456789ABCDEFull, 0xAABBCCDDu, 0x11223344u};
    BunchWriter w;
    write_intrepid_guid(w, g);
    assert(w.bit_pos() == 128);
    assert(w.byte_size() == 16);
    const uint8_t* d = w.data();
    assert(d[0] == 0xEF && d[1] == 0xCD && d[2] == 0xAB && d[3] == 0x89);
    assert(d[4] == 0x67 && d[5] == 0x45 && d[6] == 0x23 && d[7] == 0x01);
    assert(d[8] == 0xDD && d[9] == 0xCC && d[10] == 0xBB && d[11] == 0xAA);
    assert(d[12] == 0x44 && d[13] == 0x33 && d[14] == 0x22 && d[15] == 0x11);
    // Same 16 bytes read back as four big-endian-looking 32-bit words: the
    // low half really is first on the wire.
    for (int i = 0; i < 4; ++i) {
        size_t o = static_cast<size_t>(i);
        assert(ue5::read_bits_at(d, 16, o * 32, 32) ==
               (i == 0 ? 0x89ABCDEFull : i == 1 ? 0x01234567ull
                                                 : i == 2 ? 0xAABBCCDDull : 0x11223344ull));
    }

    // All-ones: every byte of the wire image is 0xFF, so a field that lost a
    // mask, a shift or a truncation shows up immediately.
    BunchWriter wall;
    write_intrepid_guid(wall, full);
    assert(wall.bit_pos() == 128);
    for (int i = 0; i < 16; ++i) assert(wall.data()[i] == 0xFF);

    // The all-zero GUID is still written -- 128 bits, not an elided zero.
    BunchWriter wzero;
    write_intrepid_guid(wzero, zero);
    assert(wzero.bit_pos() == 128);
    for (int i = 0; i < 16; ++i) assert(wzero.data()[i] == 0x00);

    // A one-bit ObjectId occupies the low bit of byte 0 and nothing else:
    // 0x01, 0x00 x 15 -- ObjectId is not widened into the ServerId slot.
    BunchWriter wone;
    write_intrepid_guid(wone, one);
    assert(wone.bit_pos() == 128);
    assert(wone.data()[0] == 0x01);
    for (int i = 1; i < 16; ++i) assert(wone.data()[i] == 0x00);

    // The write is append-only: it starts at the writer's current bit and
    // leaves what is already there alone.  Byte 0 holds the pre-existing 1
    // plus ObjectId lo bits 0..6 (0xEF = 1110 1111, LSB first).
    BunchWriter woff;
    woff.write_bit(1);
    write_intrepid_guid(woff, g);
    assert(woff.bit_pos() == 129);
    assert(woff.byte_size() == 17);
    assert(woff.data()[0] == 0xDF);
    size_t at = 1;
    const FIntrepidNetworkGUID g_off = read_intrepid_guid(woff.data(), 17, at);
    assert(at == 129);
    assert(g_off.ObjectId == g.ObjectId);
    assert(g_off.ServerId == g.ServerId);
    assert(g_off.Randomizer == g.Randomizer);
    assert(g_off.is_valid() && !g_off.is_default());

    // Three leading bits: the guid lands fully off any byte boundary, which
    // is the "each uint32 as 32 bits LSB-first within the bitstream" case.
    BunchWriter w3;
    w3.write_bits(0x5ull, 3);
    write_intrepid_guid(w3, g);
    assert(w3.bit_pos() == 131);
    size_t at3 = 3;
    const FIntrepidNetworkGUID g3 = read_intrepid_guid(w3.data(), 17, at3);
    assert(at3 == 131);
    assert(g3.ObjectId == 0x0123456789ABCDEFull);
    assert(g3.ServerId == 0xAABBCCDDu);
    assert(g3.Randomizer == 0x11223344u);
    // The 32-bit halves are still individually recoverable at the odd offset.
    assert(ue5::read_bits_at(w3.data(), 17, 3, 32) == 0x89ABCDEFull);
    assert(ue5::read_bits_at(w3.data(), 17, 35, 32) == 0x01234567ull);
    assert(ue5::read_bits_at(w3.data(), 17, 67, 32) == 0xAABBCCDDu);
    assert(ue5::read_bits_at(w3.data(), 17, 99, 32) == 0x11223344ull);

    // Two GUIDs back to back, the shape npc_emitter's archetype writes: the
    // second starts at bit 128, back on a byte boundary, so its image is
    // again four little-endian words and the first is untouched.
    BunchWriter wtwo;
    write_intrepid_guid(wtwo, g);
    const FIntrepidNetworkGUID g2{0x0000000000000001ull, 0x00000002u, 0x00000003u};
    write_intrepid_guid(wtwo, g2);
    assert(wtwo.bit_pos() == 256);
    assert(wtwo.byte_size() == 32);
    size_t at2 = 128;
    const FIntrepidNetworkGUID back2 = read_intrepid_guid(wtwo.data(), 32, at2);
    assert(at2 == 256);
    assert(back2.ObjectId == 1 && back2.ServerId == 2 && back2.Randomizer == 3);
    assert(back2.is_valid() && !back2.is_default());
    assert(wtwo.data()[16] == 0x01 && wtwo.data()[17] == 0x00);
    assert(wtwo.data()[18] == 0x00 && wtwo.data()[19] == 0x00);
    assert(wtwo.data()[20] == 0x00 && wtwo.data()[21] == 0x00);
    assert(wtwo.data()[22] == 0x00 && wtwo.data()[23] == 0x00);
    assert(wtwo.data()[24] == 0x02 && wtwo.data()[25] == 0x00);
    assert(wtwo.data()[28] == 0x03 && wtwo.data()[29] == 0x00);
    size_t at_first = 0;
    const FIntrepidNetworkGUID still = read_intrepid_guid(wtwo.data(), 32, at_first);
    assert(at_first == 128);
    assert(still.ObjectId == g.ObjectId);
    assert(still.ServerId == g.ServerId);
    assert(still.Randomizer == g.Randomizer);

    // ── read_intrepid_guid: 128 bits consumed, halves recombined ─────────
    uint8_t buf[16];
    for (int i = 0; i < 16; ++i) buf[i] = d[i];
    size_t p = 0;
    const FIntrepidNetworkGUID r = read_intrepid_guid(buf, 16, p);
    assert(p == 128);                                 // exactly 4 x 32 bits
    assert(r.ObjectId == 0x0123456789ABCDEFull);      // lo | (hi << 32)
    assert(r.ServerId == 0xAABBCCDDu);
    assert(r.Randomizer == 0x11223344u);
    assert(r.is_valid() && !r.is_default());
    // And the same 128 bits decoded a second time from the same buffer.
    size_t p2 = 0;
    const FIntrepidNetworkGUID r2 = read_intrepid_guid(buf, 16, p2);
    assert(p2 == 128);
    assert(r2.ObjectId == r.ObjectId);
    assert(r2.ServerId == r.ServerId);
    assert(r2.Randomizer == r.Randomizer);

    // `pos` is advanced from wherever it starts, not from zero.
    size_t p3 = 5;
    (void)read_intrepid_guid(buf, 16, p3);
    assert(p3 == 5 + 128);

    // The same 128 bits decode identically wherever they are read from: a
    // 256-bit buffer holding the image twice yields `r` at bit 0 and at bit
    // 128, one `pos` walking the whole 256 with no re-seek in between.
    uint8_t twice[32];
    for (int i = 0; i < 16; ++i) {
        twice[i] = buf[i];
        twice[16 + i] = buf[i];
    }
    size_t p4 = 0;
    const FIntrepidNetworkGUID first = read_intrepid_guid(twice, 32, p4);
    const FIntrepidNetworkGUID second = read_intrepid_guid(twice, 32, p4);
    assert(p4 == 256);
    assert(first.ObjectId == second.ObjectId);        // same bytes, same GUID
    assert(first.ServerId == second.ServerId);
    assert(first.Randomizer == second.Randomizer);
    assert(first.ObjectId == r.ObjectId);
    assert(first.ServerId == r.ServerId);
    assert(first.Randomizer == r.Randomizer);
    assert(first.is_valid() && !first.is_default());
    // And the second read is not off by a bit: re-reading bit 128 directly
    // with the primitive decoder gives the same halves.
    assert(ue5::read_bits_at(twice, 32, 128, 32) == 0x89ABCDEFull);
    assert(ue5::read_bits_at(twice, 32, 160, 32) == 0x01234567ull);

    // Reading the 16-byte buffer from bit 128 is entirely past `buf_len`:
    // every field comes back zero, yet `pos` still advances the full 128 --
    // the advance is unconditional, the data is bounds-checked.
    size_t p5 = 128;
    const FIntrepidNetworkGUID past = read_intrepid_guid(buf, 16, p5);
    assert(p5 == 256);
    assert(past.ObjectId == 0 && past.ServerId == 0 && past.Randomizer == 0);
    assert(!past.is_valid() && past.is_default());

    // Short buffers: read_bits skips bytes past `buf_len`, so a truncated
    // read yields the prefix that is present and zeros for the rest -- but
    // `pos` still advances by the full 128.
    {
        size_t q = 0;
        const FIntrepidNetworkGUID t0 = read_intrepid_guid(buf, 0, q);
        assert(q == 128);
        assert(t0.ObjectId == 0 && t0.ServerId == 0 && t0.Randomizer == 0);
        assert(!t0.is_valid() && t0.is_default());
    }
    {
        size_t q = 0;
        const FIntrepidNetworkGUID t1 = read_intrepid_guid(buf, 1, q);
        assert(q == 128);
        assert(t1.ObjectId == 0xEF);                   // only byte 0 present
        assert(t1.ServerId == 0 && t1.Randomizer == 0);
    }
    {
        size_t q = 0;
        const FIntrepidNetworkGUID t4 = read_intrepid_guid(buf, 4, q);
        assert(q == 128);
        assert(t4.ObjectId == 0x89ABCDEF);             // high half is gone
        assert(t4.ServerId == 0 && t4.Randomizer == 0);
    }
    {
        size_t q = 0;
        const FIntrepidNetworkGUID t8 = read_intrepid_guid(buf, 8, q);
        assert(q == 128);
        assert(t8.ObjectId == 0x0123456789ABCDEFull);  // ObjectId complete
        assert(t8.ServerId == 0 && t8.Randomizer == 0);
    }
    {
        size_t q = 0;
        const FIntrepidNetworkGUID t12 = read_intrepid_guid(buf, 12, q);
        assert(q == 128);
        assert(t12.ObjectId == 0x0123456789ABCDEFull);
        assert(t12.ServerId == 0xAABBCCDDu);           // Randomizer still gone
        assert(t12.Randomizer == 0);
    }
    {
        size_t q = 0;
        const FIntrepidNetworkGUID t15 = read_intrepid_guid(buf, 15, q);
        assert(q == 128);
        assert(t15.ObjectId == 0x0123456789ABCDEFull);
        assert(t15.ServerId == 0xAABBCCDDu);
        // The Randomizer's wire bytes are 44 33 22 11 and byte 15 is the one
        // past the end, so the field keeps 0x00223344 and loses only the
        // 0x11 in its top byte -- one byte short, not two.
        assert(t15.Randomizer == 0x00223344u);
        assert(t15.Randomizer != r.Randomizer);        // the last byte matters
    }
    {
        size_t q = 0;
        const FIntrepidNetworkGUID t16 = read_intrepid_guid(buf, 16, q);
        assert(q == 128);
        assert(t16.ObjectId == r.ObjectId);
        assert(t16.ServerId == r.ServerId);
        assert(t16.Randomizer == r.Randomizer);
    }

    // ── write_subobject_rep_layout_block ────────────────────────────────
    // [1 rep layout][0 subobject][u64 object id][u32 server id][u32
    // randomizer][1 stably named][SIP payload bits][payload] -- 131 fixed
    // bits, then the SIP, then the payload verbatim.
    const FIntrepidNetworkGUID comp{0x0123456789ABCDEFull, 0xAABBCCDDu, 0x11223344u};

    {   // empty properties: SIP(0) is one byte, so 131 + 8 + 0.
        const BunchWriter props = props_of_bits(0);
        const BunchWriter b = write_subobject_rep_layout_block(comp, props);
        assert(b.bit_pos() == 131 + 8);
        assert(b.byte_size() == 18);
        const uint8_t* bd = b.data();
        assert(ue5::read_bits_at(bd, 18, 0, 1) == 1);   // a rep layout stream
        assert(ue5::read_bits_at(bd, 18, 1, 1) == 0);   // a subobject
        assert(ue5::read_bits_at(bd, 18, 2, 32) == 0x89ABCDEFull);
        assert(ue5::read_bits_at(bd, 18, 34, 32) == 0x01234567ull);
        assert(ue5::read_bits_at(bd, 18, 66, 32) == 0xAABBCCDDu);
        assert(ue5::read_bits_at(bd, 18, 98, 32) == 0x11223344u);
        assert(ue5::read_bits_at(bd, 18, 130, 1) == 1);  // stably named
        assert(ue5::read_bits_at(bd, 18, 131, 8) == 0);  // SIP of 0
        size_t q = 0;
        assert(ue5::read_bits(bd, 18, q, 1) == 1);
        assert(ue5::read_bits(bd, 18, q, 1) == 0);
        const FIntrepidNetworkGUID rc = read_intrepid_guid(bd, 18, q);
        assert(q == 130);
        assert(rc.ObjectId == comp.ObjectId);
        assert(rc.ServerId == comp.ServerId);
        assert(rc.Randomizer == comp.Randomizer);
        assert(ue5::read_bits(bd, 18, q, 1) == 1);
        assert(ue5::read_sip(bd, 18, q) == 0);
        assert(q == b.bit_pos());
    }

    {   // a one-bit payload: SIP(1) is one byte, so 131 + 8 + 1.
        const BunchWriter props = props_of_bits(1);
        const BunchWriter b = write_subobject_rep_layout_block(comp, props);
        assert(b.bit_pos() == 131 + 8 + 1);            // 140
        size_t q = 0;
        const uint8_t* bd = b.data();
        const size_t bl = b.byte_size();
        assert(ue5::read_bits(bd, bl, q, 1) == 1);
        assert(ue5::read_bits(bd, bl, q, 1) == 0);
        (void)read_intrepid_guid(bd, bl, q);
        assert(q == 130);
        assert(ue5::read_bits(bd, bl, q, 1) == 1);
        assert(ue5::read_sip(bd, bl, q) == 1);          // the payload's size
        // 0x5A5A..'s bit 0 is 0, so the payload bit lands at bit 139, right
        // after the one-byte SIP, and the run ends there.
        assert(ue5::read_bits(bd, bl, q, 1) == 0);
        assert(q == b.bit_pos());
    }

    {   // 32 bits of payload, word 0 = 1: SIP(32) is one byte.
        const BunchWriter props = props_of_bits(32);
        const BunchWriter b = write_subobject_rep_layout_block(comp, props);
        assert(b.bit_pos() == 131 + 8 + 32);
        const uint8_t* bd = b.data();
        const uint8_t* pd = props.data();
        size_t q = 0;
        assert(ue5::read_bits(bd, 22, q, 1) == 1);
        assert(ue5::read_bits(bd, 22, q, 1) == 0);
        (void)read_intrepid_guid(bd, 22, q);
        assert(ue5::read_bits(bd, 22, q, 1) == 1);
        assert(ue5::read_sip(bd, 22, q) == 32);
        const size_t payload = q;
        // The payload lands verbatim and bit-exact at the declared offset.
        assert(q == 139);
        assert(ue5::read_bits(bd, 22, q, 32) == 0x00000001ull);
        assert(q == payload + 32);
        assert(q == b.bit_pos());
        for (size_t i = 0; i < 32; ++i) {
            assert(((bd[(payload + i) >> 3] >> ((payload + i) & 7)) & 1) ==
                   ((pd[i >> 3] >> (i & 7)) & 1));
        }
    }

    // SIP width edges: 127 bits fit in one 7-bit group, 128 do not, and the
    // writer's byte count has to follow.
    {
        const BunchWriter p127 = props_of_bits(127);
        const BunchWriter b127 = write_subobject_rep_layout_block(comp, p127);
        assert(b127.bit_pos() == 131 + 8 + 127);       // 266
        size_t q = 0;
        const uint8_t* bd = b127.data();
        assert(ue5::read_bits(bd, 34, q, 1) == 1);
        assert(ue5::read_bits(bd, 34, q, 1) == 0);
        (void)read_intrepid_guid(bd, 34, q);
        assert(ue5::read_bits(bd, 34, q, 1) == 1);
        assert(ue5::read_sip(bd, 34, q) == 127);
        assert(q == 139);
        assert(ue5::read_bits(bd, 34, q, 127) ==
               ue5::read_bits_at(p127.data(), p127.byte_size(), 0, 127));
        assert(q == 139 + 127);
        assert(q == b127.bit_pos());
    }
    {
        const BunchWriter p128 = props_of_bits(128);
        const BunchWriter b128 = write_subobject_rep_layout_block(comp, p128);
        assert(b128.bit_pos() == 131 + 16 + 128);      // 275: two SIP bytes
        size_t q = 0;
        const uint8_t* bd = b128.data();
        assert(ue5::read_bits(bd, 35, q, 1) == 1);
        assert(ue5::read_bits(bd, 35, q, 1) == 0);
        (void)read_intrepid_guid(bd, 35, q);
        assert(ue5::read_bits(bd, 35, q, 1) == 1);
        assert(ue5::read_sip(bd, 35, q) == 128);
        assert(q == 147);
        assert(ue5::read_bits(bd, 35, q, 128) ==
               ue5::read_bits_at(p128.data(), 16, 0, 128));
        assert(q == b128.bit_pos());
    }
    {
        const BunchWriter p129 = props_of_bits(129);
        const BunchWriter b129 = write_subobject_rep_layout_block(comp, p129);
        assert(b129.bit_pos() == 131 + 16 + 129);      // 276
        size_t q = 0;
        const uint8_t* bd = b129.data();
        assert(ue5::read_bits(bd, 35, q, 1) == 1);
        assert(ue5::read_bits(bd, 35, q, 1) == 0);
        (void)read_intrepid_guid(bd, 35, q);
        assert(ue5::read_bits(bd, 35, q, 1) == 1);
        assert(ue5::read_sip(bd, 35, q) == 129);
        assert(q == 147);
        assert(ue5::read_bits(bd, 35, q, 129) ==
               ue5::read_bits_at(p129.data(), p129.byte_size(), 0, 129));
        assert(q == b129.bit_pos());
    }
    {
        // 16383 bits still encode in two SIP bytes, 16384 needs three.
        const BunchWriter p16383 = props_of_bits(16383);
        const BunchWriter b16383 = write_subobject_rep_layout_block(comp, p16383);
        assert(b16383.bit_pos() == 131 + 16 + 16383);   // 16530
        size_t q = 0;
        const uint8_t* bd = b16383.data();
        assert(ue5::read_bits(bd, b16383.byte_size(), q, 1) == 1);
        assert(ue5::read_bits(bd, b16383.byte_size(), q, 1) == 0);
        (void)read_intrepid_guid(bd, b16383.byte_size(), q);
        assert(ue5::read_bits(bd, b16383.byte_size(), q, 1) == 1);
        assert(ue5::read_sip(bd, b16383.byte_size(), q) == 16383);
        assert(q == 147);
        assert(q == b16383.bit_pos() - 16383);
    }
    {
        const BunchWriter p16384 = props_of_bits(16384);
        const BunchWriter b16384 = write_subobject_rep_layout_block(comp, p16384);
        assert(b16384.bit_pos() == 131 + 24 + 16384);   // 16539: three bytes
        size_t q = 0;
        const uint8_t* bd = b16384.data();
        assert(ue5::read_bits(bd, b16384.byte_size(), q, 1) == 1);
        assert(ue5::read_bits(bd, b16384.byte_size(), q, 1) == 0);
        (void)read_intrepid_guid(bd, b16384.byte_size(), q);
        assert(ue5::read_bits(bd, b16384.byte_size(), q, 1) == 1);
        assert(ue5::read_sip(bd, b16384.byte_size(), q) == 16384);
        assert(q == 155);
        assert(q == b16384.bit_pos() - 16384);
    }

    // The zero GUID is wrapped like any other: a default component is still
    // 128 bits of zeros between the two flag bits and the stably-named bit.
    {
        const BunchWriter props = props_of_bits(8);
        const BunchWriter b = write_subobject_rep_layout_block(zero, props);
        assert(b.bit_pos() == 131 + 8 + 8);            // 147
        const uint8_t* bd = b.data();
        const size_t bl = b.byte_size();
        assert(ue5::read_bits_at(bd, bl, 0, 1) == 1);
        assert(ue5::read_bits_at(bd, bl, 1, 1) == 0);
        for (int i = 2; i < 130; ++i) {
            assert(((bd[i >> 3] >> (i & 7)) & 1) == 0);
        }
        assert(ue5::read_bits_at(bd, bl, 130, 1) == 1);
        size_t q = 0;
        assert(ue5::read_bits(bd, bl, q, 2) == 1);      // [1][0]
        const FIntrepidNetworkGUID rc = read_intrepid_guid(bd, bl, q);
        assert(!rc.is_valid() && rc.is_default());
        assert(ue5::read_bits(bd, bl, q, 1) == 1);
        assert(ue5::read_sip(bd, bl, q) == 8);
        assert(ue5::read_bits(bd, bl, q, 8) == 0x5A);  // the props tail
        assert(q == b.bit_pos());
    }

    // The block is a pure function of its two arguments: same inputs, same
    // bytes, and a different component moves the bytes.
    {
        const BunchWriter props = props_of_bits(64);
        const BunchWriter b1 = write_subobject_rep_layout_block(comp, props);
        const BunchWriter b2 = write_subobject_rep_layout_block(comp, props);
        assert(b1.bit_pos() == b2.bit_pos());
        assert(b1.byte_size() == b2.byte_size());
        for (size_t i = 0; i < b1.byte_size(); ++i) {
            assert(b1.data()[i] == b2.data()[i]);
        }
        const BunchWriter b3 = write_subobject_rep_layout_block(g2, props);
        assert(b3.bit_pos() == b1.bit_pos());
        assert(b3.byte_size() == b1.byte_size());
        size_t q1 = 0, q3 = 0;
        (void)read_intrepid_guid(b1.data(), b1.byte_size(), q1);
        (void)read_intrepid_guid(b3.data(), b3.byte_size(), q3);
        assert(q1 == q3);
        // Byte 0 is [1][0] then ObjectId lo's low six bits: 0x89ABCDEF's low
        // byte 0xEF is 1,1,1,1,0,1 from the LSB up, so 1 | (0x2F << 2) = 0xBD.
        // A different component puts a different six bits there.
        assert(b1.data()[0] == 0xBD);
        assert(b3.data()[0] == 0x05);
        assert(b1.data()[0] != b3.data()[0]);
        assert(ue5::read_bits_at(b3.data(), b3.byte_size(), 2, 64) == 1);
        assert(ue5::read_bits_at(b1.data(), b1.byte_size(), 2, 64) ==
               0x0123456789ABCDEFull);
    }

    // A writer with no properties at all is a legal, well-shaped block.
    {
        const BunchWriter empty;
        assert(empty.bit_pos() == 0);
        const BunchWriter b = write_subobject_rep_layout_block(zero, empty);
        assert(b.bit_pos() == 131 + 8);
        size_t q = 0;
        assert(ue5::read_bits(b.data(), 18, q, 1) == 1);
        assert(ue5::read_bits(b.data(), 18, q, 1) == 0);
        (void)read_intrepid_guid(b.data(), 18, q);
        assert(ue5::read_bits(b.data(), 18, q, 1) == 1);
        assert(ue5::read_sip(b.data(), 18, q) == 0);
        assert(q == b.bit_pos());
    }

    std::cout << "intrepid netguid: 16B guid = u64 object id + u32 server id "
                 "+ u32 randomizer, subobject block 131 + sip + payload bits\n";
    return 0;
}
