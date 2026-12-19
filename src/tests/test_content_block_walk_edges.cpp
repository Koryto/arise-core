// Boundary tests for the flags-byte, recursion-depth, SaveNum and string-budget guards in aoc::net::rpc::read_object_reference, where an off-by-one in a bound is the whole bug.
#include "net/rpc/content_block_walk.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/wire/ue5_primitives.h"
#include <cstddef>
#include <cstdint>
#include <limits>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <iostream>

using aoc::protocol::emit::BunchWriter;

namespace {

// A 128-bit GUID (object_id, ServerId, Randomizer) followed by the 8-bit
// export-flags byte, exactly as read_object_reference consumes it.
void write_guid(BunchWriter& w, uint64_t object_id, uint64_t flags) {
    w.write_bits(object_id, 64);
    w.write_bits(0, 32); // ServerId
    w.write_bits(0, 32); // Randomizer
    w.write_bits(flags, 8);
}

constexpr size_t kBad = std::numeric_limits<size_t>::max();

} // namespace

int main() {
    // (1) The flags byte is the last byte of the bunch. ObjectId 1, flags 0x00
    // (bit0 clear). Real: p after the 128-bit GUID is 128, 128+8 == end, so the
    // byte is read and, with bit0 clear (:220), the reference ends at
    // 128+8 = 136 = end. A `p + 9 > end` budget would wrongly refuse (137 > 136)
    // and return kBad.
    {
        BunchWriter w;
        write_guid(w, 1, 0x00);
        assert(w.bit_pos() == 136);
        const size_t result =
            aoc::net::rpc::read_object_reference(w.data(), w.byte_size(), 0, w.bit_pos());
        assert((result == 136));
    }

    // (2) Recursion depth. 12 nested default-GUIDs, each with bit0 set except the
    // innermost (bit0 clear -> stop), every FString empty (SaveNum 0). Real:
    // descends to depth 11 (11 <= kMaxDepth == 16) and unwinds through 11 empty
    // SaveNums, ending on the last bit: 12*(128+8) + 11*32 = 1984 = end. A
    // `depth + 2` step reaches depth 18 at level 9 (> 16) and returns kBad.
    {
        BunchWriter w;
        constexpr int kLevels = 12;
        for (int level = 0; level < kLevels; ++level) {
            write_guid(w, 1, level == kLevels - 1 ? 0x00 : 0x01);
        }
        for (int level = kLevels - 2; level >= 0; --level) {
            w.write_int32(0); // SaveNum 0 -> empty string, 0 char bits
        }
        assert(w.bit_pos() == 1984);
        const size_t result =
            aoc::net::rpc::read_object_reference(w.data(), w.byte_size(), 0, w.bit_pos());
        assert((result == 1984));
    }

    // (3) The SaveNum lands on the last 32 bits. ObjectId 1, flags 0x01 (bit0
    // set, bit2 clear) recursing into ObjectId 1, flags 0x00 (stop), then a
    // single SaveNum=0. Real: after the recursion p = 272, 272+32 == end = 304,
    // the SaveNum is read, the string is empty, so the reference ends at
    // 304 = end. A `p + 33 > end` budget would wrongly refuse (305 > 304) and
    // return kBad.
    {
        BunchWriter w;
        write_guid(w, 1, 0x01); // level 0: recurse
        write_guid(w, 1, 0x00); // level 1: stop
        w.write_int32(0);      // the one and only SaveNum, at the very end
        assert(w.bit_pos() == 304);
        const size_t result =
            aoc::net::rpc::read_object_reference(w.data(), w.byte_size(), 0, w.bit_pos());
        assert((result == 304));
    }

    // (4) Truncated string. Same shape as (3) but SaveNum = 2 (2 chars,
    // 2*8 = 16 string bits) with only 8 bits left before end = 312, so the
    // string cannot fit. Real: p after SaveNum = 304, 304+16 = 320 > 312 -> kBad
    // (the reference is not trusted). A `p - string_bits > end` budget computes
    // 304-16 = 288, which is not > 312, so it would wrongly accept and return
    // 320 (past end) instead of kBad.
    {
        BunchWriter w;
        write_guid(w, 1, 0x01); // level 0: recurse
        write_guid(w, 1, 0x00); // level 1: stop
        w.write_int32(2);       // SaveNum 2 -> 2 chars, 2*8 = 16 string bits
        w.write_uint8(0x41);    // one spare byte: 8 bits < 16 needed -> truncated
        assert(w.bit_pos() == 312);
        const size_t result =
            aoc::net::rpc::read_object_reference(w.data(), w.byte_size(), 0, w.bit_pos());
        assert((result == kBad));
    }

    // (5) A present wide (negative-SaveNum) string, exercising the 16-bit
    // char_count math at the exact boundary. SaveNum = -3 -> 3 UTF-16 units,
    // 3*16 = 48 string bits, and all 48 are present, so p after SaveNum = 304,
    // 304+48 = 352 = end: read, string fits exactly, return 352 = end. (A
    // positive guard: `p - string_bits` gives 304-48 = 256, not > end, so either
    // budget accepts it identically -- the string is not read, only skipped.)
    {
        BunchWriter w;
        write_guid(w, 1, 0x01); // level 0: recurse
        write_guid(w, 1, 0x00); // level 1: stop
        w.write_int32(-3);      // SaveNum -3 -> 3 wide chars, 3*16 = 48 string bits
        w.write_uint16(0x0041);
        w.write_uint16(0x0042);
        w.write_uint16(0x0043);
        assert(w.bit_pos() == 352);
        const size_t result =
            aoc::net::rpc::read_object_reference(w.data(), w.byte_size(), 0, w.bit_pos());
        assert((result == 352));
    }

    std::cout << "test_content_block_walk_edges: ok\n";
    return 0;
}
