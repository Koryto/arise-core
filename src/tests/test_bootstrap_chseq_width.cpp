// The bootstrap ChSeq patcher, and the width it must use
// (net/game_server/game_server_bootstrap.inl, docs/open-defects.md).
//
// The client reads a reliable bunch's ChSequence with SerializeInt(MAX=1024)
// -- 10 bits (protocol notes) -- and
// ReplayPacketWriter::find_chseq_offsets already locates that 10-bit field
// (replay_packet_writer.h, via protocol/wire/packet_parser.h's
// parse_bunch_header). The bootstrap loop's Phase 1b
// (retransmit-aware coherence filter) and Phase 2 (sequential renumbering)
// used to live inline in bootstrap_loop, reading and writing 12 bits at that
// same offset, which also overwrote the two header bits that follow the
// field (bHardcoded/the name's continuation bit on a non-partial bunch, or
// bPartialInitial/bPartialCustomExportsFinal on a partial one -- see the
// bunch-header spec at the top of game_server_bootstrap.inl). That logic now
// lives in ReplayPacketWriter::renumber_chseq_for_bootstrap, and this test
// calls it directly -- the same function bootstrap_loop calls -- rather than
// keeping its own copy of the loop. A patcher that went back to reading or
// writing 12 bits, or that dropped the false-seed guard described below,
// fails this test before either could corrupt a live bunch.
//
// find_chseq_offsets itself moved onto parse_bunch_header (the one S>C
// bunch-header reader) since this test was first written, fixing two bugs
// of its own -- CloseReason read as SerializeInt(7) instead of the client's
// SerializeInt(15), and a soft ChName's trailing 32-bit FName number never
// skipped -- that changed its offset list on 28 of the embedded table's 500
// packets. Neither PACKETS[2] (below) nor PACKETS[98]/[128] (the false-seed
// pair below) is one of the 28: this test's own three packets read
// identically before and after, so it needed no changes for that fix, only
// this file's own now-stale line-number citation above.
//
// This test does not stand up a GameServer: bootstrap_loop is a private
// method reached only through one, and no test here does. It builds the
// same {aligned, ChSeqPatch[]} inputs bootstrap_loop builds from the
// embedded packets (via find_chseq_offsets) and calls the shared function
// on them.
//
// For whoever edits this: the suite builds with -DNDEBUG, so <cassert>
// compiles to nothing. CHECK aborts in every build.
#include "data/bootstrap_data.h"
#include "net/replay_packet_writer.h"
#include "protocol/wire/ue5_primitives.h"

#include <cstdio>
#include <cstdlib>
#include <vector>

#define CHECK(condition, message)                                             \
    do {                                                                      \
        if (!(condition)) {                                                   \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, message); \
            std::abort();                                                     \
        }                                                                     \
    } while (0)

