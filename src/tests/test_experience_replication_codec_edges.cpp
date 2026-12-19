// Edge test: a caller-selected FClassNetCache field index reaches the wire, and
// the confirmed field/max pair (| 11) fixes the exact width of that SerializeInt.
#include "protocol/emit/experience_replication_codec.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdint>
#include <iostream>
#include <vector>

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::ExperienceItem;
using aoc::protocol::emit::ExperienceReplicationCodec;

namespace {

// experience_replication_codec.h:64 -- write_serialize_int(field, 11),
// "Confirmed FClassNetCache field/max". The loop emits one bit per mask while
// new_val + mask < max_val, so the width of an index is set by the confirmed
// max alone. Tracing the loop:
//   field 2: masks 1,2,4,8 -> 4 bits   (3+8 == 11 is not < 11)
//   field 3: masks 1,2,4   -> 3 bits, sitting exactly on the boundary
//   field 5: masks 1,2,4   -> 3 bits
constexpr uint32_t kConfirmedNetCacheMax = 11;

// One entry: replication id, leveling type, record type, NAME_None bit,
// NAME_None SIP (one byte for 0), and the int64 total.
constexpr size_t kItemBits = 32 + 64 + 64 + 1 + 8 + 64; // 233
constexpr size_t kDeltaHeaderBits = 4 * 32;             // 128
// out prefix: 2 (custom delta, subobject) + guid + 32 + 32 + 1 (XPTracker).
constexpr size_t kOutPrefixBits = 2 + 64 + 32 + 32 + 1; // 131

} // namespace

int main() {
    // ── 1. The certifications field index reaches the wire ───────────────────
    // docs/abilities.md "LevelingCertificationsFastMap" is field 5 of
    // ULevelingComponent's FClassNetCache (field 6 is SkillTreePurchasesFastMap).
    // The 4-arg overload lets the caller name the field, so a certifications
    // delta must put 5 -- not 6 -- in the field SerializeInt.
    {
        const uint64_t daggers = 0x5429e5bbb3e50012ULL;
        const std::vector<ExperienceItem> items{
            {1, ExperienceReplicationCodec::kAdventuring, 100},
            {2, daggers, 200},
        };
        assert(ExperienceReplicationCodec::kCertificationField == 5u);
        BunchWriter out =
            ExperienceReplicationCodec::component(items, 0x2000009, 7,
                                                   ExperienceReplicationCodec::kCertificationField);
        //   delta  = 128 + 2 * 233 = 594
        //   fields = 3 (index) + 16 (SIP of 1 + 594 = 595) + 1 + 594 = 614
        //   total  = 131 + 16 (SIP of 614) + 614 = 761 bits
        assert(kDeltaHeaderBits + 2 * kItemBits == 594);
        size_t pos = 0;
        auto bits = [&](int n) { return ue5::read_bits(out.data(), out.byte_size(), pos, n); };
        auto packed = [&]() { return ue5::read_sip(out.data(), out.byte_size(), pos); };
        assert(bits(2) == 0);
        assert(bits(64) == 0x2000009);
        assert(bits(64) == 0);
        assert(bits(1) == 1);
        auto count = packed();
        assert(count == 614u);
        assert(pos + count == out.bit_pos());
        assert(pos == kOutPrefixBits + 16);
        // The index itself, read back against the confirmed max: the value is 5
        // and it is carried in three bits (masks 1, 2 and 4; 5 + 8 == 13 is not
        // < 11), so both the index and the width that follows are pinned.
        const size_t index_bit = pos;
        assert(ue5::read_serialize_int(out.data(), out.byte_size(), pos, kConfirmedNetCacheMax) == 5u);
        assert(pos - index_bit == 3);
        assert(pos == 150);
        assert(packed() == 595); // 1 + delta, the length of what follows
        assert(bits(1) == 0);    // legacy FastArray path
        // The item payload is independent of which field was selected.
        assert(bits(32) == 7);
        assert(bits(32) == 0xffffffff);
        assert(bits(32) == 0);
        assert(bits(32) == 2);
        assert(bits(32) == 1);
        assert(bits(64) == ExperienceReplicationCodec::kAdventuring);
        assert(bits(64) == ExperienceReplicationCodec::kLevelingTypeRecordType);
        assert(bits(1) == 1);
        assert(packed() == 0);
        assert(bits(64) == 100);
        assert(bits(32) == 2);
        assert(bits(64) == daggers);
        assert(bits(64) == ExperienceReplicationCodec::kLevelingTypeRecordType);
        assert(bits(1) == 1);
        assert(packed() == 0);
        assert(bits(64) == 200);
        assert(pos == out.bit_pos());
        assert(out.bit_pos() == 761);
    }

    // ── 2. The width of the index SerializeInt, on the stop-condition edge ───
    // Field 3 (docs/abilities.md: SkillPointFastMap) is the index that sits
    // exactly on the max_val 11 boundary: 3 + 8 == 11 is not < 11, so it is
    // written in three bits and the length SIP follows immediately. A wider
    // max (12) would admit a fourth bit and shift every bit after it.
    {
        const std::vector<ExperienceItem> items{
            {1, ExperienceReplicationCodec::kAdventuring, 0},
        };
        BunchWriter out = ExperienceReplicationCodec::component(items, 0x1000017, 3, 3u);
        //   delta  = 128 + 233 = 361
        //   fields = 3 (index) + 16 (SIP of 362) + 1 + 361 = 381
        //   total  = 131 + 16 (SIP of 381) + 381 = 528 bits = 66 bytes
        assert(kDeltaHeaderBits + kItemBits == 361);
        size_t pos = 0;
        auto bits = [&](int n) { return ue5::read_bits(out.data(), out.byte_size(), pos, n); };
        auto packed = [&]() { return ue5::read_sip(out.data(), out.byte_size(), pos); };
        assert(bits(2) == 0);
        assert(bits(64) == 0x1000017);
        assert(bits(64) == 0);
        assert(bits(1) == 1);
        auto count = packed();
        assert(count == 381u);
        assert(pos + count == out.bit_pos());
        assert(pos == kOutPrefixBits + 16);
        // Three bits carry the index 3 (3 + 8 == 11 is not < 11); a fourth index
        // bit would leave the next SIP reading from a misaligned offset.
        const size_t index_bit = pos;
        assert(ue5::read_serialize_int(out.data(), out.byte_size(), pos, kConfirmedNetCacheMax) == 3u);
        assert(pos - index_bit == 3);
        assert(packed() == 362);
        assert(bits(1) == 0);
        assert(bits(32) == 3);
        assert(bits(32) == 0xffffffff);
        assert(bits(32) == 0);
        assert(bits(32) == 1);
        assert(bits(32) == 1);
        assert(bits(64) == ExperienceReplicationCodec::kAdventuring);
        assert(bits(64) == ExperienceReplicationCodec::kLevelingTypeRecordType);
        assert(bits(1) == 1);
        assert(packed() == 0);
        assert(bits(64) == 0);
        assert(pos == out.bit_pos());
        assert(out.bit_pos() == 528);
        assert(out.byte_size() == 66);
    }

    std::cout << "test_experience_replication_codec_edges: field index 5 and the 11-max widths are on the wire\n";
    return 0;
}
