// What a position-tracking bit reader owes its callers: the exact value at
// every branch edge, the exact position after every read, and malformed fields
// refused without reading beyond the effective payload.
#include "protocol/wire/packet_reader.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <iostream>
#include <limits>
#include <optional>
#include <string>

using aoc::protocol::wire::PacketReader;

int main() {
    // ── A hand-traced LSB-first buffer ────────────────────────────────────
    // 0xA5 = 1010 0101, 0x0F = 0000 1111, 0xF0 = 1111 0000, 0x01, then 0x80.
    const uint8_t buf[8] = {0xA5, 0x0F, 0xF0, 0x01, 0x00, 0x00, 0x00, 0x80};

    // Construction: the two-argument form defaults effective_bits to byte_len*8.
    PacketReader ctor(buf, 8);
    assert(ctor.pos() == 0);
    assert(ctor.effective_bits() == 64);
    assert(ctor.byte_len() == 8);
    assert(ctor.data() == buf);
    assert(ctor.remaining_bits() == 64);
    assert(!ctor.overflowed());

    // The physical buffer bounds the effective payload, including invalid
    // constructor arguments. A null empty buffer is still a valid empty reader.
    {
        PacketReader oversized(buf, sizeof buf, 100);
        assert(oversized.effective_bits() == sizeof buf * 8 && oversized.overflowed());
        PacketReader null_buffer(nullptr, 1, 8);
        assert(null_buffer.effective_bits() == 0 && null_buffer.overflowed());
        assert(null_buffer.read_uint8() == 0);
        PacketReader null_default(nullptr, 1);
        assert(null_default.effective_bits() == 0 && null_default.overflowed());
        PacketReader empty(nullptr, 0);
        assert(empty.effective_bits() == 0 && !empty.overflowed());
        assert(empty.read_serialize_int(1) == 0 && !empty.overflowed());
        PacketReader huge(buf, std::numeric_limits<size_t>::max());
        assert(huge.effective_bits() == 0 && huge.overflowed());
    }

    // Untrusted widths and cursors cannot wrap into the buffer or shift a
    // value beyond uint64_t. Refused reads leave the cursor unchanged.
    {
        PacketReader r(buf, sizeof buf);
        assert(r.read_bits(65) == 0 && r.pos() == 0 && r.overflowed());
        r.clear_overflow();
        assert(r.read_uint(std::numeric_limits<int>::max()) == 0 && r.pos() == 0 && r.overflowed());
        r.clear_overflow();
        assert(r.read_uint(-1) == 0 && r.pos() == 0 && r.overflowed());
        r.clear_overflow();
        r.set_pos(std::numeric_limits<size_t>::max());
        assert(r.read_bits(8) == 0 && r.pos() == std::numeric_limits<size_t>::max() && r.overflowed());
        r.clear_overflow();
        assert(r.read_serialize_int(15) == 0 && r.pos() == std::numeric_limits<size_t>::max() && r.overflowed());
        r.clear_overflow();
        assert(!r.read_fstring() && r.pos() == std::numeric_limits<size_t>::max() && r.overflowed());
    }

    // Bit order, bit by bit: 0xA5 read LSB-first is 1,0,1,0,0,1,0,1.
    {
        PacketReader bits(buf, 8);
        assert(bits.read_bit() == 1);
        assert(bits.read_bit() == 0);
        assert(bits.read_bit() == 1);
        assert(bits.read_bit() == 0);
        assert(bits.read_bit() == 0);
        assert(bits.read_bit() == 1);
        assert(bits.read_bit() == 0);
        assert(bits.read_bit() == 1);
        assert(bits.pos() == 8);
        assert(!bits.overflowed());
    }

    // Every 4-bit window: the low nibble of each byte first, then the high one.
    {
        static const uint64_t kNibbles[16] = {5, 10, 15, 0, 0, 15, 1, 0,
                                              0, 0,  0,  0, 0, 0,  0, 8};
        PacketReader nib(buf, 8);
        for (int i = 0; i < 16; ++i) {
            assert(nib.read_bits(4) == kNibbles[i]);
            assert(nib.pos() == static_cast<size_t>(4 * (i + 1)));
        }
        assert(nib.pos() == 64);
        assert(nib.remaining_bits() == 0);
        assert(!nib.overflowed());
    }

    // ── read_bits: the bounds check, and the values on both sides of it ────
    {
        PacketReader r(buf, 8);
        assert(r.read_bits(64) == 0x8000000001F00FA5ull);   // the whole buffer, LE
        assert(r.pos() == 64);
        assert(!r.overflowed());
        assert(r.read_bits(1) == 0);       // 64 + 1 > 64
        assert(r.pos() == 64);             // a refused read does not advance
        assert(r.overflowed());
        r.clear_overflow();
        assert(!r.overflowed());

        // Zero width consumes nothing; a negative width is invalid.
        assert(r.read_bits(0) == 0);
        assert(!r.overflowed());
        assert(r.read_bits(-3) == 0);
        assert(r.pos() == 64);
        assert(r.overflowed());
        r.clear_overflow();

        // 60 + 4 == 64 is the last read that fits; 60 + 5 is the first that does not.
        r.set_pos(60);
        assert(r.remaining_bits() == 4);
        assert(r.read_bits(4) == 8);   // bits 60..63 are the high nibble of 0x80
        assert(r.pos() == 64);
        assert(!r.overflowed());
        r.set_pos(60);
        assert(r.read_bits(5) == 0);
        assert(r.pos() == 60);
        assert(r.overflowed());

        r.clear_overflow();
        r.set_pos(65);                     // past the declared end
        assert(r.remaining_bits() == 0);
    }

    // The reader's values agree with the primitive it wraps, off-byte-aligned.
    {
        PacketReader na(buf, 8);
        na.set_pos(3);
        // bits 3..7 of 0xA5 = 10100 -> 20; bits 8..10 of 0x0F = 111 -> 7 << 5.
        assert(na.read_uint8() == 244);
        assert(na.pos() == 11);
        assert(na.read_uint8() == 1);      // bit 11 of 0x0F; 0xF0's low bits are 0
        assert(na.pos() == 19);
        size_t at = 3;
        assert(ue5::read_bits(buf, 8, at, 8) == 244);
        assert(at == 11);
    }

    // ── The width shorthands ──────────────────────────────────────────────
    {
        PacketReader u(buf, 8);
        assert(u.read_uint8() == 0xA5);
        assert(u.read_uint16() == 0xF00F);   // 0x0F | (0xF0 << 8)
        assert(u.read_uint32() == 0x00000001u);
        assert(u.pos() == 56);
        assert(u.remaining_bits() == 8);
        assert(u.read_uint8() == 0x80);
        assert(u.pos() == 64);
        assert(u.read_uint8() == 0);         // 64 + 8 > 64
        assert(u.pos() == 64);
        assert(u.overflowed());
        u.clear_overflow();

        PacketReader w(buf, 8);
        assert(w.read_uint64() == 0x8000000001F00FA5ull);
        assert(w.pos() == 64);
        assert(w.remaining_bits() == 0);
        assert(!w.overflowed());
        assert(w.read_uint8() == 0);
        assert(w.overflowed());

        PacketReader n(buf, 8);
        assert(n.read_uint(1) == 0xA5);
        assert(n.read_uint(2) == 0xF00F);
        assert(n.read_uint(4) == 0x00000001ull);  // read_uint(4) == read_uint32
        assert(n.pos() == 56);
        assert(n.read_uint(0) == 0);              // 0 bytes: no bits, no overflow
        assert(n.pos() == 56);
        assert(!n.overflowed());

        PacketReader n2(buf, 8);
        assert(n2.read_uint(8) == 0x8000000001F00FA5ull);  // == read_uint64
        assert(n2.pos() == 64);
        assert(n2.read_uint(1) == 0);
        assert(n2.overflowed());
    }

    // ── effective_bits is independent of byte_len ─────────────────────────
    {
        PacketReader t(buf, 8, 40);
        assert(t.effective_bits() == 40);
        assert(t.byte_len() == 8);
        assert(t.remaining_bits() == 40);
        assert(t.read_uint32() == 0x01F00FA5);
        assert(t.pos() == 32);
        assert(t.remaining_bits() == 8);
        assert(t.read_uint8() == 0x00);
        assert(t.pos() == 40);
        assert(t.read_bit() == 0);
        assert(t.overflowed());
        assert(t.pos() == 40);

        // A short effective length: 16 + 4 == 20 is the last read that fits.
        PacketReader y(buf, 8, 20);
        assert(y.read_uint16() == 0x0FA5);
        assert(y.pos() == 16);
        assert(y.remaining_bits() == 4);
        assert(y.read_bits(4) == 0);   // the low nibble of 0xF0 is 0
        assert(y.pos() == 20);
        assert(!y.overflowed());
        assert(y.read_bits(1) == 0);
        assert(y.pos() == 20);
        assert(y.overflowed());
    }

    // ── read_serialize_int ────────────────────────────────────────────────
    // max_val <= 1 returns 0 from the primitive without touching a bit.
    {
        PacketReader z(buf, 8);
        assert(z.read_serialize_int(0) == 0);
        assert(z.read_serialize_int(1) == 0);
        assert(z.pos() == 0);
        assert(!z.overflowed());
    }
    // The guard is pos_ >= effective_bits, so zero effective bits refuses.
    {
        PacketReader z2(buf, 8, 0);
        assert(z2.read_serialize_int(15) == 0);
        assert(z2.pos() == 0);
        assert(z2.overflowed());
        // zero-length payload: the same guard
        PacketReader z3(buf, 0);
        assert(z3.byte_len() == 0);
        assert(z3.effective_bits() == 0);
        assert(z3.remaining_bits() == 0);
        assert(z3.read_bit() == 0);
        assert(z3.overflowed());
        assert(z3.pos() == 0);
    }
    // Hand-traced: 0x05 is 1,0,1,0,0,0,0,0.  Against max 255 every mask from
    // 1 to 128 passes the stop test (value + mask stays below 255), so all eight
    // bits are consumed and the value is 1 + 4 == 5.
    {
        const uint8_t one[1] = {0x05};
        PacketReader f(one, 1);
        assert(f.read_serialize_int(255) == 5);
        assert(f.pos() == 8);
        assert(f.remaining_bits() == 0);
        assert(!f.overflowed());
    }
    // The adaptive stop: eight one bits against max 255 stop after seven,
    // because 127 + 128 == 255 is no longer below max.
    {
        const uint8_t ones[2] = {0xFF, 0xFF};
        PacketReader a(ones, 2);
        assert(a.read_serialize_int(255) == 127);
        assert(a.pos() == 7);

        // A read started with one bit left cannot consume the four-bit value.
        PacketReader ov(buf, 8, 1);
        assert(ov.read_serialize_int(15) == 0);
        assert(ov.pos() == 0);
        assert(ov.remaining_bits() == 1);
        assert(ov.overflowed());
    }
    // Writer/reader agreement, with the bit counts traced from the stop rule.
    {
        uint8_t w[8] = {};
        size_t off = 0;
        ue5::write_serialize_int(w, sizeof w, off, 127, 255);
        assert(off == 7);
        PacketReader r1(w, sizeof w, 64);
        assert(r1.read_serialize_int(255) == 127);
        assert(r1.pos() == 7);

        uint8_t w2[8] = {};
        off = 0;
        ue5::write_serialize_int(w2, sizeof w2, off, 128, 255);
        assert(off == 8);
        PacketReader r2(w2, sizeof w2, 64);
        assert(r2.read_serialize_int(255) == 128);
        assert(r2.pos() == 8);

        uint8_t w3[8] = {};
        off = 0;
        ue5::write_serialize_int(w3, sizeof w3, off, 300, 1000);
        // Writer and reader run the same stop rule, so both stop at mask 1024:
        // 300 + 512 == 812 is still below 1000, 300 + 1024 is not.
        assert(off == 10);
        PacketReader r3(w3, sizeof w3, 64);
        assert(r3.read_serialize_int(1000) == 300);
        assert(r3.pos() == 10);

        uint8_t w4[8] = {};
        off = 0;
        ue5::write_serialize_int(w4, sizeof w4, off, 0, 15);
        assert(off == 4);
        PacketReader r4(w4, sizeof w4, 64);
        assert(r4.read_serialize_int(15) == 0);
        assert(r4.pos() == 4);

        uint8_t w5[8] = {};
        off = 0;
        ue5::write_serialize_int(w5, sizeof w5, off, 14, 15);
        assert(off == 4);
        PacketReader r5(w5, sizeof w5, 64);
        assert(r5.read_serialize_int(15) == 14);
        assert(r5.pos() == 4);
    }
    // kMaxPacketBytes is 1028 and the BunchDataBits field is SerializeInt(bits,
    // 1028 * 8): the comment above those constants in ue5_primitives.h says the
    // field takes 14 bits for bunches under 32 data bits and 13 bits otherwise,
    // and 1124 is one of the 13-bit cases.
    {
        assert(ue5::kMaxPacketBytes == 1028);
        assert(ue5::kBunchDataBitsMax == 8224);
        uint8_t w[4] = {};
        size_t off = 0;
        ue5::write_bunch_data_bits(w, sizeof w, off, 1124);
        assert(off == 13);
        PacketReader r(w, sizeof w, 32);
        assert(r.read_serialize_int(ue5::kBunchDataBitsMax) == 1124);
        assert(r.pos() == 13);
        size_t at = 0;
        assert(ue5::read_bunch_data_bits(w, sizeof w, at) == 1124);
        assert(at == 13);
    }

    // ── read_sip ──────────────────────────────────────────────────────────
    // 300 = 44 | (2 << 7): 0x59 with the continuation bit, then 0x04.
    {
        uint8_t s[16] = {};
        size_t off = 0;
        ue5::write_sip(s, sizeof s, off, 300);
        assert(off == 16);
        assert(s[0] == 0x59);
        assert(s[1] == 0x04);
        PacketReader r(s, sizeof s);
        auto v = r.read_sip();
        assert(v.has_value());
        assert(*v == 300);
        assert(r.pos() == 16);
        assert(!r.overflowed());
    }
    // Round trip: the encoded length is exactly the effective length, so every
    // read ends on pos_ == effective_bits_, which is not the overflow case.
    {
        const uint64_t vals[] = {0, 1, 127, 128, 300, 0x0123456789ABCDEFull,
                                 uint64_t{1} << 63, std::numeric_limits<uint64_t>::max()};
        for (const auto value : vals) {
            uint8_t s[16] = {};
            size_t off = 0;
            ue5::write_sip(s, sizeof s, off, value);
            PacketReader r(s, sizeof s, off);
            auto v = r.read_sip();
            assert(v.has_value());
            assert(*v == value);
            assert(r.pos() == off);
            assert(r.remaining_bits() == 0);
            assert(!r.overflowed());
        }
    }
    // Two bytes for the value 1: accepted at exactly 16 effective bits, refused
    // at 15 -- and the refusal rewinds the position to where the read began.
    {
        const uint8_t two[2] = {0x03, 0x00};
        PacketReader a(two, 2, 16);
        auto v1 = a.read_sip();
        assert(v1.has_value());
        assert(*v1 == 1);
        assert(a.pos() == 16);
        assert(a.remaining_bits() == 0);
        assert(!a.overflowed());

        PacketReader b(two, 2, 15);
        assert(!b.read_sip().has_value());
        assert(b.pos() == 0);
        assert(b.overflowed());
        b.clear_overflow();

        // 0xFE is 127 in one byte: the same boundary one byte earlier.
        const uint8_t one[1] = {0xFE};
        PacketReader c(one, 1, 8);
        auto v2 = c.read_sip();
        assert(v2.has_value());
        assert(*v2 == 127);
        assert(c.pos() == 8);
        assert(!c.overflowed());

        PacketReader d(one, 1, 7);
        assert(!d.read_sip().has_value());
        assert(d.pos() == 0);
        assert(d.overflowed());

        // Zero effective bits: there is no complete SIP byte to consume.
        PacketReader e(buf, 8, 0);
        assert(!e.read_sip().has_value());
        assert(e.pos() == 0);
        assert(e.overflowed());
    }
    // Ten continuation bytes cannot be a complete uint64_t. The tenth byte
    // may carry only bit 63, and must terminate, even when more bytes follow.
    {
        uint8_t many[12];
        for (int i = 0; i < 12; ++i) many[i] = 0x01;
        PacketReader r(many, 12, 96);
        auto v = r.read_sip();
        assert(!v.has_value());
        assert(r.pos() == 0);
        assert(r.remaining_bits() == 96);
        assert(r.overflowed());

        many[9] = 0x04;  // payload 2 needs bit 64
        PacketReader high(many, sizeof many);
        assert(!high.read_sip() && high.pos() == 0 && high.overflowed());
        many[9] = 0x02;  // payload 1 fits bit 63
        PacketReader last(many, sizeof many);
        assert(last.read_sip() == (uint64_t{1} << 63));
        assert(last.pos() == 80 && !last.overflowed());
    }
    // A packed integer that does not start on a byte boundary.
    {
        uint8_t s[16] = {};
        size_t off = 3;
        ue5::write_sip(s, sizeof s, off, 300);
        assert(off == 19);
        PacketReader r(s, sizeof s, 64);
        r.set_pos(3);
        auto v = r.read_sip();
        assert(v.has_value());
        assert(*v == 300);
        assert(r.pos() == 19);
    }

    // ── read_fstring ──────────────────────────────────────────────────────
    // save_num = 3: three ASCII bytes, "AB" then the NUL.
    {
        const uint8_t fs_ab[7] = {0x03, 0x00, 0x00, 0x00, 'A', 'B', 0x00};
        PacketReader r(fs_ab, 7);
        auto s = r.read_fstring();
        assert(s.has_value());
        assert(*s == "AB");
        assert(s->size() == 2);
        assert(r.pos() == 56);      // 32-bit header plus three whole bytes
        assert(r.remaining_bits() == 0);
        assert(!r.overflowed());

        // One bit short of the body: reject after the header, before reading text.
        PacketReader r2(fs_ab, 7, 55);
        assert(!r2.read_fstring().has_value());
        assert(r2.overflowed());
        assert(r2.pos() == 32);

        // Exactly 32 effective bits: the header is the last thing that fits.
        PacketReader r3(fs_ab, 7, 32);
        assert(!r3.read_fstring().has_value());
        assert(r3.overflowed());
        assert(r3.pos() == 32);

        // 31 bits is not even the header; nothing is consumed.
        PacketReader r4(fs_ab, 7, 31);
        assert(!r4.read_fstring().has_value());
        assert(r4.overflowed());
        assert(r4.pos() == 0);
    }
    // max_chars: count == max is read, count > max is refused, and that
    // refusal is a size rejection, not an overflow.
    {
        const uint8_t fs_ab[7] = {0x03, 0x00, 0x00, 0x00, 'A', 'B', 0x00};
        PacketReader r1(fs_ab, 7);
        assert(!r1.read_fstring(2).has_value());
        assert(!r1.overflowed());
        assert(r1.pos() == 32);      // the header was consumed before the check

        PacketReader r2(fs_ab, 7);
        auto s = r2.read_fstring(3);
        assert(s.has_value());
        assert(*s == "AB");
        assert(r2.pos() == 56);

        PacketReader r3(fs_ab, 7);
        assert(!r3.read_fstring(0).has_value());
        assert(!r3.overflowed());
        assert(r3.pos() == 32);
    }
    // save_num == 0 is an empty string, not a failure.
    {
        const uint8_t fs_zero[6] = {0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF};
        PacketReader r(fs_zero, 6);
        auto s = r.read_fstring();
        assert(s.has_value());
        assert(s->empty());
        assert(s->size() == 0);
        assert(r.pos() == 32);
        assert(r.remaining_bits() == 16);
        assert(!r.overflowed());

        PacketReader r2(fs_zero, 6, 32);
        auto s2 = r2.read_fstring();
        assert(s2.has_value());
        assert(s2->empty());
        assert(r2.pos() == 32);
        assert(!r2.overflowed());

        PacketReader r3(fs_zero, 6, 31);
        assert(!r3.read_fstring().has_value());
        assert(r3.overflowed());
        assert(r3.pos() == 0);
    }
    // The declared field, including its trailing NUL, is consumed exactly.
    // An embedded NUL cannot make the next field start inside this one.
    {
        const uint8_t fs_pad[10] = {0x05, 0x00, 0x00, 0x00, 'A', 'B', 0x00, 'X', 0x00, 0x5A};
        PacketReader r(fs_pad, sizeof fs_pad);
        auto s = r.read_fstring();
        assert(s.has_value());
        assert(*s == std::string("AB\0X", 4));
        assert(s->size() == 4);
        assert(r.pos() == 72);
        assert(r.read_uint8() == 0x5A);
        assert(!r.overflowed());

        // A declared body without its final NUL is malformed.
        const uint8_t fs_five[9] = {0x05, 0x00, 0x00, 0x00, 'A', 'B', 'C', 'D', 'E'};
        PacketReader r2(fs_five, 9);
        auto s2 = r2.read_fstring();
        assert(!s2.has_value());
        assert(r2.pos() == 72);

        // An early NUL cannot make a truncated declared body succeed.
        const uint8_t fs_short[8] = {0x05, 0x00, 0x00, 0x00, 'A', 'B', 0x00, 'X'};
        PacketReader r3(fs_short, 8, 64);
        auto s3 = r3.read_fstring();
        assert(!s3.has_value());
        assert(r3.pos() == 32);
        assert(r3.overflowed());
    }
    // UCS-2: the count is -save_num, the body includes a final 16-bit NUL, and a code
    // point that is not ASCII becomes '?'.
    {
        const uint8_t fs_w[10] = {0xFD, 0xFF, 0xFF, 0xFF,  // -3
                                  0x41, 0x00, 'B',  0x00,  // U+0041, U+0042
                                  0x00, 0x00};             // U+0000
        PacketReader r(fs_w, 10);
        auto s = r.read_fstring();
        assert(s.has_value());
        assert(*s == "AB");
        assert(s->size() == 2);
        assert(r.pos() == 80);
        assert(r.remaining_bits() == 0);
        assert(!r.overflowed());

        // One 16-bit character short of the declared count.
        PacketReader r2(fs_w, 10, 72);
        assert(!r2.read_fstring().has_value());
        assert(r2.overflowed());
        assert(r2.pos() == 32);

        // 0x00E9 is not < 128, so it is replaced.
        const uint8_t fs_hi[8] = {0xFE, 0xFF, 0xFF, 0xFF, 0xE9, 0x00, 0x00, 0x00};
        PacketReader r3(fs_hi, 8);
        auto s3 = r3.read_fstring();
        assert(s3.has_value());
        assert(*s3 == "?");
        assert(s3->size() == 1);
        assert(r3.pos() == 64);

        // max_chars counts the wide body the same way.
        PacketReader r4(fs_w, 10);
        assert(!r4.read_fstring(2).has_value());
        assert(!r4.overflowed());
        assert(r4.pos() == 32);

        // A wide body needs its final NUL too.
        const uint8_t fs_wn[8] = {0xFE, 0xFF, 0xFF, 0xFF, 'A', 0x00, 'B', 0x00};
        PacketReader r5(fs_wn, 8);
        auto s5 = r5.read_fstring();
        assert(!s5.has_value());
        assert(r5.pos() == 64);
        assert(!r5.overflowed());

        const uint8_t embedded[] = {0xFC, 0xFF, 0xFF, 0xFF, 'A', 0, 0, 0, 'B', 0, 0, 0, 0x5A};
        PacketReader exact(embedded, sizeof embedded);
        assert(exact.read_fstring() == std::string("A\0B", 3));
        assert(exact.pos() == 96 && exact.read_uint8() == 0x5A && !exact.overflowed());

        const uint8_t impossible[] = {0, 0, 0, 0x80};
        PacketReader minimum(impossible, sizeof impossible);
        assert(!minimum.read_fstring() && minimum.pos() == 32 && !minimum.overflowed());
    }
    // The default max_chars of 1024 against a declared count of 1025.
    {
        uint8_t fs_max[1032] = {};
        size_t off = 0;
        ue5::write_bits(fs_max, sizeof fs_max, off, 1025, 32);
        const size_t fs_max_bits = 32 + 1025 * 8;

        PacketReader r1(fs_max, 1032, fs_max_bits);
        assert(!r1.read_fstring().has_value());
        assert(!r1.overflowed());
        assert(r1.pos() == 32);

        PacketReader r2(fs_max, 1032, fs_max_bits);
        auto s = r2.read_fstring(1025);
        assert(s.has_value());
        assert(s->size() == 1024);
        assert(s->find_first_not_of('\0') == std::string::npos);
        assert(r2.pos() == fs_max_bits);
        assert(r2.remaining_bits() == 0);
        assert(!r2.overflowed());
    }
    // A string header that does not start on a byte boundary: the text does
    // not depend on the alignment, the position arithmetic does.
    {
        uint8_t s[16] = {};
        size_t off = 5;
        ue5::write_bits(s, sizeof s, off, 3, 32);
        ue5::write_bits(s, sizeof s, off, 'A', 8);
        ue5::write_bits(s, sizeof s, off, 'B', 8);
        ue5::write_bits(s, sizeof s, off, 0, 8);
        assert(off == 61);
        PacketReader r(s, 16, 128);
        r.set_pos(5);
        auto v = r.read_fstring();
        assert(v.has_value());
        assert(*v == "AB");
        assert(r.pos() == 61);
    }

    // ── save / restore: the lookahead pattern parse_bunch_header uses ──────
    {
        PacketReader p(buf, 8);
        assert(p.read_uint8() == 0xA5);
        PacketReader::Snapshot snap = p.save();
        assert(snap.pos == 8);
        assert(!snap.overflowed);
        assert(p.read_uint32() == 0x0001F00F);
        assert(p.pos() == 40);
        p.restore(snap);
        assert(p.pos() == 8);
        assert(p.read_uint8() == 0x0F);
        assert(p.pos() == 16);

        // The flag rides back with the position.
        PacketReader q(buf, 8);
        q.set_pos(64);
        assert(q.read_bit() == 0);
        assert(q.overflowed());
        PacketReader::Snapshot failed = q.save();
        assert(failed.pos == 64);
        assert(failed.overflowed);
        q.clear_overflow();
        assert(!q.overflowed());
        q.restore(failed);
        assert(q.overflowed());
        assert(q.pos() == 64);

        // A snapshot taken before a failed batch, restored onto a clean reader.
        PacketReader lk(buf, 8);
        PacketReader::Snapshot start = lk.save();
        assert(lk.read_uint64() == 0x8000000001F00FA5ull);
        assert(lk.read_bit() == 0);
        assert(lk.overflowed());
        lk.restore(start);
        assert(lk.pos() == 0);
        assert(lk.remaining_bits() == 64);
        assert(!lk.overflowed());
        assert(lk.read_uint64() == 0x8000000001F00FA5ull);
        assert(lk.pos() == 64);

        // Snapshot is the public aggregate the class itself hands out.
        PacketReader h(buf, 8);
        h.restore(PacketReader::Snapshot{24, true});
        assert(h.pos() == 24);
        assert(h.overflowed());
        assert(h.read_uint8() == 0x01);
        assert(h.pos() == 32);
        h.restore(PacketReader::Snapshot{0, false});
        assert(h.pos() == 0);
        assert(!h.overflowed());
        assert(h.read_uint8() == 0xA5);
    }

    std::cout << "packet_reader: 64-bit LSB-first window, SerializeInt 255, "
                 "SIP 300, FString save_num 3 and -3\n";
    return 0;
}
