#pragma once
// What this server has received from a client, for the two answers the
// engine expects of a receiver (docs/wire-format.md, "Lost packets and
// reliable bunches", the client's side of it).
//
// `PacketReceipts` is the history half of the FNetPacketNotify header every
// server packet opens with: `AckedSeq`, the newest client packet seen, and
// one bit per packet before it, set for one that arrived. The server used to
// write all ones there, so a client packet the socket dropped (5.9 million
// UDP receive-buffer errors on prod by 2026-10-28) read as delivered and the
// client never sent its reliable bunches again: a foliage start lost that way
// left the player "gathering already" for good, an NMT_Join left the login
// under the map. A clear bit is a NAK, and the client answers it like any UE
// sender (`ReceivedNak`, protocol notes, read through
// `FNetPacketNotify::ProcessReceivedAcks`, unet.txt:4814-4826): the packet's
// reliable bunches go out again, under the channel sequences they had.
//
// `ReliableReceipts` is the receiver's `InReliable` check: a reliable bunch
// whose channel sequence was taken already is dropped. A NAK for a packet
// that only arrived late, or a history word too short for a burst of client
// packets, has the client send a bunch this server already ran; a vendor
// purchase must not run twice.
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <unordered_map>

namespace aoc::net {

class PacketReceipts {
public:
    static constexpr uint16_t kSequenceMask = 0x3FFF;   // 14-bit packet sequence
    // FNetPacketNotify's history, 8 words: the client's own size, the one ReliableResend::kHistoryBits reads our
    // packets against (docs/wire-format.md section 18).
    static constexpr size_t kHistoryBits = 256;

    /// The connection's first sequence: `newest` as UE's InitSequence sets
    /// InAckSeq, and everything before it counted as received -- those
    /// packets never existed, and a NAK for one would ask for nothing.
    void reset(uint16_t newest);

    /// A client packet arrived. A newer one moves `newest` on, an older one
    /// (reordered) only sets its own bit, one past the history is dropped.
    void record(uint16_t seq);

    uint16_t newest() const { return newest_; }

    /// History word `index` as the wire carries it: bit 0 of word 0 is
    /// `newest` itself, bit i of word w the packet 32*w + i before it. A
    /// word past the history (a replayed header may ask for up to 16) is all
    /// ones, as every word was before: too old to know, so not NAKed.
    uint32_t word(size_t index) const;

private:
    uint16_t newest_ = 0;
    std::bitset<kHistoryBits> received_ = std::bitset<kHistoryBits>().set();   // bit i: newest_ - i
};

class ReliableReceipts {
public:
    static constexpr uint16_t kSequenceMask = 0x3FF;    // 10-bit ChSequence on the wire (client_routine line 590)

    /// True the first time a reliable bunch with this channel sequence
    /// arrives on `channel`, false for every repeat. A channel's first
    /// bunch starts its window; sequences more than half the space ahead
    /// of the newest count as behind it, as UE's MakeRelative reads them.
    /// Past kMaxChannels a new channel is not tracked and every bunch on it
    /// runs: the index is the client's to choose, and the map must not grow
    /// with it (InboundPartialBunches caps itself the same way).
    bool take(uint32_t channel, uint16_t ch_seq);

    // A client sends reliably on ch 0, its controller, its pawn and a ride or two; 64 leaves room for any of that.
    static constexpr size_t kMaxChannels = 64;

private:
    struct Window {
        uint16_t newest = 0;
        std::bitset<kSequenceMask + 1> taken;
    };
    std::unordered_map<uint32_t, Window> channels_;
};

}  // namespace aoc::net
