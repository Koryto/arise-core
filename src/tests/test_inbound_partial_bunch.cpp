// A reliable RPC split over several bunches (a skill respec past 8 ranks: chSeq 751-752 in
// aoc_tank_skill_tree_respec.pcap) still runs once when a fragment's packet is lost and its resend comes after
// later bunches. The server takes a reliable bunch's channel sequence first (ReliableReceipts, as
// GameServer::try_parse_bunch does) and then reassembles; the client resends only the fragment that was lost,
// since the others were acknowledged.
#include "net/connection/incoming_receipts.h"
#include "net/connection/inbound_partial_bunch.h"

#include <cstddef>
#include <cstdint>
#include <iostream>
#include <vector>

#undef NDEBUG
#include <cassert>

using aoc::net::InboundPartialBunches;
using aoc::net::ReliableReceipts;

namespace {

constexpr uint32_t kPawnChannel = 19;

struct Bunch {
    uint16_t seq;
    bool reliable;
    bool partial;
    bool initial;
    bool final_;
    uint8_t tag;
    size_t bits = 8;   // the payload is this many bits of `tag` bytes; a full fragment is 7616
};

// What try_parse_bunch does with one client bunch: refuse a reliable sequence taken before, then either run it
// (a bunch that is not split) or feed the reassembler. `ran` collects what was dispatched.
struct Server {
    ReliableReceipts receipts;
    InboundPartialBunches partials;
    std::vector<std::vector<uint8_t>> ran;

