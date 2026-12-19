// ============================================================================
//  tests/test_packet_parser_edges.cpp
//
//  Branch-edge test for protocol/wire/packet_parser: pins the exact bit layout
//  of parse_static_name and of the reliable-bunch ChSequence field, so the
//  10-vs-11-bit ChSequence width, the is_hardcoded flag on the EName path, the
//  FName-number suffix rule and the declared ParsedName defaults are all
//  observed at the exact value, not just "it did not crash".
// ============================================================================
#include "protocol/wire/packet_parser.h"
#include "protocol/wire/packet_reader.h"

#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#undef NDEBUG
#include <cassert>

using namespace aoc::protocol::wire;

namespace {

// A writer that mirrors ue5::read_bits' LSB-first bit addressing exactly, so
// any field written here reads back byte-for-byte (even across an unaligned
// bit offset -- read_bits indexes (bit_off + i) % 8, exactly as write_bits).
struct BitWriter {
    std::vector<uint8_t> buf;
    size_t pos = 0;

    BitWriter() : buf(64, 0) {}

    void bit(int v) { ue5::write_bits(buf.data(), buf.size(), pos, v ? 1 : 0, 1); }
    void bits(uint64_t v, int n) { ue5::write_bits(buf.data(), buf.size(), pos, v, n); }
    void sip(uint64_t v) { ue5::write_sip(buf.data(), buf.size(), pos, v); }
    void uint32(uint32_t v) { ue5::write_bits(buf.data(), buf.size(), pos, v, 32); }
    void serialize_int(uint32_t v, uint32_t max_val) {
        ue5::write_serialize_int(buf.data(), buf.size(), pos, v, max_val);
    }
    // Mirrors PacketReader::read_fstring's ASCII path: int32 save_num = the
    // character count INCLUDING the NUL, then that many raw bytes; the reader
    // stops at the NUL and the position lands just past it.
    void fstring_ascii(const std::string& s) {
        uint32(static_cast<uint32_t>(s.size() + 1));
        for (char c : s) bits(static_cast<uint8_t>(c), 8);
        bits(0, 8);
    }
};

constexpr size_t kEffectiveBits = 320;  // 320 < 512, all of it inside the buffer

}  // namespace

