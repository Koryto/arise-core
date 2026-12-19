#pragma once
// Reliable bunches sent again when the client reports the packet that
// carried them lost (docs/wire-format.md, "Lost packets and reliable
// bunches"; docs/ue5-packet-format-analysis.md for the header).
//
// Every packet the client sends opens with FNetPacketNotify's view of what
// it has received from us: `AckedSeq`, the newest of our packets it has
// processed, and one history bit per packet before that -- set for a packet
// it processed, clear for one it treats as lost. A UE server answers a
// clear bit by sending that packet's reliable bunches again, each under the
// channel sequence it already had, inside a fresh packet
// (`UChannel::ReceivedNak`). A server that does not answer leaves the
// channel stalled for good: the client holds every later reliable bunch of
// that channel back until the missing sequence arrives, and it never does.
//
// That is how the player's health bar froze (2026-09-16). The client spends
// ten seconds loading the world after the ClientRestart, receives more
// packets in that time than its 256-entry ack history holds, and does what
// the engine does then: it treats the overflow as lost until we acknowledge
// a packet it sends afterwards. The stat deltas in that window were never
// resent, the pawn channel waited for them forever, and the health bar
// showed the last value it had. The mobs' bars kept working because their
// channels sent nothing while the window was open.
//
// This class keeps what was sent reliably, by packet sequence, and hands it
// back for the sequences the client reports lost. It knows a packet by its
// sequence and a bunch by its bits and channel; how either is built is not
// its business.
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace aoc::net {

/// One reliable bunch as it went out: its channel, the packet sequence it
/// last rode (a resend records it again under the new one, both for the
/// log), and the bits that were in the packet, sent again as they were.
///
/// Or a marker standing for a packet that cannot be sent again: a captured
/// packet of the bootstrap, spliced whole (`GameServer::send_captured_packet`).
/// Its bunches are the capture's, several to a packet and on several
/// channels, and this server cannot yet read them apart -- the outgoing
/// scanner loses its place on the partial and name headers they carry
/// (`scan_outgoing_packet_chseq`). So what is kept of one is the replay index
/// it was spliced from, and a loss reported for it is said out loud rather
/// than answered. A marker has no bits, belongs to no channel, and is never
/// counted among the bunches a channel waits for (`pending_on`) or among what
/// the record forgets.
struct ReliableFragment {
    uint32_t channel = 0;
    std::vector<uint8_t> bits;
    size_t bit_count = 0;
    std::optional<uint32_t> captured;   // the replay index, for a marker
    uint16_t packet_seq = 0;            // the packet it last rode, for AOC_RELIABLE_TRACE's log
    uint64_t original_serial = 0;       // first send's receipt; retransmission must not move a delivery checkpoint

    /// A copy of `bit_count` bits as a writer holds them, whole bytes.
    static ReliableFragment of(uint32_t channel, const uint8_t* data, size_t bit_count) {
        return {channel, std::vector<uint8_t>(data, data + (bit_count + 7) / 8), bit_count, std::nullopt};
    }
    /// The marker for a spliced captured packet (above).
    static ReliableFragment captured_packet(uint32_t replay_idx) {
        return {0, {}, 0, replay_idx};
    }
    bool marker() const { return captured.has_value(); }
};

/// What the record forgot before the client said a word about it: packets
/// never acknowledged and never reported lost, so neither delivered nor
/// about to be sent again. Two things drop them -- the bound making room
/// (`sent`), and a report too far ahead to read as a loss (`lost`), which is
/// what a client that stops sending for a minute or so can come back with. A
/// loss reported for one of them later finds nothing, and the channel it was
/// on waits for good -- the stall this record exists to prevent, arriving by
/// another door. Counted, so that it is said out loud rather than happening
/// silently.
struct ReliableEviction {
    size_t packets = 0;
    size_t fragments = 0;
    std::map<uint32_t, size_t> channels;   // fragments forgotten, by channel

    bool empty() const { return packets == 0; }
};

class ReliableResend {
public:
    /// Packet sequences are 14 bits wide (`FNetPacketNotify::SequenceNumberT`).
    static constexpr uint16_t kSequenceMask = 0x3FFF;
    /// The client's history covers this many packets before `AckedSeq`
    /// (`FNetPacketNotify::SequenceHistoryT::Size`); anything older that it
    /// has not acknowledged counts as lost, as the engine counts it.
    static constexpr size_t kHistoryBits = 256;
    /// A report that reaches further back than this is not an
    /// acknowledgement but a restart of the sequence, and is not believed.
    static constexpr int32_t kLongestReport = 4096;

    /// Keeps at most this many packets; the oldest are forgotten first. A
    /// packet the client never reports is one it never saw, and its bunches
    /// are gone with it -- the bound exists so a client that stops talking
    /// cannot grow the record without limit. What the bound forgets while
    /// still unacknowledged is counted (`evicted`), not kept: holding it
    /// somewhere else would change how much a long silence resends, and how
    /// much is right is a judgement for a live session, not for this class
    /// (docs/open-defects.md, "A lost packet stalled a channel").
    explicit ReliableResend(size_t capacity = 2048) : capacity_(capacity) {}

    /// A reliable bunch went out in the packet with this sequence. Returns
    /// how many fragments the bound forgot unacknowledged to make room;
    /// `evicted()` has them by channel until `take_evicted()`.
    size_t sent(uint16_t packet_seq, ReliableFragment fragment);

    /// What the record has forgotten unacknowledged since the last take.
    const ReliableEviction& evicted() const { return evicted_; }
    ReliableEviction take_evicted() { return std::exchange(evicted_, {}); }

    /// The client's report, as one packet carries it: `previous` is the
    /// newest of our packets it had acknowledged before, `acked` the newest
    /// now, `history` the words after the packed header, bit 0 of word 0
    /// standing for `acked` itself. Hands back the bunches of every packet
    /// in between that it reports lost, oldest packet first, and forgets
    /// everything up to `acked` -- what was delivered needs no keeping, and
    /// what is handed back is about to be sent under a new sequence.
    ///
    /// `trace`, when non-null, receives `(seq, hadRecord)` for every sequence
    /// this report says was lost, oldest first -- including the ones nothing
    /// was recorded for, which `out` cannot show since it only carries what
    /// there was something to resend. `AOC_RELIABLE_TRACE`'s loss log is the
    /// only caller; a null `trace` costs nothing beyond the pointer check
    /// already needed to gate it.
    std::vector<ReliableFragment> lost(uint16_t previous, uint16_t acked,
                                       const std::vector<uint32_t>& history,
                                       std::vector<std::pair<uint16_t, bool>>* trace = nullptr);

    /// Packets still waiting for the client's word.
    size_t pending() const { return records_.size(); }

    /// Reliable bunches of `channel` still waiting for the client's word:
    /// sent, and neither acknowledged nor forgotten. A bunch handed back by
    /// `lost()` counts again once it is recorded under its new packet, so a
    /// resend in flight keeps the count up. Markers never count.
    ///
    /// Zero is not by itself "the client has everything this channel was
    /// sent": a bunch this record forgot is not waiting any more, and was
    /// never acknowledged either. `ever_forgotten` is that other half, and a
    /// caller asking whether a channel is settled asks both
    /// (net/npc/population_channels.h).
    size_t pending_on(uint32_t channel) const {
        const auto found = pending_by_channel_.find(channel);
        return found == pending_by_channel_.end() ? 0 : found->second;
    }

    /// A local receipt boundary, including everything recorded so far. Preserved across packet-sequence wrap.
    uint64_t checkpoint() const { return serial_; }
    /// Whether this channel still owes data through `checkpoint`, even if that data was retransmitted later.
    bool pending_through(uint32_t channel, uint64_t checkpoint) const;

    /// Whether this record has ever let go of a bunch of `channel` that the
    /// client had not acknowledged -- the bound, the report too far ahead, or
    /// a resend that could not go out (`abandoned`). Such a channel may hold
    /// a gap on the client that nothing will fill any more, for the rest of
    /// the connection. Only `clear()` forgets it.
    bool ever_forgotten(uint32_t channel) const { return forgotten_channels_.count(channel) != 0; }

    /// Fragments `lost()` handed back that could not be sent again: a
    /// resend failed, and it and everything after it were given up
    /// (`resend_lost`). They are neither held nor delivered, so they are
    /// counted as forgotten, as the bound's evictions are, and their channels
    /// marked (`ever_forgotten`). They used to go without a word. One failed
    /// resend is one packet in the count, however many bunches it stopped:
    /// the lost packets they came from are not known here any more. Markers
    /// are only ever a log line and are not counted.
    void abandoned(std::span<const ReliableFragment> fragments);

    /// Everything, the unlogged count too: for a new connection, where
    /// nothing of the old one is owed a word.
    void clear();

    /// `a - b` in the 14-bit sequence space, signed, as the engine compares
    /// sequences: half the space ahead is ahead, the other half is behind.
    static int32_t difference(uint16_t a, uint16_t b) {
        const int32_t half = (kSequenceMask + 1) / 2;
        return ((static_cast<int32_t>(a) - static_cast<int32_t>(b) + half) & kSequenceMask) - half;
    }

    /// Advances `current` to `acked` only on the first receipt (`!seen`) or when `acked` is
    /// strictly ahead in 14-bit modular sequence order, so out-of-order UDP packets never
    /// regress `out_ack_seq`.
    static bool advance_ack(uint16_t& current, bool& seen, uint16_t acked) {
        if (!seen || difference(acked, current) > 0) {
            current = acked;
            seen = true;
            return true;
        }
        return false;
    }

private:
    /// What the history says of the packet `index` places before `acked`:
    /// a set bit is delivered, a clear one lost, and a place the words do
    /// not reach is lost as well -- the engine reads unsent words as zero.
    static bool delivered(const std::vector<uint32_t>& history, size_t index);

    struct Record {
        uint64_t serial = 0;
        std::vector<ReliableFragment> fragments;
    };
    struct Entry {
        uint16_t sequence = 0;
        uint64_t serial = 0;
    };

    /// The bound reaching `entry` (or a report too far ahead to read,
    /// `lost`, reaching all of them). Its sequence may already be gone --
    /// acknowledged or handed back by `lost()`, which is the ordinary case
    /// and forgets nothing -- or may belong to a newer packet by now: the
    /// sequence is 14 bits and wraps every 16384 packets, while the entry
    /// waits for 2048 *recorded* packets, so a quiet connection can bring a
    /// sequence round while its old, acknowledged entry is still queued.
    /// The serial tells the two apart; without it, the old entry would take
    /// the newer packet's bunches with it and count them as forgotten.
    size_t forget(const Entry& entry);

    void unhold(const ReliableFragment& fragment);

    size_t capacity_;
    uint64_t serial_ = 0;
    std::unordered_map<uint16_t, Record> records_;
    std::deque<Entry> order_;   // packets in the order they were first recorded
    ReliableEviction evicted_;
    std::unordered_map<uint32_t, size_t> pending_by_channel_;   // held bunches, by channel
    std::unordered_set<uint32_t> forgotten_channels_;            // see ever_forgotten
};

/// What `resend_lost` made of what `lost()` handed back.
struct ResendOutcome {
    size_t bunches = 0;                    // handed back, the markers aside
    std::map<uint32_t, size_t> sent;       // sent again, by channel
    size_t abandoned = 0;                  // given up: the failed one and all after it
    std::optional<uint32_t> failed_on;     // the channel of the resend that failed
    std::vector<uint32_t> captured;        // the markers' replay indices, said and not sent
    std::map<uint32_t, size_t> undeliverable;  // too big for any packet: given up, by channel

    size_t sent_count() const;
};

/// Answers a loss report: every bunch `lost()` handed back goes out again as
/// it was, oldest first, in a packet of its own, and is kept under that
/// packet's sequence -- `send(fragment)` sends one and returns the sequence
/// its packet carried, or nothing when it could not be sent. Markers are
/// collected, not sent. The first send that fails ends the resend: that
/// bunch and every one after it are given up (`abandoned`), since sending a
/// later one past the gap would only be queued behind it on the client.
///
/// A bunch longer than `max_bits` is never sent again: alone in a packet it
/// still makes a datagram past what the client accepts, which it drops
/// unread, so it would be lost again on every report for as long as the
/// connection lasts -- what two Aven's End trainers' opens did on
/// 2026-10-01, 38,688 times in 21 minutes. It is given up on its own
/// (`abandoned`, so its channel reads `ever_forgotten` and a population
/// index it was on is retired) and counted in `undeliverable`; the bunches
/// after it are still sent, since its channel's gap is the only one it
/// leaves. GameServer::resend_lost_bunches passes kMaxAppendBits
/// (net/connection/outgoing_packet.h); the default sends everything, as
/// before.
///
/// GameServer::resend_lost_bunches is this loop with the socket and the log
/// around it; it is here so that it can be tested without a server.
template <typename Send>
ResendOutcome resend_lost(ReliableResend& record, std::vector<ReliableFragment> lost, Send&& send,
                          size_t max_bits = static_cast<size_t>(-1)) {
    ResendOutcome outcome;
    size_t failed_at = lost.size();
    for (size_t index = 0; index < lost.size(); ++index) {
        auto& fragment = lost[index];
        if (fragment.marker()) {
            outcome.captured.push_back(*fragment.captured);
            continue;
        }
        ++outcome.bunches;
        if (outcome.failed_on) continue;
        if (fragment.bit_count > max_bits) {
            record.abandoned(std::span<const ReliableFragment>(&fragment, 1));
            ++outcome.undeliverable[fragment.channel];
            continue;
        }
        const std::optional<uint16_t> packet = send(static_cast<const ReliableFragment&>(fragment));
        if (!packet) {
            outcome.failed_on = fragment.channel;
            failed_at = index;
            continue;
        }
        const uint32_t channel = fragment.channel;
        record.sent(*packet, std::move(fragment));
        ++outcome.sent[channel];
    }
    if (failed_at < lost.size()) {
        const std::span<const ReliableFragment> rest(lost.data() + failed_at, lost.size() - failed_at);
        for (const auto& fragment : rest) if (!fragment.marker()) ++outcome.abandoned;
        record.abandoned(rest);
    }
    return outcome;
}

/// Sends the fragments of one reliable bunch, one packet each and in order,
/// and keeps every fragment that went under the sequence of the packet that
/// carried it on `channel` -- the loop every reliable send of this server
/// shares, so that none of them can send without keeping. `send(fragment)`
/// sends one fragment and returns the sequence its packet carried, or
/// nothing when it could not be sent; the loop stops there, having kept only
/// what went. Returns how many went.
template <typename Fragments, typename Send>
size_t send_and_keep(ReliableResend& record, uint32_t channel, const Fragments& fragments, Send&& send) {
    size_t went = 0;
    for (const auto& fragment : fragments) {
        const std::optional<uint16_t> packet = send(fragment);
        if (!packet) break;
        record.sent(*packet, ReliableFragment::of(channel, fragment.data(), fragment.bit_pos()));
        ++went;
    }
    return went;
}

}  // namespace aoc::net