    void arrive(uint32_t channel, const Bunch& b) {
        if (b.reliable && !receipts.take(channel, b.seq)) return;
        const std::vector<uint8_t> payload((b.bits + 7) / 8, b.tag);
        if (!(b.partial && !(b.initial && b.final_))) {
            partials.drop(channel);
            ran.push_back({b.tag});
            return;
        }
        if (auto full = partials.feed(channel, b.reliable, b.seq, b.initial, b.final_, payload.data(),
                                      payload.size(), 0, b.bits)) {
            ran.push_back(full->bytes);
        }
    }
};

constexpr Bunch first{751, true, true, true, false, 0xA1};
constexpr Bunch middle{752, true, true, false, false, 0xA2};
constexpr Bunch last{753, true, true, false, true, 0xA3};
constexpr Bunch next{754, true, false, false, false, 0xB1};

void a_chain_in_order_runs_once() {
    Server s;
    s.arrive(kPawnChannel, first);
    s.arrive(kPawnChannel, middle);
    s.arrive(kPawnChannel, last);
    assert((s.ran == std::vector<std::vector<uint8_t>>{{0xA1, 0xA2, 0xA3}}));
}

void a_lost_first_fragment_resent_after_the_rest_runs_the_chain_once() {
    Server s;
    s.arrive(kPawnChannel, middle);
    s.arrive(kPawnChannel, last);
    assert(s.ran.empty());
    s.arrive(kPawnChannel, first);   // the one resend
    assert((s.ran == std::vector<std::vector<uint8_t>>{{0xA1, 0xA2, 0xA3}}));
}

void a_lost_last_fragment_behind_a_later_bunch_runs_both() {
    Server s;
    s.arrive(kPawnChannel, first);
    s.arrive(kPawnChannel, middle);
    s.arrive(kPawnChannel, next);    // an unrelated reliable bunch, before the resend
    s.arrive(kPawnChannel, last);
    assert((s.ran == std::vector<std::vector<uint8_t>>{{0xB1}, {0xA1, 0xA2, 0xA3}}));
}

void a_fragment_that_comes_again_does_not_run_the_chain_twice() {
    Server s;
    s.arrive(kPawnChannel, first);
    s.arrive(kPawnChannel, middle);
    s.arrive(kPawnChannel, middle);
    s.arrive(kPawnChannel, last);
    s.arrive(kPawnChannel, first);
    s.arrive(kPawnChannel, last);
    assert(s.ran.size() == 1);
}

void a_chain_with_a_hole_waits_and_does_not_run_short() {
    Server s;
    s.arrive(kPawnChannel, first);
    s.arrive(kPawnChannel, last);    // 752 lost
    assert(s.ran.empty());
    s.arrive(kPawnChannel, middle);
    assert((s.ran == std::vector<std::vector<uint8_t>>{{0xA1, 0xA2, 0xA3}}));
}

void chains_on_two_channels_do_not_mix() {
    Server s;
    s.arrive(kPawnChannel, first);
    s.arrive(3, middle);
    s.arrive(3, last);
    assert(s.ran.empty());
    s.arrive(kPawnChannel, middle);
    s.arrive(kPawnChannel, last);
    assert(s.ran.size() == 1);
}

void the_sequence_wraps_inside_a_chain() {
    Server s;
    s.arrive(kPawnChannel, {1023, true, true, true, false, 0xC1});
    s.arrive(kPawnChannel, {0, true, true, false, true, 0xC2});
    assert((s.ran == std::vector<std::vector<uint8_t>>{{0xC1, 0xC2}}));
}

void an_unreliable_chain_still_ends_at_a_bunch_that_is_not_a_fragment() {
    Server s;
    s.arrive(kPawnChannel, {0, false, true, true, false, 0xD1});
    s.arrive(kPawnChannel, {0, false, false, false, false, 0xD2});   // not a fragment: the chain is gone
    s.arrive(kPawnChannel, {0, false, true, false, true, 0xD3});
    assert((s.ran == std::vector<std::vector<uint8_t>>{{0xD2}}));
}

void a_reliable_bunch_that_is_not_a_fragment_ends_an_unreliable_chain() {
    Server s;
    s.arrive(kPawnChannel, {0, false, true, true, false, 0xD1});
    s.arrive(kPawnChannel, next);                                     // reliable, not a fragment
    s.arrive(kPawnChannel, {0, false, true, false, true, 0xD3});      // orphan: nothing to continue
    assert((s.ran == std::vector<std::vector<uint8_t>>{{0xB1}}));
}

void a_reliable_fragment_ends_an_unreliable_chain() {
    Server s;
    s.arrive(kPawnChannel, {0, false, true, true, false, 0xD1});
    s.arrive(kPawnChannel, first);                                    // reliable fragment
    s.arrive(kPawnChannel, {0, false, true, false, true, 0xD3});      // orphan: nothing to continue
    assert(s.ran.empty());
    s.arrive(kPawnChannel, middle);
    s.arrive(kPawnChannel, last);
    assert((s.ran == std::vector<std::vector<uint8_t>>{{0xA1, 0xA2, 0xA3}}));
}

void an_unreliable_chain_runs_in_order() {
    Server s;
    s.arrive(kPawnChannel, {0, false, true, true, false, 0xD1});
    s.arrive(kPawnChannel, {0, false, true, false, true, 0xD3});
    assert((s.ran == std::vector<std::vector<uint8_t>>{{0xD1, 0xD3}}));
}

void a_chain_that_never_completes_cannot_grow_without_bound() {
    Server s;
    // Continuations with no initial fragment: the client lost the first one and gave up. They are held, not run,
    // and past the cap the channel forgets them rather than keep them for good.
    for (uint16_t seq = 1; seq <= 200; ++seq) s.arrive(kPawnChannel, {seq, true, true, false, false, 0xE0});
    assert(s.ran.empty());
    s.arrive(kPawnChannel, {400, true, true, true, false, 0xE1});
    s.arrive(kPawnChannel, {401, true, true, false, true, 0xE2});
    assert((s.ran == std::vector<std::vector<uint8_t>>{{0xE1, 0xE2}}));
}

constexpr size_t kFullFragmentBits = 7616;   // MaxBunchBits: what a split RPC's initial and middle fragments carry
constexpr uint16_t kOversizeSeq = 100;

// A split RPC of ten full fragments, chSeq 100..109: 76160 bits, past kMaxBits (65536) from the ninth fragment
// (chSeq 108) on. The client never sends one that long, so none of it may run.
void feed_an_oversize_chain(Server& s) {
    s.arrive(kPawnChannel, {kOversizeSeq, true, true, true, false, 0x81, kFullFragmentBits});
    for (uint16_t seq = kOversizeSeq + 1; seq < kOversizeSeq + 9; ++seq) {
        s.arrive(kPawnChannel, {seq, true, true, false, false, 0x82, kFullFragmentBits});
    }
    s.arrive(kPawnChannel, {kOversizeSeq + 9, true, true, false, true, 0x83, kFullFragmentBits});
}

// Unrelated reliable bunches take every chSeq from `last_seq + 1` round to `last_seq - 2`, so that `last_seq - 1`
// and `last_seq` are new to ReliableReceipts again: 1024 sequences on, the ring has come round.
void let_the_sequence_come_round(Server& s, uint16_t last_seq) {
    for (unsigned n = 1; n < ReliableReceipts::kSequenceMask; ++n) {
        const uint16_t seq = static_cast<uint16_t>((last_seq + n) & ReliableReceipts::kSequenceMask);
        s.arrive(kPawnChannel, {seq, true, false, false, false, 0xB1});
    }
    s.ran.clear();
}

// A legitimate two-fragment RPC on the sequences the dropped chain's last two fragments had (chSeq 108 and 109 for
// the oversize chain). It must run on its own two fragments, not on its first and the dropped chain's final one
// (tag 0x83).
void expect_a_two_fragment_rpc_on_its_own_bytes(Server& s, uint16_t final_seq = kOversizeSeq + 9) {
    s.arrive(kPawnChannel, {static_cast<uint16_t>(final_seq - 1), true, true, true, false, 0x91});
    assert(s.ran.empty());   // it waits for its own final fragment
    s.arrive(kPawnChannel, {final_seq, true, true, false, true, 0x92});
    assert((s.ran == std::vector<std::vector<uint8_t>>{{0x91, 0x92}}));
}

void the_rest_of_an_oversize_chain_is_not_kept_to_be_the_tail_of_a_later_chain() {
    Server s;
    feed_an_oversize_chain(s);
    assert(s.ran.empty());
    let_the_sequence_come_round(s, kOversizeSeq + 9);
    expect_a_two_fragment_rpc_on_its_own_bytes(s);
}

void a_channel_that_ended_an_oversize_chain_does_not_count_toward_the_held_channels() {
    Server s;
    feed_an_oversize_chain(s);
    assert(s.ran.empty());
    // kMaxChannels other channels each hold a chain's first fragment at once: every one of them has room.
    constexpr uint32_t kFirstOther = 40;
    for (uint32_t c = kFirstOther; c < kFirstOther + InboundPartialBunches::kMaxChannels; ++c) {
        s.arrive(c, {5, true, true, true, false, 0xA1});
    }
    for (uint32_t c = kFirstOther; c < kFirstOther + InboundPartialBunches::kMaxChannels; ++c) {
        s.arrive(c, {6, true, true, false, true, 0xA2});
    }
    assert(s.ran.size() == InboundPartialBunches::kMaxChannels);
    for (const auto& bytes : s.ran) assert((bytes == std::vector<uint8_t>{0xA1, 0xA2}));
}

void an_oversize_chain_with_a_hole_is_dropped_whole_when_the_hole_fills() {
    Server s;
    s.arrive(kPawnChannel, {kOversizeSeq, true, true, true, false, 0x81, kFullFragmentBits});
    for (uint16_t seq = kOversizeSeq + 2; seq < kOversizeSeq + 9; ++seq) {   // chSeq 101 lost
        s.arrive(kPawnChannel, {seq, true, true, false, false, 0x82, kFullFragmentBits});
    }
    s.arrive(kPawnChannel, {kOversizeSeq + 9, true, true, false, true, 0x83, kFullFragmentBits});
    s.arrive(kPawnChannel, {kOversizeSeq + 1, true, true, false, false, 0x82, kFullFragmentBits});   // the resend
    assert(s.ran.empty());
    let_the_sequence_come_round(s, kOversizeSeq + 9);
    expect_a_two_fragment_rpc_on_its_own_bytes(s);
}

constexpr uint16_t kLongChainFragments = 40;   // more than kMaxHeldFragments (32)
constexpr uint16_t kLongChainLast = kOversizeSeq + kLongChainFragments - 1;

// A split RPC of forty one-byte fragments, chSeq 100..139: under kMaxBits, but more fragments than a channel
// holds. The thirty-third (chSeq 132) empties the channel, the first fragment with it, so none of it may run.
void feed_a_chain_of_too_many_fragments(Server& s) {
    static_assert(kLongChainFragments > InboundPartialBunches::kMaxHeldFragments);
    s.arrive(kPawnChannel, {kOversizeSeq, true, true, true, false, 0x81});
    for (uint16_t seq = kOversizeSeq + 1; seq < kLongChainLast; ++seq) {
        s.arrive(kPawnChannel, {seq, true, true, false, false, 0x82});
    }
    s.arrive(kPawnChannel, {kLongChainLast, true, true, false, true, 0x83});
}

void the_rest_of_a_chain_of_too_many_fragments_is_not_kept_to_be_the_tail_of_a_later_chain() {
    Server s;
    feed_a_chain_of_too_many_fragments(s);
    assert(s.ran.empty());
    let_the_sequence_come_round(s, kLongChainLast);
    expect_a_two_fragment_rpc_on_its_own_bytes(s, kLongChainLast);
}

void a_channel_that_dropped_a_chain_of_too_many_fragments_holds_nothing_and_runs_the_next_chain() {
    Server s;
    feed_a_chain_of_too_many_fragments(s);
    assert(s.ran.empty());
    // kMaxChannels other channels each hold a chain's first fragment at once: every one of them has room.
    constexpr uint32_t kFirstOther = 40;
    for (uint32_t c = kFirstOther; c < kFirstOther + InboundPartialBunches::kMaxChannels; ++c) {
        s.arrive(c, {5, true, true, true, false, 0xA1});
    }
    for (uint32_t c = kFirstOther; c < kFirstOther + InboundPartialBunches::kMaxChannels; ++c) {
        s.arrive(c, {6, true, true, false, true, 0xA2});
    }
    assert(s.ran.size() == InboundPartialBunches::kMaxChannels);
    s.ran.clear();
    // The final fragment ended the drop: the chain right behind it is whole and runs.
    s.arrive(kPawnChannel, {static_cast<uint16_t>(kLongChainLast + 2), true, true, false, true, 0x94});
    s.arrive(kPawnChannel, {static_cast<uint16_t>(kLongChainLast + 1), true, true, true, false, 0x93});
    assert((s.ran == std::vector<std::vector<uint8_t>>{{0x93, 0x94}}));
}

}  // namespace

