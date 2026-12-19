// Reliable bunches come back for the packets the client reports lost, and
// for nothing else (net/reliable_resend.h).
#include "net/connection/reliable_resend.h"

#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <vector>

using aoc::net::ReliableFragment;
using aoc::net::ReliableResend;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

static ReliableFragment fragment(uint32_t channel, uint8_t marker) {
    return ReliableFragment::of(channel, std::vector<uint8_t>{marker, 0xAA}.data(), 12);
}

// A history whose bit `index` (distance back from the acked packet) is
// clear for every index listed, set everywhere else the words reach.
static std::vector<uint32_t> history(std::vector<size_t> lost_indices, size_t words = 1) {
    std::vector<uint32_t> out(words, 0xFFFFFFFFu);
    for (const auto index : lost_indices) out[index / 32] &= ~(1u << (index % 32));
    return out;
}

static void delivered_packets_are_forgotten_and_nothing_comes_back() {
    ReliableResend resend;
    resend.sent(10, fragment(19, 1));
    resend.sent(11, fragment(19, 2));
    CHECK(resend.pending() == 2);
    const auto back = resend.lost(9, 11, history({}));
    CHECK(back.empty());
    CHECK(resend.pending() == 0);
}

static void a_lost_packet_hands_its_bunches_back_oldest_first() {
    ReliableResend resend;
    resend.sent(10, fragment(19, 1));
    resend.sent(10, fragment(21, 2));   // two bunches in one packet
    resend.sent(11, fragment(19, 3));
    resend.sent(12, fragment(19, 4));
    // Acked 12; index 2 (packet 10) and index 1 (packet 11) lost, 12 delivered.
    const auto back = resend.lost(9, 12, history({2, 1}));
    CHECK(back.size() == 3);
    if (back.size() == 3) {
        CHECK(back[0].channel == 19 && back[0].bits[0] == 1);
        CHECK(back[1].channel == 21 && back[1].bits[0] == 2);
        CHECK(back[2].bits[0] == 3);
        CHECK(back[0].bit_count == 12);
        CHECK(back[0].packet_seq == 10 && back[2].packet_seq == 11); // named in the resend log
    }
    CHECK(resend.pending() == 0);
    // Reported once: a second report about the same range brings nothing.
    CHECK(resend.lost(9, 12, history({2, 1})).empty());
}

static void a_packet_beyond_the_history_words_counts_as_lost() {
    ReliableResend resend;
    resend.sent(100, fragment(19, 1));
    resend.sent(140, fragment(19, 2));
    // Acked 140 with one word: packet 100 is 40 back, past the 32 bits sent.
    const auto back = resend.lost(99, 140, history({}, 1));
    CHECK(back.size() == 1);
    if (!back.empty()) CHECK(back[0].bits[0] == 1);
    // With two words it is inside the history and the set bit means delivered.
    ReliableResend again;
    again.sent(100, fragment(19, 1));
    CHECK(again.lost(99, 140, history({}, 2)).empty());
}

static void a_packet_older_than_the_whole_history_is_lost() {
    ReliableResend resend;
    resend.sent(1000, fragment(19, 1));
    const auto back = resend.lost(999, static_cast<uint16_t>(1000 + ReliableResend::kHistoryBits), history({}, 8));
    CHECK(back.size() == 1);
}

