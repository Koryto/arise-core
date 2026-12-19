// BunchWriter bit accounting: every width, every branch and the exact byte a
// reader sees -- the writer alone never trusts its own output.
#include "protocol/emit/bunch_writer.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

using aoc::protocol::emit::BunchWriter;

// Read `n_bits` at a fixed offset with the independent reader, without
// moving anything: writers and readers are separate implementations.
static uint64_t peek(const BunchWriter& w, size_t bit_off, int n_bits) {
    size_t at = bit_off;
    return ue5::read_bits(w.data(), w.byte_size(), at, n_bits);
}

int main() {
    // ── a fresh writer holds nothing, but has already reserved ─────────
    BunchWriter w;
    assert(w.bit_pos() == 0u);
    assert(w.byte_size() == 0u);
    assert(w.bytes().empty());
    assert(w.bytes().capacity() >= 512u);   // the ctor's default reserve
    assert(w.data() == w.bytes().data());
    BunchWriter tight(7);
    assert(tight.bit_pos() == 0u);
    assert(tight.byte_size() == 0u);
    assert(tight.bytes().capacity() >= 7u);

    // ── write_bit: truthiness, one bit, nothing else ───────────────────
    BunchWriter bits;
    bits.write_bit(0);
    bits.write_bit(1);
    bits.write_bit(2);          // not the low bit: any non-zero is one
    bits.write_bit(-1);
    bits.write_bit(0x7f);
    assert(bits.bit_pos() == 5u);
    assert(peek(bits, 0, 1) == 0u);
    assert(peek(bits, 1, 1) == 1u);
    assert(peek(bits, 2, 1) == 1u);
    assert(peek(bits, 3, 1) == 1u);
    assert(peek(bits, 4, 1) == 1u);
    assert(peek(bits, 0, 5) == 30u);
    assert(bits.byte_size() == 1u);
    assert(bits.bytes()[0] == 0x1eu);      // b0..b4 = 0,1,1,1,1
    assert(bits.bytes().size() == 5u);     // (5+7)/8 + 4 slack
    for (size_t i = bits.byte_size(); i < bits.bytes().size(); ++i)
        assert(bits.bytes()[i] == 0u);     // the padding is zeroed

    // ── write_bits: exactly n_bits, LSB-first, zeroing the rest ────────
    BunchWriter w3;
    w3.write_bits(0b101u, 3);
    w3.write_bits(0xffu, 4);               // four bits only; bit 7 stays 0
    assert(w3.bit_pos() == 7u);
    assert(w3.byte_size() == 1u);
    assert(peek(w3, 0, 3) == 5u);
    assert(peek(w3, 3, 4) == 0xfu);
    assert(peek(w3, 7, 1) == 0u);
    assert(peek(w3, 0, 8) == 0x7du);
    assert(w3.bytes().size() == 5u);

    BunchWriter w4;
    w4.write_bits(0xffffffffffffffffULL, 64);
    assert(w4.bit_pos() == 64u);
    assert(w4.byte_size() == 8u);
    for (size_t i = 0; i < 8; ++i) assert(w4.bytes()[i] == 0xffu);
    assert(w4.bytes().size() == 12u);      // (64+7)/8 + 4

    BunchWriter w0;
    w0.write_bits(0xffu, 0);               // a zero-width write emits nothing
    assert(w0.bit_pos() == 0u);
    assert(w0.byte_size() == 0u);
    assert(w0.bytes().size() == 4u);       // (0+7)/8 + 4: it still reserves
    w0.write_bit(1);
    assert(w0.bit_pos() == 1u);

    BunchWriter w5;                         // value bits above n_bits are dropped
    w5.write_bits(0xffffffffu, 3);
    assert(peek(w5, 0, 3) == 7u);
    assert(peek(w5, 3, 5) == 0u);

    // ── the fixed-width helpers concatenate little-endian ──────────────
    BunchWriter ints;
    ints.write_uint8(0xa5u);
    ints.write_uint16(0xbeefu);
    ints.write_uint32(0xdeadbeefu);
    ints.write_uint64(0x0123456789abcdefULL);
    static const uint8_t kFixed[15] = {0xa5, 0xef, 0xbe, 0xef, 0xbe, 0xad, 0xde,
                                       0xef, 0xcd, 0xab, 0x89, 0x67, 0x45, 0x23,
                                       0x01};
    assert(ints.bit_pos() == 8u + 16u + 32u + 64u);
    assert(ints.byte_size() == 15u);
    assert(std::memcmp(ints.data(), kFixed, 15) == 0);
    assert(peek(ints, 0, 8) == 0xa5u);
    assert(peek(ints, 8, 16) == 0xbeefu);
    assert(peek(ints, 24, 32) == 0xdeadbeefu);
    assert(peek(ints, 56, 64) == 0x0123456789abcdefULL);
    assert(ints.bytes().size() == 19u);    // (120+7)/8 + 4

    BunchWriter sgn;                        // int32 is two's complement, 32 wide
    sgn.write_int32(-1);
    sgn.write_int32(-7);
    sgn.write_int32(0);
    assert(sgn.bit_pos() == 96u);
    assert(peek(sgn, 0, 32) == 0xffffffffu);
    assert(peek(sgn, 32, 32) == 0xfffffff9u);
    assert(peek(sgn, 64, 32) == 0u);

    // ── floats: the bits as they lie in memory, not a conversion ───────
    BunchWriter fl;
    fl.write_float(1.0f);                   // IEEE-754 binary32
    fl.write_float(-0.0f);
    fl.write_float(1.5f);
    fl.write_double(1.0);
    fl.write_double(-2.5);
    assert(fl.bit_pos() == 32u * 3u + 64u * 2u);
    assert(peek(fl, 0, 32) == 0x3f800000u);
    assert(peek(fl, 32, 32) == 0x80000000u);
    assert(peek(fl, 64, 32) == 0x3fc00000u);
    assert(peek(fl, 96, 64) == 0x3ff0000000000000ULL);
    assert(peek(fl, 160, 64) == 0xc004000000000000ULL);
    float back_f = 0.0f;
    const uint32_t raw_f = static_cast<uint32_t>(peek(fl, 64, 32));
    std::memcpy(&back_f, &raw_f, sizeof(back_f));
    assert(back_f == 1.5f);
    double back_d = 0.0;
    const uint64_t raw_d = peek(fl, 96, 64);
    std::memcpy(&back_d, &raw_d, sizeof(back_d));
    assert(back_d == 1.0);

    const float twelfth = 0.125f;            // write_float(x) == write_uint32(bits)
    uint32_t twelfth_bits = 0;
    std::memcpy(&twelfth_bits, &twelfth, sizeof(twelfth_bits));
    BunchWriter fa, fb;
    fa.write_float(twelfth);
    fb.write_uint32(twelfth_bits);
    assert(fa.bit_pos() == 32u);
    assert(std::memcmp(fa.data(), fb.data(), 4) == 0);

    // ── write_sip: 7 data bits per byte, 1..10 bytes ───────────────────
    BunchWriter sip;
    sip.write_sip(0);
    sip.write_sip(1);
    sip.write_sip(127);
    assert(sip.bit_pos() == 24u);
    assert(sip.bytes()[0] == 0x00u);        // 0      -> one byte, no continuation
    assert(sip.bytes()[1] == 0x02u);        // 1      -> 1 << 1
    assert(sip.bytes()[2] == 0xfeu);        // 127    -> 0x7f << 1
    assert(sip.bytes().size() == 16u);      // (16+80+7)/8 + 4
    assert(sip.byte_size() == 3u);

    BunchWriter sip2;
    sip2.write_sip(128);
    assert(sip2.bit_pos() == 16u);
    assert(sip2.bytes()[0] == 0x01u);       // 0 << 1 | continuation
    assert(sip2.bytes()[1] == 0x02u);
    assert(sip2.bytes().size() == 14u);     // (80+7)/8 + 4

    BunchWriter sip3;
    sip3.write_sip(300);
    assert(sip3.bit_pos() == 16u);
    assert(sip3.bytes()[0] == 0x59u);       // (300 & 0x7f) << 1 | 1
    assert(sip3.bytes()[1] == 0x04u);       // (300 >> 7) << 1

    BunchWriter sip4;
    sip4.write_sip(0xffffffffffffffffULL);
    assert(sip4.bit_pos() == 80u);          // the 10-byte ceiling
    assert(sip4.byte_size() == 10u);
    for (size_t i = 0; i < 9; ++i) assert(sip4.bytes()[i] == 0xffu);
    assert(sip4.bytes()[9] == 0x02u);       // the lone 64th bit
    assert(sip4.bytes().size() == 14u);

    struct SipCase { uint64_t value; size_t bytes; };
    // bytes = ceil(bits/7), never fewer than 1: 0..127 -> 1, 128..16383 -> 2,
    // 32 and 33 bits -> 5, 64 bits -> 10.
    const SipCase kSip[] = {{0, 1}, {1, 1}, {127, 1}, {128, 2}, {300, 2},
                            {16383, 2}, {0xffffffffULL, 5}, {0x1ffffffffULL, 5},
                            {0xffffffffffffffffULL, 10}};
    for (const SipCase& c : kSip) {
        BunchWriter s;
        s.write_sip(c.value);
        size_t at = 0;
        assert(ue5::read_sip(s.data(), s.byte_size(), at) == c.value);
        // The reader never comes up short of the writer: the final varint byte
        // is either even (it stops there) or odd (it reads one more zero byte).
        assert(at >= s.bit_pos());
        assert(s.bit_pos() == c.bytes * 8u);
        assert(s.byte_size() == c.bytes);
    }

    // ── write_serialize_int: 0 bits when the bound admits nothing ──────
    BunchWriter si0;
    si0.write_serialize_int(5u, 1u);
    si0.write_serialize_int(6u, 0u);
    assert(si0.bit_pos() == 0u);
    assert(si0.byte_size() == 0u);
    assert(si0.bytes().size() == 8u);       // capacity is still reserved
    size_t zero = 0;
    assert(ue5::read_serialize_int(si0.data(), si0.byte_size(), zero, 1u) == 0u);
    assert(zero == 0u);                     // the reader consumes nothing

    BunchWriter si;
    si.write_serialize_int(0u, 256u);
    assert(si.bit_pos() == 8u);
    assert(si.byte_size() == 1u);
    assert(peek(si, 0, 8) == 0u);
    assert(si.bytes().size() == 8u);        // (32+7)/8 + 4

    // One bit per mask while new_val + mask < max_val, hand-traced.
    struct IntCase { uint32_t value; uint32_t max_val; size_t bits; uint64_t back; };
    const IntCase kInt[] = {
        {0, 2, 1, 0},          // mask 1 only
        {1, 2, 1, 1},
        {0, 3, 2, 0},          // masks 1, 2
        {2, 3, 2, 2},
        {1, 255, 8, 1},        // masks 1..128, the low bit alone
        {0, 255, 8, 0},
        {254, 255, 8, 254},
        {0, 256, 8, 0},
        {255, 256, 8, 255},
        {256, 256, 8, 0},      // value == max_val: the last mask is lost
        {255, 1024, 10, 255},  // stops at mask 1024, top bit written as 0
        {1023, 1024, 10, 1023},
    };
    for (const IntCase& c : kInt) {
        BunchWriter s;
        s.write_serialize_int(c.value, c.max_val);
        assert(s.bit_pos() == c.bits);
        size_t at = 0;
        assert(ue5::read_serialize_int(s.data(), s.byte_size(), at, c.max_val) == c.back);
        assert(at == c.bits);
        assert(ue5::serialize_int_bit_count(c.value, c.max_val) == c.bits);
    }
    // 0x7fffffff + 0x80000000 == max_val, so the 31st mask is never written:
    // 31 bits, and the top bit of a 32-bit range is unreachable.
    BunchWriter wide;
    wide.write_serialize_int(0xffffffffu, 0xffffffffu);
    assert(wide.bit_pos() == 31u);
    assert(ue5::serialize_int_bit_count(0xffffffffu, 0xffffffffu) == 31u);
    size_t wide_at = 0;
    assert(ue5::read_serialize_int(wide.data(), wide.byte_size(), wide_at, 0xffffffffu)
           == 0x7fffffffu);
    assert(wide_at == 31u);

    // ── write_fstring_ansi: int32 length that counts the terminator ────
    BunchWriter fs;
    fs.write_fstring_ansi("");
    assert(fs.bit_pos() == 40u);             // 32 + one NUL
    assert(peek(fs, 0, 32) == 1u);
    assert(peek(fs, 32, 8) == 0u);
    assert(fs.byte_size() == 5u);
    assert(fs.bytes().size() == 9u);         // (33+7)/8 + 4

    BunchWriter fs2;
    fs2.write_fstring_ansi("Hi");
    assert(fs2.bit_pos() == 32u + 8u * 3u);
    assert(peek(fs2, 0, 32) == 3u);          // size + 1
    assert(peek(fs2, 32, 8) == static_cast<uint64_t>('H'));
    assert(peek(fs2, 40, 8) == static_cast<uint64_t>('i'));
    assert(peek(fs2, 48, 8) == 0u);
    assert(fs2.byte_size() == 7u);

    // length + NUL, for every size across a byte boundary
    for (size_t n = 0; n <= 9; ++n) {
        BunchWriter s;
        s.write_fstring_ansi(std::string(n, 'x'));
        assert(s.bit_pos() == 32u + 8u * (n + 1u));
        assert(s.byte_size() == 4u + n + 1u);
        assert(peek(s, 0, 32) == n + 1u);
        assert(peek(s, 32u + 8u * n, 8) == 0u);
    }
    BunchWriter hi;
    hi.write_fstring_ansi("\xC3\xA9");        // "é": not ASCII, so the wide path (-2, U+00E9, NUL)
    assert(peek(hi, 0, 32) == static_cast<uint32_t>(-2));
    assert(peek(hi, 32, 16) == 0xE9u);
    assert(peek(hi, 48, 16) == 0u);
    assert(hi.bit_pos() == 64u);

    // ── write_fname_string: [0][FString][int32 number] ────────────────
    BunchWriter fn;
    fn.write_fname_string("None");
    assert(fn.bit_pos() == 1u + 32u + 5u * 8u + 32u);
    assert(fn.byte_size() == 14u);
    assert(fn.bytes().size() == 18u);        // (105+7)/8 + 4
    assert(peek(fn, 0, 1) == 0u);            // not one of the hardcoded ENames
    assert(peek(fn, 1, 32) == 5u);           // "None" + NUL
    assert(peek(fn, 33, 8) == static_cast<uint64_t>('N'));
    assert(peek(fn, 57, 8) == static_cast<uint64_t>('e'));
    assert(peek(fn, 65, 8) == 0u);           // the FString terminator
    assert(peek(fn, 73, 32) == 0u);          // the default number

    BunchWriter fn2;
    fn2.write_fname_string("Foo", -3);
    assert(fn2.bit_pos() == 1u + 32u + 4u * 8u + 32u);
    assert(fn2.byte_size() == 13u);
    assert(peek(fn2, 0, 1) == 0u);
    assert(peek(fn2, 1, 32) == 4u);          // "Foo" + NUL
    assert(peek(fn2, 33, 8) == static_cast<uint64_t>('F'));
    assert(peek(fn2, 57, 8) == 0u);
    assert(peek(fn2, 65, 32) == 0xfffffffdu);

    // ── write_bytes: whole bytes, and growth past the reserve ──────────
    const uint8_t kBytes[4] = {0xde, 0xad, 0xbe, 0xef};
    BunchWriter wb;
    wb.write_bytes(kBytes, 4);
    assert(wb.bit_pos() == 32u);
    assert(wb.byte_size() == 4u);
    assert(std::memcmp(wb.data(), kBytes, 4) == 0);
    wb.write_bytes(kBytes, 0);               // nothing at all
    assert(wb.bit_pos() == 32u);
    assert(wb.bytes().size() == 8u);         // (32+7)/8 + 4

    std::vector<uint8_t> big(1000);
    for (size_t i = 0; i < big.size(); ++i)
        big[i] = static_cast<uint8_t>(i * 7u + 3u);
    BunchWriter grow;                        // 1000 bytes > the 512 reserve
    grow.write_bytes(big.data(), big.size());
    assert(grow.bit_pos() == 8000u);
    assert(grow.byte_size() == 1000u);
    assert(std::memcmp(grow.data(), big.data(), 1000) == 0);
    assert(grow.bytes().size() == 1004u);    // (8000+7)/8 + 4
    BunchWriter from_nothing(1);             // no reserve at all
    from_nothing.write_bytes(big.data(), big.size());
    assert(from_nothing.bit_pos() == 8000u);
    assert(std::memcmp(from_nothing.data(), big.data(), 1000) == 0);

    // ── write_bit_range copies bits, at any source alignment ───────────
    const uint8_t kSrc[16] = {0x01, 0x82, 0x34, 0xab, 0xcd, 0xef, 0x10, 0x32,
                              0x54, 0x76, 0x98, 0xba, 0xdc, 0xfe, 0x0f, 0xf0};
    BunchWriter whole;
    whole.write_bit_range(kSrc, 0, 128);
    assert(whole.bit_pos() == 128u);
    assert(whole.byte_size() == 16u);
    assert(std::memcmp(whole.data(), kSrc, 16) == 0);   // == write_bytes
    const int kOffs[] = {0, 1, 3, 7, 8, 9, 15};
    for (int off : kOffs) {
        BunchWriter r;
        r.write_bit_range(kSrc, static_cast<size_t>(off), 37);
        assert(r.bit_pos() == 37u);
        assert(r.byte_size() == 5u);
        assert(peek(r, 0, 37) ==
               ue5::read_bits_at(kSrc, 16, static_cast<size_t>(off), 37));
    }
    BunchWriter two;                         // chunks in sequence are one range
    two.write_bit_range(kSrc, 0, 11);
    two.write_bit_range(kSrc, 11, 26);
    BunchWriter one;
    one.write_bit_range(kSrc, 0, 37);
    assert(two.bit_pos() == one.bit_pos());
    assert(std::memcmp(two.data(), one.data(), 5) == 0);
    BunchWriter none;
    none.write_bit_range(kSrc, 64, 0);
    assert(none.bit_pos() == 0u);
    assert(none.byte_size() == 0u);

    // ── splice_bytes_at_bit is that same copy ──────────────────────────
    BunchWriter s1, s2;
    s1.write_bit_range(kSrc, 24, 51);
    s2.splice_bytes_at_bit(kSrc, 24, 51);
    assert(s1.bit_pos() == 51u);
    assert(s2.bit_pos() == 51u);
    assert(std::memcmp(s1.data(), s2.data(), 7) == 0);
    BunchWriter head, head_ref;
    head.write_bit_range(kSrc, 0, 24);
    head.splice_bytes_at_bit(kSrc, 24, 51);
    head_ref.write_bit_range(kSrc, 0, 75);
    assert(head.bit_pos() == 75u);
    assert(std::memcmp(head.data(), head_ref.data(), 10) == 0);

    // ── overwrite_bits patches in place and leaves the cursor alone ────
    BunchWriter patch;
    patch.write_uint32(0u);
    assert(patch.bit_pos() == 32u);
    patch.overwrite_bits(0, 0xdeadbeefu, 32);
    assert(patch.bit_pos() == 32u);          // the cursor did not move
    assert(patch.byte_size() == 4u);
    assert(patch.bytes()[0] == 0xefu);
    assert(patch.bytes()[1] == 0xbeu);
    assert(patch.bytes()[2] == 0xadu);
    assert(patch.bytes()[3] == 0xdeu);
    patch.overwrite_bits(4, 0x0u, 4);        // one nibble, not the whole byte
    assert(peek(patch, 0, 32) == 0xdeadbe0fu);
    assert(patch.bytes()[0] == 0x0fu);
    assert(patch.bytes()[3] == 0xdeu);
    patch.overwrite_bits(31, 0x0u, 1);       // the top bit of the same word
    // 0xde = 1101_1110; clearing bit 7 leaves 0x5e, so the word is 0x5eadbe0f.
    assert(peek(patch, 0, 32) == 0x5eadbe0fu);
    assert(patch.bytes()[0] == 0x0fu);       // only the top bit moved
    assert(patch.bytes()[1] == 0xbeu);
    assert(patch.bytes()[2] == 0xadu);
    assert(patch.bytes()[3] == 0x5eu);
    assert(patch.bit_pos() == 32u);
    patch.overwrite_bits(0, 0x0u, 0);        // a no-op patch
    assert(peek(patch, 0, 32) == 0x5eadbe0fu);

    // Patching a field of an already-encoded stream, as npc_emitter does.
    // write_sip(0x1234) emits 69 48; overwriting the 8 bits at [8,16) with 0x78
    // puts exactly the second byte write_sip(0x1e34) emits, and leaves the
    // 32-bit word that follows alone.
    BunchWriter a2, b2;
    a2.write_sip(0x1234u);
    a2.write_uint32(0x11111111u);
    assert(a2.bit_pos() == 48u);
    assert(a2.bytes()[0] == 0x69u && a2.bytes()[1] == 0x48u);
    assert(a2.bytes()[2] == 0x11u);
    b2.write_sip(0x1e34u);
    b2.write_uint32(0x11111111u);
    assert(b2.bit_pos() == 48u);
    assert(b2.bytes()[0] == 0x69u && b2.bytes()[1] == 0x78u);
    a2.overwrite_bits(8, 0x78u, 8);
    assert(a2.bit_pos() == 48u);            // still 48 after the patch
    assert(std::memcmp(a2.data(), b2.data(), 6) == 0);
    size_t sip_at = 0;
    assert(ue5::read_sip(a2.data(), a2.byte_size(), sip_at) == 0x1e34u);
    assert(sip_at == 16u);
    // the 32-bit word behind the varint was not disturbed
    size_t word_at = 16;
    assert(ue5::read_bits(a2.data(), a2.byte_size(), word_at, 32) == 0x11111111u);
    assert(word_at == 48u);

    // ── reset: the cursor and the bytes go, the allocation stays ───────
    BunchWriter r;
    r.write_bytes(kBytes, 4);
    const size_t cap = r.bytes().capacity();
    r.reset();
    assert(r.bit_pos() == 0u);
    assert(r.byte_size() == 0u);
    assert(r.bytes().empty());
    assert(r.bytes().capacity() == cap);     // the allocation is reused
    r.write_bit(1);
    assert(r.bit_pos() == 1u);
    assert(r.bytes()[0] == 0x01u);           // no stale bits survive
    assert(r.bytes().size() == 5u);

    // ── byte_size is the ceiling of bit_pos, at every boundary ────────
    const size_t kEdges[][2] = {{0, 0},  {1, 1},   {7, 1},   {8, 1},   {9, 2},
                                {15, 2}, {16, 2},  {17, 3},  {63, 8},  {64, 8},
                                {65, 9}, {71, 9},  {72, 9}};
    for (const auto& e : kEdges) {
        BunchWriter e1;
        for (size_t i = 0; i < e[0]; ++i) e1.write_bit(static_cast<int>(i & 1u));
        assert(e1.bit_pos() == e[0]);
        assert(e1.byte_size() == e[1]);
    }

    // ── the sum of the parts is the whole ──────────────────────────────
    BunchWriter bunch;
    bunch.write_bit(1);                      // a rep layout stream
    bunch.write_bit(1);                      // the channel's actor itself
    bunch.write_sip(33);                     // 33 payload bits follow
    bunch.write_bit(0);                      // checksums off
    bunch.write_sip(23);                     // a handle
    bunch.write_double(0.5);
    bunch.write_sip(0);                      // end of the stream
    // 1 + 1 + 8 (sip 33) + 1 + 8 (sip 23) + 64 + 8 (sip 0) = 91
    assert(bunch.bit_pos() == 1u + 1u + 8u + 1u + 8u + 64u + 8u);
    assert(bunch.bit_pos() == 91u);
    assert(bunch.byte_size() == 12u);        // (91+7)/8
    size_t at = 0;
    assert(ue5::read_bits(bunch.data(), bunch.byte_size(), at, 1) == 1u);
    assert(ue5::read_bits(bunch.data(), bunch.byte_size(), at, 1) == 1u);
    assert(ue5::read_sip(bunch.data(), bunch.byte_size(), at) == 33u);
    assert(ue5::read_bits(bunch.data(), bunch.byte_size(), at, 1) == 0u);
    assert(ue5::read_sip(bunch.data(), bunch.byte_size(), at) == 23u);
    const uint64_t raw_t = ue5::read_bits(bunch.data(), bunch.byte_size(), at, 64);
    double t_back = 0.0;
    std::memcpy(&t_back, &raw_t, sizeof(t_back));
    assert(t_back == 0.5);
    assert(ue5::read_sip(bunch.data(), bunch.byte_size(), at) == 0u);
    assert(at == bunch.bit_pos());           // the reader consumed it all
    for (size_t i = bunch.byte_size(); i < bunch.bytes().size(); ++i)
        assert(bunch.bytes()[i] == 0u);

    std::cout << "test_bunch_writer: ok -- 91-bit bunch, byte_size "
              << bunch.byte_size() << ", " << sip4.bit_pos() << "-bit sip ceiling\n";
    return 0;
}