int main() {
    a_chain_in_order_runs_once();
    a_lost_first_fragment_resent_after_the_rest_runs_the_chain_once();
    a_lost_last_fragment_behind_a_later_bunch_runs_both();
    a_fragment_that_comes_again_does_not_run_the_chain_twice();
    a_chain_with_a_hole_waits_and_does_not_run_short();
    chains_on_two_channels_do_not_mix();
    the_sequence_wraps_inside_a_chain();
    an_unreliable_chain_still_ends_at_a_bunch_that_is_not_a_fragment();
    a_reliable_bunch_that_is_not_a_fragment_ends_an_unreliable_chain();
    a_reliable_fragment_ends_an_unreliable_chain();
    an_unreliable_chain_runs_in_order();
    a_chain_that_never_completes_cannot_grow_without_bound();
    the_rest_of_an_oversize_chain_is_not_kept_to_be_the_tail_of_a_later_chain();
    a_channel_that_ended_an_oversize_chain_does_not_count_toward_the_held_channels();
    an_oversize_chain_with_a_hole_is_dropped_whole_when_the_hole_fills();
    the_rest_of_a_chain_of_too_many_fragments_is_not_kept_to_be_the_tail_of_a_later_chain();
    a_channel_that_dropped_a_chain_of_too_many_fragments_holds_nothing_and_runs_the_next_chain();
    std::cout << "test_inbound_partial_bunch: ok\n";
    return 0;
}