int main() {
    // ── parse_static_name: the hardcoded (EName) branch ─────────────────────
    // One '1' bit (is_hardcoded) then a one-byte SIP (102 < 128, so the byte
    // is 102 << 1 with the continuation bit clear). Both members the EName
    // branch does NOT write must come from the declared defaults.
    {
        BitWriter w;
        w.bit(1);      // is_hardcoded = 1   -> 1
        w.sip(102);    // SerializeIntPacked -> 9

        PacketReader r(w.buf.data(), w.buf.size(), kEffectiveBits);
        auto n = parse_static_name(r);
        assert(n.has_value());
        if (n) {
            assert(n->is_hardcoded);                 // the EName branch is hardcoded
            assert(n->ename_index == 102u);
            assert(n->resolved == "EName[102]");
            assert(n->fstring_text.empty());         // untouched default
            assert(n->fname_number == 0);             // untouched default
        }
        assert(r.pos() == 9);                         // 1 bit + one SIP byte
        assert(!r.overflowed());
    }

    // ── parse_static_name: the dynamic (FString) branch, number != 0 ─────────
    // num != 0 is the only case in which the "_N" suffix is appended, so the
    // suffix is a real assertion rather than an artefact of a non-zero name.
    {
        BitWriter w;
        w.bit(0);                    // is_hardcoded = 0        -> 1
        w.fstring_ascii("ab");        // save_num 3 + "ab\0"     -> 57
        w.uint32(5);                  // FName number            -> 89

        PacketReader r(w.buf.data(), w.buf.size(), kEffectiveBits);
        auto n = parse_static_name(r);
        assert(n.has_value());
        if (n) {
            assert(!n->is_hardcoded);
            assert(n->fstring_text == "ab");   // the raw form, no suffix folded in
            assert(n->fname_number == 5);
            assert(n->resolved == "ab_5");     // number != 0 -> "name_N"
            assert(n->ename_index == 0);       // untouched default
        }
        assert(r.pos() == 89);
        assert(!r.overflowed());
    }

    // ── parse_static_name: the dynamic branch, number == 0 ──────────────────
    // The mirror of the case above: with num == 0 the resolved form is the
    // FString alone -- the suffix branch must NOT be taken.
    {
        BitWriter w;
        w.bit(0);                    // is_hardcoded = 0        -> 1
        w.fstring_ascii("ab");        // save_num 3 + "ab\0"     -> 57
        w.uint32(0);                  // FName number            -> 89

        PacketReader r(w.buf.data(), w.buf.size(), kEffectiveBits);
        auto n = parse_static_name(r);
        assert(n.has_value());
        if (n) {
            assert(!n->is_hardcoded);
            assert(n->fname_number == 0);
            assert(n->resolved == "ab");        // number == 0 -> no "_0" suffix
            assert(n->fstring_text == "ab");
        }
        assert(r.pos() == 89);
    }

    // ── parse_bunch_header: ChSequence sits exactly where the fixed widths say
    // Field widths, hand-traced from parse_bunch_header's read order:
    //   bControl 1 + bIsReplicationPaused 1 + bReliable 1 = 3
    //   ChIndex SIP(19)                                       = 8  -> 11
    //   bHasPackageMapExports/bHasMustBeMappedGUIDs/bPartial    = 3  -> 14
    //   ChSequence = SerializeInt(value, MAX_CHSEQ)
    //   bIsHardcoded 1 + EName SIP(102)                        = 9  -> 33
    //   BunchDataBits = SerializeInt(27, MAX_PKT_BITS)         = 14 -> 47
    // The ChSequence field is written as ten zero bits because
    // serialize_int_bit_count(0, 1024) == 10: read_serialize_int stops once
    // value + mask >= max_val, and 0 + 512 < 1024 while 0 + 1024 is not. The
    // single '1' written after them is the is_hardcoded bit, NOT an 11th
    // ChSequence bit -- MAX_CHSEQ is 1024, whose value range stops at 1023.
    {
        BitWriter w;
        w.bit(0);                              // bControl            -> 1
        w.bit(0);                              // bIsReplicationPaused -> 2
        w.bit(1);                              // bReliable           -> 3
        w.sip(19);                             // ChIndex 19          -> 11
        w.bit(0); w.bit(0); w.bit(0);          // three flags         -> 14
        w.bits(0, 10);                         // ChSequence == 0     -> 24
        w.bit(1);                              // is_hardcoded        -> 25
        w.sip(102);                            // EName 102           -> 33
        w.serialize_int(27, MAX_PKT_BITS);     // BunchDataBits == 27 -> 47

        PacketReader r(w.buf.data(), w.buf.size(), kEffectiveBits);
        auto b = parse_bunch_header(r, kEffectiveBits);
        assert(b.has_value());
        if (b) {
            assert(!b->is_control && !b->is_open && !b->is_close);
            assert(!b->is_paused);
            assert(b->is_reliable);
            assert(b->channel == 19u);
            assert(!b->has_package_map_exports);
            assert(!b->has_must_map_guids);
            assert(!b->is_partial);
            assert(b->ch_sequence_bit_offset == 14);  // where ChSequence starts
            assert(b->ch_sequence == 0);              // ten bits, not eleven
            // The EName path: the resolved string says EName[102] and so must
            // the flag that says which kind of name produced it.
            assert(b->channel_name_hardcoded);
            assert(b->channel_name_ename_index == 102u);
            assert(b->channel_name == "EName[102]");
            assert(b->channel_name_fstring.empty());
            assert(b->channel_name_fname_number == 0);
            assert(b->bunch_data_bits == 27u);
            assert(b->data_start_bit == 47);
            assert(b->header_bits == 47);
            assert(b->is_complete_bunch());
        }
        assert(r.pos() == 47);      // the payload is NOT consumed
        assert(!r.overflowed());
    }

    // ── parse_bunch_header: a dynamic channel name, opened via bOpen ────────
    // No ChSequence here (unreliable), so the only thing the bunch header
    // takes from the name is the FString plus its number.
    {
        BitWriter w;
        w.bit(1);                  // bControl                -> 1
        w.bit(1);                  // bOpen                   -> 2
        w.bit(0);                  // bClose                  -> 3
        w.bit(0);                  // bIsReplicationPaused    -> 4
        w.bit(0);                  // bReliable               -> 5
        w.sip(7);                  // ChIndex 7               -> 13
        w.bit(0); w.bit(0); w.bit(0);  // three flags         -> 16
        w.bit(0);                  // is_hardcoded = 0        -> 17
        w.fstring_ascii("ab");     // save_num 3 + "ab\0"     -> 73
        w.uint32(5);               // FName number == 5       -> 105
        w.serialize_int(27, MAX_PKT_BITS);  // BunchDataBits    -> 119

        PacketReader r(w.buf.data(), w.buf.size(), kEffectiveBits);
        auto b = parse_bunch_header(r, kEffectiveBits);
        assert(b.has_value());
        if (b) {
            assert(b->is_control && b->is_open && !b->is_close);
            assert(!b->is_reliable);
            assert(b->channel == 7u);
            assert(b->ch_sequence == 0);            // never read, left at 0
            assert(b->ch_sequence_bit_offset == 0); // never recorded
            assert(!b->channel_name_hardcoded);
            assert(b->channel_name == "ab_5");       // 5 != 0 -> "_5" appended
            assert(b->channel_name_fstring == "ab");
            assert(b->channel_name_fname_number == 5);
            assert(b->channel_name_ename_index == 0);
            assert(b->bunch_data_bits == 27u);
            assert(b->data_start_bit == 119);
            assert(b->header_bits == 119);
        }
        assert(r.pos() == 119);
    }

    // ── The same bunch with a zero FName number ─────────────────────────────
    // Number 0 must resolve to the bare FString, not to "ab_0".
    {
        BitWriter w;
        w.bit(1);                  // bControl                -> 1
        w.bit(1);                  // bOpen                   -> 2
        w.bit(0);                  // bClose                  -> 3
        w.bit(0);                  // bIsReplicationPaused    -> 4
        w.bit(0);                  // bReliable               -> 5
        w.sip(7);                  // ChIndex 7               -> 13
        w.bit(0); w.bit(0); w.bit(0);  // three flags         -> 16
        w.bit(0);                  // is_hardcoded = 0        -> 17
        w.fstring_ascii("ab");     // save_num 3 + "ab\0"     -> 73
        w.uint32(0);               // FName number == 0       -> 105
        w.serialize_int(27, MAX_PKT_BITS);  // BunchDataBits    -> 119

        PacketReader r(w.buf.data(), w.buf.size(), kEffectiveBits);
        auto b = parse_bunch_header(r, kEffectiveBits);
        assert(b.has_value());
        if (b) {
            assert(b->channel_name == "ab");        // 0 == 0 -> no suffix
            assert(b->channel_name_fstring == "ab");
            assert(b->channel_name_fname_number == 0);
            assert(b->data_start_bit == 119);
            assert(b->header_bits == 119);
        }
    }

    // ── The declared defaults, and the constant widths they imply ───────────
    {
        // A default-constructed ParsedName is the "not a name yet" state, and
        // every member says so.
        ParsedName blank;
        assert(!blank.is_hardcoded);
        assert(blank.ename_index == 0);
        assert(blank.fstring_text.empty());
        assert(blank.fname_number == 0);
        assert(blank.resolved.empty());

        assert(MAX_CHSEQ == 1024);
        assert(MAX_NETWORKED_HARDCODED_NAME == 511);

        // CeilLog2 in read_serialize_int: masks 1..512 are read while
        // value + mask < 1024, and the 1024 mask already fails that test, so
        // a ChSequence is 10 bits wide and tops out one below MAX_CHSEQ.
        assert(ue5::serialize_int_bit_count(0, MAX_CHSEQ) == 10);
        assert(ue5::serialize_int_bit_count(1023, MAX_CHSEQ) == 10);
        assert(ue5::serialize_int_bit_count(0, MAX_NETWORKED_HARDCODED_NAME) == 9);
        assert(ue5::serialize_int_bit_count(510, MAX_NETWORKED_HARDCODED_NAME) == 9);
    }

    std::cout << "test_packet_parser_edges: OK" << std::endl;
    return 0;
}