static void sequences_wrap_at_fourteen_bits() {
    ReliableResend resend;
    resend.sent(0x3FFE, fragment(19, 1));
    resend.sent(0x3FFF, fragment(19, 2));
    resend.sent(0, fragment(19, 3));
    resend.sent(1, fragment(19, 4));
    CHECK(ReliableResend::difference(1, 0x3FFE) == 3);
    CHECK(ReliableResend::difference(0x3FFE, 1) == -3);
    // Acked 1; index 2 = packet 0x3FFF lost.
    const auto back = resend.lost(0x3FFD, 1, history({2}));
    CHECK(back.size() == 1);
    if (!back.empty()) CHECK(back[0].bits[0] == 2);
    CHECK(resend.pending() == 0);

    // The bound across the wrap: with room for two, recording packet 0
    // forgets 0x3FFE -- the oldest, though its sequence is the larger -- and
    // counts it; a report across the wrap then finds only what is still held.
    ReliableResend tight(2);
    CHECK(tight.sent(0x3FFE, fragment(19, 1)) == 0);
    CHECK(tight.sent(0x3FFF, fragment(19, 2)) == 0);
    CHECK(tight.sent(0, fragment(19, 3)) == 1);
    CHECK(tight.evicted().packets == 1);
    CHECK(tight.evicted().channels.count(19) && tight.evicted().channels.at(19) == 1);
    CHECK(tight.pending() == 2);
    // Acked 0; every packet since 0x3FFD lost: only 0x3FFF and 0 come back.
    const auto held = tight.lost(0x3FFD, 0, history({2, 1, 0}));
    CHECK(held.size() == 2);
    if (held.size() == 2) CHECK(held[0].bits[0] == 2 && held[1].bits[0] == 3);
    CHECK(tight.pending() == 0);
}

static void a_report_going_backwards_or_restarting_changes_nothing() {
    ReliableResend resend;
    resend.sent(50, fragment(19, 1));
    CHECK(resend.lost(50, 49, history({0})).empty());
    CHECK(resend.pending() == 1);
    // A jump wider than any real report is a restarted sequence: forgotten, not resent.
    CHECK(resend.lost(50, static_cast<uint16_t>(50 + ReliableResend::kLongestReport + 1), history({}, 8)).empty());
    CHECK(resend.pending() == 0);
    // Forgotten unacknowledged, so counted like the bound's evictions -- it
    // used to go without a word.
    CHECK(resend.evicted().packets == 1);
    CHECK(resend.evicted().channels.count(19) && resend.evicted().channels.at(19) == 1);

    // A count the bound made and nobody has taken yet (the warning waits out
    // its rate limit) survives the jump, and adds to it; what was already
    // acknowledged is not counted.
    ReliableResend waiting(2);
    waiting.sent(1, fragment(3, 1));
    waiting.sent(2, fragment(3, 2));
    CHECK(waiting.lost(1, 2, history({})).empty());   // 2 delivered
    CHECK(waiting.sent(3, fragment(19, 3)) == 1);      // 1 forgotten by the bound
    CHECK(waiting.lost(2, static_cast<uint16_t>(2 + ReliableResend::kLongestReport + 1), history({}, 8)).empty());
    CHECK(waiting.pending() == 0);
    const auto forgotten = waiting.take_evicted();
    CHECK(forgotten.packets == 2);
    CHECK(forgotten.fragments == 2);
    CHECK(forgotten.channels.count(3) && forgotten.channels.at(3) == 1);
    CHECK(forgotten.channels.count(19) && forgotten.channels.at(19) == 1);
    // And the record still works afterwards.
    waiting.sent(9000, fragment(3, 4));
    CHECK(waiting.lost(8999, 9000, history({0})).size() == 1);
}

static void the_record_is_bounded() {
    ReliableResend resend(4);
    for (uint16_t seq = 1; seq <= 6; ++seq) resend.sent(seq, fragment(19, static_cast<uint8_t>(seq)));
    CHECK(resend.pending() == 4);
    // Packets 1 and 2 were forgotten; a loss report about them brings nothing.
    const auto back = resend.lost(0, 6, history({5, 4, 0}));
    CHECK(back.size() == 1);   // packet 6 (index 0) is the only one left and lost
    if (!back.empty()) CHECK(back[0].bits[0] == 6);
}