namespace {

using aoc::net::ReplayPacketWriter;
using PktPatchInfo = ReplayPacketWriter::PktPatchInfo;

PktPatchInfo make_pkt_info(const bootstrap::BootstrapPacket& pkt) {
    PktPatchInfo pi;
    pi.aligned = bootstrap::extract_bunch_bits(pkt);
    pi.patches = ReplayPacketWriter::find_chseq_offsets(
        pi.aligned.data(), pi.aligned.size(), pkt.bunch_bits);
    return pi;
}

// Runs the same function bootstrap_loop runs on a single embedded packet
// (the third, PACKETS[2], "pkt#3" in its logs) and checks that every bit
// strictly outside each patched 10-bit field reads back exactly what
// extract_bunch_bits produced -- the patcher touches its own fields and
// nothing else -- and that the three ch=3 positions renumber to 301/302/303
// at base=300, the way Phase 2 does for a channel's first appearance in the
// capture.
void renumber_chseq_for_bootstrap_touches_only_its_own_ten_bits() {
    const auto& pkt = bootstrap::PACKETS[2];
    auto original = bootstrap::extract_bunch_bits(pkt);
    CHECK(!original.empty(), "PACKETS[2] must carry bunch data");

    std::vector<PktPatchInfo> pkt_info;
    pkt_info.push_back(make_pkt_info(pkt));
    CHECK(pkt_info[0].patches.size() == 3, "PACKETS[2] must have exactly 3 ChSeq positions");
    for (const auto& p : pkt_info[0].patches)
        CHECK(p.ch_index == 3, "every ChSeq position in PACKETS[2] is channel 3");

    constexpr uint16_t kBase = 300;
    ReplayPacketWriter::renumber_chseq_for_bootstrap(pkt_info, kBase);

    const auto& patched = pkt_info[0].aligned;
    const auto& patches = pkt_info[0].patches;
    for (const auto& p : patches)
        CHECK(!p.skip, "PACKETS[2]'s three ch=3 positions are each other's own channel's "
                       "first appearance in this input, so none is a false positive");

    uint64_t got0 = ue5::read_bits_at(patched.data(), patched.size(), patches[0].bit_offset, 10);
    uint64_t got1 = ue5::read_bits_at(patched.data(), patched.size(), patches[1].bit_offset, 10);
    uint64_t got2 = ue5::read_bits_at(patched.data(), patched.size(), patches[2].bit_offset, 10);
    CHECK(got0 == 301 && got1 == 302 && got2 == 303,
          "the three ch=3 positions are renumbered 301, 302, 303");

    // Every bit outside the three 10-bit windows must be untouched.
    for (size_t bit = 0; bit < pkt.bunch_bits; ++bit) {
        bool in_a_patch = false;
        for (const auto& p : patches) {
            if (bit >= p.bit_offset && bit < static_cast<size_t>(p.bit_offset) + 10) {
                in_a_patch = true;
                break;
            }
        }
        if (in_a_patch) continue;
        uint64_t before = ue5::read_bits_at(original.data(), original.size(), bit, 1);
        uint64_t after = ue5::read_bits_at(patched.data(), patched.size(), bit, 1);
        CHECK(before == after, "a bit outside every patched field must not move");
    }
}

// Pins the false-seed guard in ReplayPacketWriter::renumber_chseq_for_bootstrap's
// Phase 1b (docs/open-defects.md).
//
// On the embedded data at base=300, channel 1's first occurrence is
// PACKETS[98] ("pkt#99") at bit offset 3979: it reads 0, with a soft
// (FString) ChName whose SaveNum is 0 -- itself a false position, but one
// find_chseq_offsets commits because an empty string is technically a valid
// FString. Channel 1's next occurrence is PACKETS[128] ("pkt#129") at bit
// offset 2927, also reading 0. Without the guard, "same raw value as the
// last accepted one" alone tags PACKETS[128]'s position a retransmit of
// PACKETS[98]'s, and Phase 2 overwrites its captured bits with whatever
// PACKETS[98]'s false seed was assigned (301 at this base). The guard adds
// one condition: a backward match only counts as a retransmit when the
// channel's seed had a hardcoded ChName. Channel 1's seed did not, so
// PACKETS[128]'s position is left a false positive -- skipped, its captured
// bits untouched -- which is what the pre-existing (12-bit) patcher also did
// here, by accident, because a 12-bit read of these same bits differs from a
// 10-bit read enough to change which branch this position took.
void a_false_seed_does_not_make_a_later_false_positive_its_retransmit() {
    const auto& seed_pkt = bootstrap::PACKETS[98];
    const auto& later_pkt = bootstrap::PACKETS[128];

    std::vector<PktPatchInfo> pkt_info;
    pkt_info.push_back(make_pkt_info(seed_pkt));
    pkt_info.push_back(make_pkt_info(later_pkt));

    CHECK(pkt_info[0].patches.size() == 1 && pkt_info[0].patches[0].ch_index == 1
              && pkt_info[0].patches[0].bit_offset == 3979,
          "PACKETS[98] must have channel 1's seed at bit offset 3979");
    CHECK(pkt_info[0].patches[0].soft_name,
          "the seed's ChName must decode as a soft (FString) name -- the false-position marker");
    CHECK(pkt_info[1].patches.size() == 1 && pkt_info[1].patches[0].ch_index == 1
              && pkt_info[1].patches[0].bit_offset == 2927,
          "PACKETS[128] must have channel 1's next position at bit offset 2927");

    uint64_t later_before = ue5::read_bits_at(
        pkt_info[1].aligned.data(), pkt_info[1].aligned.size(), 2927, 10);
    CHECK(later_before == 0, "PACKETS[128]'s position must read 0 before patching, matching the seed");

    constexpr uint16_t kBase = 300;
    ReplayPacketWriter::renumber_chseq_for_bootstrap(pkt_info, kBase);

    CHECK(!pkt_info[0].patches[0].skip, "the seed itself is still accepted (Phase 1b never validates a seed)");
    uint64_t seed_after = ue5::read_bits_at(
        pkt_info[0].aligned.data(), pkt_info[0].aligned.size(), 3979, 10);
    CHECK(seed_after == 301, "the seed is renumbered to base+1=301");

    CHECK(pkt_info[1].patches[0].skip,
          "the later position must be left a false positive, not tagged a retransmit of the false seed");
    CHECK(!pkt_info[1].patches[0].retransmit,
          "the later position must not be tagged retransmit");
    uint64_t later_after = ue5::read_bits_at(
        pkt_info[1].aligned.data(), pkt_info[1].aligned.size(), 2927, 10);
    CHECK(later_after == 0,
          "a skipped position's bits must be left exactly as captured, not overwritten with the "
          "seed's 301 -- the corruption a missing guard would commit");
}

}  // namespace

int main() {
    renumber_chseq_for_bootstrap_touches_only_its_own_ten_bits();
    a_false_seed_does_not_make_a_later_false_positive_its_retransmit();
    std::puts("test_bootstrap_chseq_width: ok");
    return 0;
}
