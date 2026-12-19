// The edges the record's own arithmetic turns on: a bunch of a whole number
// of bytes, the bound's default 2048 packets, a report that names no packet,
// a report far enough back to be read as a restart of the sequence, and the
// history words at 32 and 64 places back.
#include "net/connection/reliable_resend.h"

#include <cstdint>
#include <iostream>
#include <vector>

#undef NDEBUG
#include <cassert>

using aoc::net::ReliableFragment;
using aoc::net::ReliableResend;

namespace {

// Four bytes of writer output, longer than any bunch below needs, so that a
// copy reading one byte too many still has a defined byte to read.
const std::vector<uint8_t> kBytes{0xDE, 0xAD, 0xBE, 0xEF};

// A bunch of `bits` bits, copied from the start of those four.
ReliableFragment of_bits(uint32_t channel, size_t bits) {
    return ReliableFragment::of(channel, kBytes.data(), bits);
}

// A one-byte bunch whose byte is `marker`, so one bunch can be told from
// another when a report hands several back.
ReliableFragment marked(uint32_t channel, uint8_t marker) {
    const std::vector<uint8_t> bytes{marker, 0xAA};
    return ReliableFragment::of(channel, bytes.data(), 8);
}

// A history of `words` words with every bit set: every place the words reach
// is a packet the client says it processed.
std::vector<uint32_t> all_set(size_t words) {
    return std::vector<uint32_t>(words, 0xFFFFFFFFu);
}

// A history of `words` words with every bit clear.
std::vector<uint32_t> all_clear(size_t words) {
    return std::vector<uint32_t>(words, 0u);
}

// `of` keeps whole bytes, so a bunch of a whole number of bytes keeps exactly
// that many: (bit_count + 7) / 8 is the byte count, and at bit_count = 8 that
// is 1 byte, not the 2 that (bit_count + 8) / 8 gives.
void a_whole_number_of_bytes_is_copied_exactly() {
    const auto one_byte = of_bits(7, 8);
    assert(one_byte.channel == 7);
    assert(one_byte.bits.size() == 1);
    assert(one_byte.bits[0] == 0xDE);
    assert(one_byte.bit_count == 8);

    const auto two_bytes = of_bits(7, 16);
    assert(two_bytes.bits.size() == 2);
    assert(two_bytes.bits[0] == 0xDE);
    assert(two_bytes.bits[1] == 0xAD);
    assert(two_bytes.bit_count == 16);

    // 24 bits is three bytes, not four.
    const auto three_bytes = of_bits(7, 24);
    assert(three_bytes.bits.size() == 3);
    assert(three_bytes.bits[2] == 0xBE);
    assert(three_bytes.bit_count == 24);

    // And a bunch reported lost comes back the length it went out at. The
    // history is all clear, so the packet is reported lost however the words
    // are read.
    ReliableResend resend;
    resend.sent(5, marked(3, 0x5A));
    const auto back = resend.lost(4, 5, all_clear(1));
    assert(back.size() == 1);
    assert(back[0].channel == 3);
    assert(back[0].bits.size() == 1);
    assert(back[0].bits[0] == 0x5A);
    assert(back[0].bit_count == 8);
    assert(resend.pending() == 0);
}

// The bound is 2048 packets: 2048 go in with nothing forgotten, and the 2049th
// is what makes room. A bound of 2049 would hold that one as well.
void the_default_bound_forgets_on_the_two_thousand_forty_ninth() {
    ReliableResend resend;
    size_t forgotten = 0;
    for (uint16_t seq = 1; seq <= 2048; ++seq) {
        const size_t back = resend.sent(seq, of_bits(seq, 8));
        assert(back == 0);
        forgotten += back;
    }
    assert(forgotten == 0);
    assert(resend.pending() == 2048);
    assert(resend.evicted().empty());
    assert(resend.pending_on(1) == 1);
    assert(resend.pending_on(2048) == 1);

    // The 2049th packet: packet 1 is the oldest, so it goes, counted once.
    const size_t took = resend.sent(2049, of_bits(2049, 8));
    assert(took == 1);
    assert(resend.pending() == 2048);
    assert(resend.pending_on(1) == 0);
    assert(resend.ever_forgotten(1));
    assert(resend.pending_on(2049) == 1);
    const auto gone = resend.take_evicted();
    assert(gone.packets == 1);
    assert(gone.fragments == 1);
    assert(gone.channels.size() == 1);
    assert(gone.channels.count(1) && gone.channels.at(1) == 1);
}

// A report that acknowledges nothing new -- the same sequence twice -- names no
// packet at all: nothing comes back, nothing is forgotten, nothing is marked.
void a_report_of_no_length_forgets_nothing() {
    ReliableResend resend;
    resend.sent(40, of_bits(8192, 8));
    resend.sent(41, of_bits(3, 8));
    assert(resend.pending() == 2);

    const auto back = resend.lost(40, 40, all_set(1));
    assert(back.empty());
    assert(resend.pending() == 2);
    assert(resend.evicted().empty());
    assert(!resend.ever_forgotten(8192));
    assert(resend.pending_on(8192) == 1);
    assert(resend.pending_on(3) == 1);

    // A history of clear bits changes nothing, for the same reason.
    assert(resend.lost(40, 40, all_clear(1)).empty());
    assert(resend.pending() == 2);
    assert(resend.evicted().empty());

    // Both packets are still held, and a report that does name them -- both
    // lost -- hands both back.
    const auto held = resend.lost(39, 41, all_clear(1));
    assert(held.size() == 2);
    assert(resend.pending() == 0);
}

// Half the 14-bit sequence space is 8192, so a report 6000 behind is behind
// and is not a report: nothing comes back, and the record is not read against
// it at all. Read against a half other than 8192 the same pair is 6000 ahead
// -- past kLongestReport, a restart of the sequence -- and the whole record
// would be forgotten instead. The two must not be confused.
void a_report_far_behind_is_not_a_restart_of_the_sequence() {
    assert(ReliableResend::difference(0, 6000) == -6000);
    // 9000 ahead is 26384 behind the acked packet, and 26384 - 2 * 16384 =
    // -6384, so by the same half of the space it is 7384 behind.
    assert(ReliableResend::difference(9000, 0) == -7384);

    ReliableResend resend;
    resend.sent(60, of_bits(8192, 8));
    const auto back = resend.lost(6000, 0, all_clear(8));
    assert(back.empty());
    assert(resend.pending() == 1);
    assert(resend.evicted().empty());
    assert(!resend.ever_forgotten(8192));
    assert(resend.pending_on(8192) == 1);

    // The same report the other way round, 7384 behind: nothing again, and
    // what was sent still waits for the client's word.
    ReliableResend other;
    other.sent(60, of_bits(3, 8));
    assert(other.lost(0, 9000, all_clear(8)).empty());
    assert(other.pending() == 1);
    assert(other.evicted().empty());
    assert(other.pending_on(3) == 1);
}

// The history is 32-bit words, so place 32 is the first bit of the second word
// and place 64 the first bit of the third. A place the words do not reach is
// lost, the engine reading an unsent word as zero.
void the_history_words_are_thirty_two_bits_wide() {
    // Place 32 (packet 168): one word does not reach it, so it is lost.
    ReliableResend one_word;
    one_word.sent(168, marked(19, 0x5A));
    const auto past_one = one_word.lost(167, 200, all_set(1));
    assert(past_one.size() == 1);
    assert(past_one[0].channel == 19);
    assert(past_one[0].bits[0] == 0x5A);
    assert(one_word.pending() == 0);

    // Two words do reach it, its bit is set, so it was delivered and nothing
    // comes back.
    ReliableResend two_words;
    two_words.sent(168, marked(19, 0x5A));
    assert(two_words.lost(167, 200, all_set(2)).empty());
    assert(two_words.pending() == 0);

    // Place 64 (packet 136) needs a third word: lost with two, delivered with
    // three.
    ReliableResend two_short;
    two_short.sent(136, marked(19, 0x5B));
    const auto at_64_short = two_short.lost(135, 200, all_set(2));
    assert(at_64_short.size() == 1);
    assert(at_64_short[0].bits[0] == 0x5B);

    ReliableResend three_words;
    three_words.sent(136, marked(19, 0x5B));
    assert(three_words.lost(135, 200, all_set(3)).empty());
    assert(three_words.pending() == 0);

    // Place 33 (packet 167) is the second bit of the second word: reached by
    // two words and delivered, past them with one and lost.
    ReliableResend at_33_wide;
    at_33_wide.sent(167, marked(19, 0x5C));
    assert(at_33_wide.lost(166, 200, all_set(2)).empty());
    assert(at_33_wide.pending() == 0);

    ReliableResend at_33_narrow;
    at_33_narrow.sent(167, marked(19, 0x5C));
    const auto at_33 = at_33_narrow.lost(166, 200, all_set(1));
    assert(at_33.size() == 1);
    assert(at_33[0].bits[0] == 0x5C);

    // Place 31 (packet 169) is the last bit of the first word, and one word
    // reaches it: delivered, so not lost.
    ReliableResend at_31;
    at_31.sent(169, marked(19, 0x5D));
    assert(at_31.lost(168, 200, all_set(1)).empty());
    assert(at_31.pending() == 0);
}

// Reordered UDP packets carrying an older AckedSeq must never regress out_ack_seq,
// while the first receipt initializes it and 14-bit wraparound still advances.
void out_ack_seq_is_monotonic_under_reordering() {
    uint16_t ack = 0;
    bool seen = false;
    // First receipt initializes even when behind 0 in 14-bit modular order.
    assert(ReliableResend::advance_ack(ack, seen, 0x3FFF));
    assert(seen && ack == 0x3FFF);
    // Forward wrap across 0x3FFF -> 0x0000 -> 0x0003.
    assert(ReliableResend::advance_ack(ack, seen, 0));
    assert(ack == 0);
    // Late reordered packet from before the wrap does not regress ack.
    assert(!ReliableResend::advance_ack(ack, seen, 0x3FFF));
    assert(ack == 0);
    // Duplicate ack does not advance.
    assert(!ReliableResend::advance_ack(ack, seen, 0));
    assert(ack == 0);
    // Newer packet advances, older reordered packet stays ignored.
    assert(ReliableResend::advance_ack(ack, seen, 13));
    assert(ack == 13);
    assert(!ReliableResend::advance_ack(ack, seen, 11));
    assert(ack == 13);
    assert(ReliableResend::advance_ack(ack, seen, 14));
    assert(ack == 14);
}

}  // namespace

int main() {
    a_whole_number_of_bytes_is_copied_exactly();
    the_default_bound_forgets_on_the_two_thousand_forty_ninth();
    a_report_of_no_length_forgets_nothing();
    a_report_far_behind_is_not_a_restart_of_the_sequence();
    the_history_words_are_thirty_two_bits_wide();
    out_ack_seq_is_monotonic_under_reordering();
    std::cout << "reliable_resend edges: whole-byte bunches, the 2048-packet "
                 "bound, a report naming no packet, a report far behind, "
                 "32-bit history words, monotonic ack advance\n";
    return 0;
}