// What the bound forgets before the client has said a word about it is
// counted, by packet, fragment and channel -- it used to go silently.
static void what_the_bound_forgets_unacknowledged_is_counted() {
    ReliableResend resend(4);
    const uint32_t channels[6] = {19, 3, 19, 3, 3, 19};
    size_t returned = 0;
    for (uint16_t seq = 1; seq <= 6; ++seq)
        returned += resend.sent(seq, fragment(channels[seq - 1], static_cast<uint8_t>(seq)));
    CHECK(returned == 2);
    CHECK(resend.pending() == 4);
    const auto forgotten = resend.take_evicted();
    CHECK(forgotten.packets == 2);
    CHECK(forgotten.fragments == 2);
    CHECK(forgotten.channels.size() == 2);
    CHECK(forgotten.channels.count(19) && forgotten.channels.at(19) == 1);   // packet 1
    CHECK(forgotten.channels.count(3) && forgotten.channels.at(3) == 1);     // packet 2
    // Taken once: the next take is empty until the bound forgets again.
    CHECK(resend.take_evicted().empty());
    CHECK(resend.evicted().empty());

    // A packet of several bunches is one packet and all of its fragments.
    ReliableResend packed(2);
    packed.sent(1, fragment(3, 1));
    packed.sent(1, fragment(19, 2));
    packed.sent(1, fragment(3, 3));
    packed.sent(2, fragment(19, 4));
    CHECK(packed.sent(3, fragment(19, 5)) == 3);
    CHECK(packed.evicted().packets == 1);
    CHECK(packed.evicted().fragments == 3);
    CHECK(packed.evicted().channels.count(3) && packed.evicted().channels.at(3) == 2);
    CHECK(packed.evicted().channels.count(19) && packed.evicted().channels.at(19) == 1);
    // A new connection starts with nothing to report.
    packed.clear();
    CHECK(packed.evicted().empty());
}

// The order the bound works through still holds the packets `lost()` has
// acknowledged; reaching them forgets nothing and counts nothing.
static void what_was_acknowledged_is_not_counted_when_the_bound_reaches_it() {
    ReliableResend resend(4);
    for (uint16_t seq = 1; seq <= 4; ++seq) resend.sent(seq, fragment(3, static_cast<uint8_t>(seq)));
    CHECK(resend.lost(0, 4, history({})).empty());   // all four delivered
    CHECK(resend.pending() == 0);
    size_t returned = 0;
    for (uint16_t seq = 5; seq <= 8; ++seq) returned += resend.sent(seq, fragment(3, static_cast<uint8_t>(seq)));
    CHECK(returned == 0);
    CHECK(resend.evicted().empty());
    CHECK(resend.pending() == 4);
    // Packets handed back as lost are gone from the record too, and not
    // counted as forgotten when the bound passes them.
    CHECK(resend.lost(4, 8, history({3, 2, 1, 0})).size() == 4);
    for (uint16_t seq = 9; seq <= 12; ++seq) returned += resend.sent(seq, fragment(3, static_cast<uint8_t>(seq)));
    CHECK(returned == 0);
    CHECK(resend.evicted().empty());
}

// A sequence comes round every 16384 packets while its old, acknowledged
// entry can still be waiting in the order: the bound reaching the old entry
// must leave the newer packet's bunches alone.
static void a_sequence_come_round_is_not_forgotten_through_its_old_entry() {
    ReliableResend resend(4);
    resend.sent(5, fragment(19, 1));
    CHECK(resend.lost(4, 5, history({})).empty());   // delivered
    // 16384 packets later, sequence 5 again, and not acknowledged yet.
    resend.sent(5, fragment(19, 2));
    resend.sent(6, fragment(19, 3));
    resend.sent(7, fragment(19, 4));
    // The order is now full: old 5, new 5, 6, 7. Room for 8 takes the old 5.
    CHECK(resend.sent(8, fragment(19, 5)) == 0);
    CHECK(resend.evicted().empty());
    CHECK(resend.pending() == 4);
    // The new 5 is still there to be resent.
    const auto back = resend.lost(4, 8, history({3}));
    CHECK(back.size() == 1);
    if (!back.empty()) CHECK(back[0].bits[0] == 2);

    // The same at the very front: the order full of acknowledged entries and
    // the front one's sequence coming round. The new record must survive its
    // own insertion (before, it was erased in the same call that made it).
    ReliableResend tight(2);
    tight.sent(5, fragment(3, 1));
    tight.sent(6, fragment(3, 2));
    CHECK(tight.lost(4, 6, history({})).empty());
    tight.sent(5, fragment(3, 3));
    CHECK(tight.pending() == 1);
    CHECK(tight.evicted().empty());
    const auto again = tight.lost(4, 5, history({0}));
    CHECK(again.size() == 1);
    if (!again.empty()) CHECK(again[0].channel == 3 && again[0].bits[0] == 3);
}

