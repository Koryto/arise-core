// What the server tells a client it received, and the reliable bunches it
// runs once: a dropped client packet reads as a NAK in our history word, a
// reordered one fills its bit back in, the 14-bit sequence wraps, and a
// reliable channel sequence that comes again is refused until the ring has
// gone round.
#include "net/connection/incoming_receipts.h"

#include <cstdint>
#include <iostream>

#undef NDEBUG
#include <cassert>

using aoc::net::PacketReceipts;
using aoc::net::ReliableReceipts;

namespace {

void a_fresh_connection_acknowledges_everything_before_its_first_packet() {
    PacketReceipts receipts;
    receipts.reset(99);
    assert(receipts.newest() == 99);
    assert(receipts.word(0) == 0xFFFFFFFFu);
    assert(receipts.word(7) == 0xFFFFFFFFu);
}

void a_dropped_packet_is_a_clear_bit_until_it_arrives() {
    PacketReceipts receipts;
    receipts.reset(99);
    receipts.record(100);
    receipts.record(102);   // 101 dropped by the socket
    assert(receipts.newest() == 102);
    // bit 0 = 102, bit 1 = 101, bit 2 = 100, the rest from before the connection.
    assert(receipts.word(0) == 0xFFFFFFFDu);
    receipts.record(101);   // it came after all, reordered
    assert(receipts.newest() == 102);
    assert(receipts.word(0) == 0xFFFFFFFFu);
}

void a_gap_wider_than_a_word_reaches_the_next_one() {
    PacketReceipts receipts;
    receipts.reset(0);
    receipts.record(40);    // 1..39 dropped
    assert(receipts.word(0) == 0x00000001u);
    // word 1, bit i = 40 - 32 - i: 8..1 dropped (bits 0..7), 0 and before received (bits 8 on).
    assert(receipts.word(1) == 0xFFFFFF00u);
    receipts.record(400);   // past the whole history: only the newest is known
    assert(receipts.word(0) == 1u && receipts.word(7) == 0u);
    assert(receipts.word(8) == 0xFFFFFFFFu);   // beyond the 256 bits: not NAKed
}

void the_sequence_wraps_at_fourteen_bits() {
    PacketReceipts receipts;
    receipts.reset(0x3FFE);
    receipts.record(0x3FFF);
    receipts.record(1);     // 0 dropped
    assert(receipts.newest() == 1);
    assert(receipts.word(0) == 0xFFFFFFFDu);
    receipts.record(0x3FF0);  // 17 behind, reordered: its bit only, `newest` stays
    assert(receipts.newest() == 1);
    assert(receipts.word(0) == 0xFFFFFFFDu);
}

void a_repeated_reliable_sequence_is_refused() {
    ReliableReceipts receipts;
    assert(receipts.take(3, 500));
    assert(receipts.take(3, 502));
    assert(!receipts.take(3, 502));   // the resend of a packet that arrived after all
    assert(receipts.take(3, 501));    // late, never run: runs now
    assert(!receipts.take(3, 501));
    assert(receipts.take(0, 502));    // another channel counts on its own
}

void the_channel_sequence_comes_round_again_after_the_ring() {
    ReliableReceipts receipts;
    assert(receipts.take(3, 0));
    for (uint16_t seq = 1; seq < 1024; ++seq) assert(receipts.take(3, seq));
    // A full ring on: 0 is new again, and so is every sequence after it.
    for (uint16_t seq = 0; seq < 600; ++seq) assert(receipts.take(3, seq));
    assert(!receipts.take(3, 599));
    assert(!receipts.take(3, 100));   // 499 behind: still remembered
}

void channels_past_the_cap_are_not_tracked() {
    ReliableReceipts receipts;
    for (uint32_t channel = 0; channel < ReliableReceipts::kMaxChannels; ++channel) assert(receipts.take(channel, 7));
    assert(!receipts.take(0, 7));                                         // a tracked channel still refuses
    assert(receipts.take(ReliableReceipts::kMaxChannels, 7));
    assert(receipts.take(ReliableReceipts::kMaxChannels, 7));             // untracked: runs every time
}

}  // namespace

int main() {
    a_fresh_connection_acknowledges_everything_before_its_first_packet();
    a_dropped_packet_is_a_clear_bit_until_it_arrives();
    a_gap_wider_than_a_word_reaches_the_next_one();
    the_sequence_wraps_at_fourteen_bits();
    a_repeated_reliable_sequence_is_refused();
    the_channel_sequence_comes_round_again_after_the_ring();
    channels_past_the_cap_are_not_tracked();
    std::cout << "incoming receipts: NAK for a dropped packet, a reordered one filled in, the 14-bit wrap, "
                 "a repeated reliable sequence refused, the 10-bit ring\n";
    return 0;
}