// A stand-in for the writer a bunch is built in: what send_and_keep asks of a
// fragment is its bytes and its length in bits.
struct Bunch {
    std::vector<uint8_t> bytes;
    size_t bits = 0;
    const uint8_t* data() const { return bytes.data(); }
    size_t bit_pos() const { return bits; }
};

// The packet sequence as the connection counts it, and a send that fails
// from the fragment `fail_at` on (counting from 0).
struct Wire {
    uint16_t out_seq = 0;
    size_t sends = 0;
    size_t fail_at = static_cast<size_t>(-1);
    std::optional<uint16_t> operator()(const Bunch&) {
        if (sends++ >= fail_at) return std::nullopt;
        const uint16_t packet = out_seq;
        out_seq = (out_seq + 1) & ReliableResend::kSequenceMask;
        return packet;
    }
};

static std::vector<Bunch> controller_rpc_fragments() {
    return {{{0x11, 0x01}, 9}, {{0x22, 0x02}, 10}, {{0x33, 0x03, 0x07}, 19}};
}

static void every_fragment_that_went_is_kept_under_its_packet() {
    ReliableResend resend;
    Wire wire;
    wire.out_seq = 0x3FFE;   // and across the wrap
    const auto fragments = controller_rpc_fragments();
    CHECK(aoc::net::send_and_keep(resend, 3, fragments, [&](const Bunch& b) { return wire(b); }) == 3);
    CHECK(wire.out_seq == 1);
    CHECK(resend.pending() == 3);
    // Delivered, all three: nothing comes back.
    CHECK(resend.lost(0x3FFD, 0, history({})).empty());
    CHECK(resend.pending() == 0);
}

static void a_send_that_fails_keeps_only_what_went() {
    ReliableResend resend;
    Wire wire;
    wire.out_seq = 40;
    wire.fail_at = 1;
    const auto fragments = controller_rpc_fragments();
    CHECK(aoc::net::send_and_keep(resend, 3, fragments, [&](const Bunch& b) { return wire(b); }) == 1);
    CHECK(wire.sends == 2);        // stopped at the failure, the third never tried
    CHECK(resend.pending() == 1);
    // Packet 41 never went; a report reaching it finds nothing under it.
    const auto back = resend.lost(39, 41, history({1, 0}));
    CHECK(back.size() == 1);
    if (!back.empty()) CHECK(back[0].bits[0] == 0x11);
}

// The controller channel's RPCs were sent and never kept, so a loss report
// for their packet brought nothing back and channel 3 stalled. Kept, the
// report hands them back as they went, channel and bits.
static void a_reported_loss_hands_back_the_controller_fragments() {
    ReliableResend resend;
    Wire wire;
    wire.out_seq = 100;
    const auto fragments = controller_rpc_fragments();
    aoc::net::send_and_keep(resend, 3, fragments, [&](const Bunch& b) { return wire(b); });
    // Acked 102: 100 and 102 lost, 101 delivered.
    const auto back = resend.lost(99, 102, history({2, 0}));
    CHECK(back.size() == 2);
    if (back.size() == 2) {
        CHECK(back[0].channel == 3 && back[1].channel == 3);
        CHECK(back[0].bits == fragments[0].bytes && back[0].bit_count == 9);
        CHECK(back[1].bits == fragments[2].bytes && back[1].bit_count == 19);
    }
    CHECK(resend.pending() == 0);
}

// What each channel still has waiting, which is what a population index is
// given back on (net/npc/population_channels.h): up on a send, down on an
// acknowledgement, down and up again across a loss and its resend, down for
// good -- and the channel marked -- when the bound or a jump forgets it.
static void a_channel_counts_what_it_has_waiting() {
    ReliableResend resend;
    CHECK(resend.pending_on(8192) == 0);
    resend.sent(10, fragment(8192, 1));   // a population open
    resend.sent(11, fragment(8192, 2));   // its close
    resend.sent(11, fragment(19, 3));     // another channel in the same packet
    CHECK(resend.pending_on(8192) == 2);
    CHECK(resend.pending_on(19) == 1);
    // 10 delivered, 11 not yet reported.
    CHECK(resend.lost(9, 10, history({})).empty());
    CHECK(resend.pending_on(8192) == 1);
    // 11 reported lost: handed back, and not waiting any more until it is
    // recorded again under the packet that carries it next.
    const auto back = resend.lost(10, 11, history({0}));
    CHECK(back.size() == 2);
    CHECK(resend.pending_on(8192) == 0);
    CHECK(resend.pending_on(19) == 0);
    for (const auto& again : back) resend.sent(12, again);
    CHECK(resend.pending_on(8192) == 1);
    CHECK(resend.pending_on(19) == 1);
    // A resend is a send like any other: acknowledged, the channel is settled.
    CHECK(resend.lost(11, 12, history({})).empty());
    CHECK(resend.pending_on(8192) == 0);
    CHECK(!resend.ever_forgotten(8192));
}

// A mount's own channel (200, the first of the ring, net/npc/mount_channels.h)
// is kept like any other since Discord bugs R2-3 and R2-4: before, nothing on
// it was, and a lost packet held every later bunch there -- a dismissed
// mount's bIsDesummoning and its close among them -- for the rest of the
// connection, so the mount stood on that client until a relog. Kept, the
// loss report hands the dismiss's last two bunches back in their order, and
// the channel waits for them -- which is what keeps the summon's ring off it
// (`next_mount_slot`) -- until the client has acknowledged them again. The
// run-off moves between them go unreliably, as retail's do, and are never
// recorded at all.
//
// The record itself knows nothing of mounts: what it does with channel 200 it
// does with any channel, and the cases above already cover a loss handed back
// in order and `pending_on`. This one is the dismiss's sequence written out,
// as `next_mount_slot` reads it; that GameServer keeps the mount's bunches at
// all is pinned by test_mount_channel_sends, out of the source.
static void a_lost_mount_close_is_handed_back_and_holds_its_channel() {
    ReliableResend resend;
    resend.sent(20, fragment(200, 1));   // the open's first piece
    resend.sent(21, fragment(200, 2));   // its second
    resend.sent(30, fragment(200, 3));   // the dismiss: safe while it leaves, then dissolving
    resend.sent(31, fragment(9, 4));     // the rider's own pawn channel, beside it
    CHECK(resend.lost(19, 31, history({})).empty());
    CHECK(resend.pending_on(200) == 0);
    // ...3.1 s of run-off moves, unreliable, never sent through the record...
    resend.sent(40, fragment(200, 5));   // bIsDesummoning cleared
    resend.sent(41, fragment(200, 6));   // the close
    resend.sent(42, fragment(9, 7));     // MountablePet cleared, on the pawn channel
    CHECK(resend.pending_on(200) == 2);
    CHECK(resend.pending_on(201) == 0);
    // Acked 42: 40 and 41 lost, 42 delivered.
    const auto back = resend.lost(31, 42, history({2, 1}));
    CHECK(back.size() == 2);
    if (back.size() != 2) return;
    CHECK(back[0].channel == 200 && back[0].bits[0] == 5);
    CHECK(back[1].channel == 200 && back[1].bits[0] == 6);   // the close, after the bunch before it
    CHECK(resend.pending_on(200) == 0);   // handed back: waiting again only once sent again
    // Sent again, each in a packet of its own: the channel is not settled until both are acknowledged.
    resend.sent(43, back[0]);
    resend.sent(44, back[1]);
    CHECK(resend.pending_on(200) == 2);
    CHECK(resend.lost(42, 43, history({})).empty());
    CHECK(resend.pending_on(200) == 1);
    CHECK(resend.lost(43, 44, history({})).empty());
    CHECK(resend.pending_on(200) == 0);
    CHECK(!resend.ever_forgotten(200));   // settled: the ring may open it again
}

static void a_channel_the_record_forgot_stays_marked() {
    // The bound.
    ReliableResend tight(2);
    tight.sent(1, fragment(8193, 1));
    tight.sent(2, fragment(8194, 2));
    tight.sent(3, fragment(8194, 3));   // forgets packet 1
    CHECK(tight.pending_on(8193) == 0);
    CHECK(tight.ever_forgotten(8193));
    CHECK(!tight.ever_forgotten(8194));
    CHECK(tight.pending_on(8194) == 2);
    // Delivered afterwards, a channel forgotten once stays marked: the gap is
    // still on the client.
    tight.sent(4, fragment(8193, 4));
    CHECK(tight.lost(0, 4, history({})).empty());
    CHECK(tight.pending_on(8193) == 0);
    CHECK(tight.ever_forgotten(8193));

    // The report too far ahead: everything held is forgotten, every channel marked.
    ReliableResend jump;
    jump.sent(50, fragment(8195, 1));
    jump.sent(51, fragment(3, 2));
    CHECK(jump.lost(49, static_cast<uint16_t>(49 + ReliableResend::kLongestReport + 1), history({}, 8)).empty());
    CHECK(jump.pending_on(8195) == 0 && jump.pending_on(3) == 0);
    CHECK(jump.ever_forgotten(8195) && jump.ever_forgotten(3));

    // A resend that could not go out.
    ReliableResend failed;
    failed.sent(7, fragment(8196, 1));
    const auto back = failed.lost(6, 7, history({0}));
    CHECK(back.size() == 1);
    failed.abandoned(back);
    CHECK(failed.pending_on(8196) == 0);
    CHECK(failed.ever_forgotten(8196));
    CHECK(failed.evicted().fragments == 1);
    CHECK(failed.evicted().channels.count(8196));

    // What was acknowledged is not forgotten when the bound passes it.
    ReliableResend settled(2);
    settled.sent(1, fragment(8197, 1));
    CHECK(settled.lost(0, 1, history({})).empty());
    settled.sent(2, fragment(3, 2));
    settled.sent(3, fragment(3, 3));
    CHECK(!settled.ever_forgotten(8197));

    // A new connection forgets all of it.
    tight.clear();
    CHECK(!tight.ever_forgotten(8193));
    CHECK(tight.pending_on(8194) == 0);
}

// A spliced captured packet is kept as a marker: its loss comes back so it
// can be said, but it is no channel's bunch -- nothing waits on it, and the
// bound forgetting it forgets nothing anyone counts.
static void a_captured_packet_is_a_marker_not_a_bunch() {
    ReliableResend resend(2);
    resend.sent(20, ReliableFragment::captured_packet(41));
    CHECK(resend.pending() == 1);
    CHECK(resend.pending_on(0) == 0);
    const auto back = resend.lost(19, 20, history({0}));
    CHECK(back.size() == 1);
    if (!back.empty()) {
        CHECK(back[0].marker());
        CHECK(back[0].captured && *back[0].captured == 41);
        CHECK(back[0].bit_count == 0);
    }
    resend.abandoned(back);
    CHECK(resend.evicted().empty());
    CHECK(!resend.ever_forgotten(0));

    resend.sent(21, ReliableFragment::captured_packet(42));
    resend.sent(22, fragment(3, 1));
    CHECK(resend.sent(23, fragment(3, 2)) == 0);   // the bound takes the marker
    CHECK(resend.evicted().empty());
    CHECK(!resend.ever_forgotten(0));
    CHECK(!fragment(3, 1).marker());
}

// The resend loop (GameServer::resend_lost_bunches is this with a socket):
// a packet reported lost carrying a marker and three bunches, the second
// send failing. The first goes and is kept again; the failed one and the one
// after it are given up -- counted once as a packet, their channels marked
// forgotten -- and the marker is collected, not sent.
static void a_resend_that_fails_partway_gives_up_the_rest() {
    ReliableResend resend;
    resend.sent(30, ReliableFragment::captured_packet(77));
    resend.sent(30, fragment(19, 1));
    resend.sent(30, fragment(8200, 2));
    resend.sent(30, fragment(3, 3));
    auto back = resend.lost(29, 30, history({0}));
    CHECK(back.size() == 4);
    std::vector<uint8_t> sent_markers;
    uint16_t next = 31;
    int calls = 0;
    const auto outcome = aoc::net::resend_lost(resend, std::move(back),
        [&](const ReliableFragment& again) -> std::optional<uint16_t> {
            ++calls;
            CHECK(!again.marker());
            if (calls == 2) return std::nullopt;   // the second send fails
            sent_markers.push_back(again.bits[0]);
            return next++;
        });
    CHECK(calls == 2);                               // nothing tried past the failure
    CHECK(outcome.bunches == 3);
    CHECK(outcome.sent_count() == 1);
    CHECK(outcome.sent.count(19) && outcome.sent.at(19) == 1);
    CHECK(outcome.failed_on && *outcome.failed_on == 8200);
    CHECK(outcome.abandoned == 2);
    CHECK(outcome.captured.size() == 1 && outcome.captured[0] == 77);
    CHECK(sent_markers.size() == 1 && sent_markers[0] == 1);
    // What went is held again under its new packet; what was given up is not.
    CHECK(resend.pending() == 1);
    CHECK(resend.pending_on(19) == 1);
    CHECK(resend.pending_on(8200) == 0 && resend.pending_on(3) == 0);
    CHECK(!resend.ever_forgotten(19));
    CHECK(resend.ever_forgotten(8200) && resend.ever_forgotten(3));
    CHECK(resend.evicted().packets == 1);
    CHECK(resend.evicted().fragments == 2);
    // The resent one is acknowledged like any other send.
    CHECK(resend.lost(30, 31, history({})).empty());
    CHECK(resend.pending_on(19) == 0);

    // Nothing fails: everything goes, nothing is forgotten.
    ReliableResend clean;
    clean.sent(40, fragment(19, 1));
    clean.sent(40, fragment(19, 2));
    const auto all = aoc::net::resend_lost(clean, clean.lost(39, 40, history({0})),
        [&](const ReliableFragment&) -> std::optional<uint16_t> { return next++; });
    CHECK(all.sent_count() == 2 && all.abandoned == 0 && !all.failed_on);
    CHECK(clean.evicted().empty());
    CHECK(clean.pending_on(19) == 2);
}

// A bunch too long for any packet is a datagram the client drops unread
// however often it goes: two Aven's End trainers' opens were, and the
// resend sent them again on every report for 21 minutes (2026-10-01). Past
// `max_bits` it is given up on its own -- its channel forgotten, the way a
// population index gets retired -- and the bunches after it, on its channel
// and others, are still sent.
static void a_bunch_no_packet_carries_is_given_up_not_sent_forever() {
    constexpr size_t kMax = 8060;   // aoc::net::kMaxAppendBits
    const auto sized = [](uint32_t channel, uint8_t marker, size_t bits) {
        std::vector<uint8_t> bytes((bits + 7) / 8, 0);
        bytes[0] = marker;
        return ReliableFragment::of(channel, bytes.data(), bits);
    };
    ReliableResend resend;
    resend.sent(10, sized(8440, 1, kMax + 12));    // the trainer's Initial
    resend.sent(11, sized(19, 2, 300));
    resend.sent(12, sized(8440, 3, kMax));         // as long as one can be, and fits
    resend.sent(13, sized(8466, 4, 9000));
    const auto back = resend.lost(9, 14, history({4, 3, 2, 1}));
    CHECK(back.size() == 4);
    std::vector<uint8_t> went;
    uint16_t next = 20;
    const auto outcome = aoc::net::resend_lost(resend, back,
        [&](const ReliableFragment& again) -> std::optional<uint16_t> {
            CHECK(again.bit_count <= kMax);
            went.push_back(again.bits[0]);
            return next++;
        },
        kMax);
    CHECK((went == std::vector<uint8_t>{2, 3}));
    CHECK(outcome.bunches == 4 && outcome.sent_count() == 2 && outcome.abandoned == 0 && !outcome.failed_on);
    CHECK(outcome.undeliverable.size() == 2);
    CHECK(outcome.undeliverable.count(8440) && outcome.undeliverable.at(8440) == 1);
    CHECK(outcome.undeliverable.count(8466) && outcome.undeliverable.at(8466) == 1);
    CHECK(resend.ever_forgotten(8440) && resend.ever_forgotten(8466) && !resend.ever_forgotten(19));
    CHECK(resend.pending_on(8440) == 1 && resend.pending_on(19) == 1 && resend.pending_on(8466) == 0);
    CHECK(resend.evicted().fragments == 2);
    // Reported lost again, nothing of the two comes back to be sent.
    const auto again = resend.lost(14, 22, history({2, 1}));   // 20 and 21, the two that went
    CHECK(again.size() == 2);
    for (const auto& fragment : again) CHECK(fragment.bit_count <= kMax);

    // Without `max_bits` everything goes, as before.
    ReliableResend plain;
    plain.sent(10, sized(8440, 1, kMax + 12));
    const auto unlimited = aoc::net::resend_lost(plain, plain.lost(9, 10, history({0})),
        [&](const ReliableFragment&) -> std::optional<uint16_t> { return next++; });
    CHECK(unlimited.sent_count() == 1 && unlimited.undeliverable.empty());
}

static void a_checkpoint_waits_for_old_resends_but_not_later_channel_traffic() {
    ReliableResend resend;
    resend.sent(0x3FFE, fragment(19, 1));
    resend.sent(0x3FFF, fragment(19, 2));
    const auto checkpoint = resend.checkpoint();
    CHECK(resend.pending_through(19, checkpoint));
    const auto back = resend.lost(0x3FFD, 0x3FFF, history({1}));
    CHECK(back.size() == 1 && back.front().original_serial <= checkpoint);
    resend.sent(0, back.front()); // first send's receipt survives the new packet number and wrap
    resend.sent(1, fragment(19, 3));
    resend.sent(2, ReliableFragment::captured_packet(123));
    CHECK(resend.pending_through(19, checkpoint));
    CHECK(resend.lost(0x3FFF, 0, history({})).empty());
    CHECK(resend.pending_on(19) == 1 && !resend.pending_through(19, checkpoint));
    CHECK(!resend.pending_through(3, checkpoint));
    const auto after = resend.checkpoint();
    CHECK(after > checkpoint && resend.pending_through(19, after));
    resend.clear();
    CHECK(!resend.pending_through(19, after));
    resend.sent(3, fragment(19, 4));
    CHECK(resend.checkpoint() > after && !resend.pending_through(19, after));
    CHECK(resend.pending_through(19, resend.checkpoint()));
}

int main() {
    a_checkpoint_waits_for_old_resends_but_not_later_channel_traffic();
    delivered_packets_are_forgotten_and_nothing_comes_back();
    a_lost_packet_hands_its_bunches_back_oldest_first();
    a_packet_beyond_the_history_words_counts_as_lost();
    a_packet_older_than_the_whole_history_is_lost();
    sequences_wrap_at_fourteen_bits();
    a_report_going_backwards_or_restarting_changes_nothing();
    the_record_is_bounded();
    what_the_bound_forgets_unacknowledged_is_counted();
    what_was_acknowledged_is_not_counted_when_the_bound_reaches_it();
    a_sequence_come_round_is_not_forgotten_through_its_old_entry();
    every_fragment_that_went_is_kept_under_its_packet();
    a_send_that_fails_keeps_only_what_went();
    a_reported_loss_hands_back_the_controller_fragments();
    a_channel_counts_what_it_has_waiting();
    a_lost_mount_close_is_handed_back_and_holds_its_channel();
    a_channel_the_record_forgot_stays_marked();
    a_captured_packet_is_a_marker_not_a_bunch();
    a_resend_that_fails_partway_gives_up_the_rest();
    a_bunch_no_packet_carries_is_given_up_not_sent_forever();
    if (failures) { std::printf("%d failure(s)\n", failures); return EXIT_FAILURE; }
    std::printf("ALL PASSED\n");
    return EXIT_SUCCESS;
}
