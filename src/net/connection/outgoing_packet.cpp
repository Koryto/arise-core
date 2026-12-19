#include "net/connection/outgoing_packet.h"

#include "net/bunch_generator.h"
#include "net/connection/client_state.h"
#include "net/connection/outgoing_chseq_scan.h"
#include "net/connection/reliable_trace.h"
#include "net/connection/sc_packet_prefix.h"
#include "net/connection/tick_batch_slab.h"
#include "protocol/wire/bit_copy.h"
#include "protocol/wire/ue5_primitives.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstring>
#include <type_traits>

namespace aoc::net {

std::string describe_outgoing_bunches(const uint8_t* packet, size_t len) {
    std::string text;
    for (const auto& b : scan_outgoing_packet(packet, len)) {
        if (!text.empty()) text += "; ";
        text += "ch " + std::to_string(b.channel);
        if (b.reliable) text += " chSeq " + std::to_string(b.ch_seq);
        text += " bits " + std::to_string(b.bunch_data_bits);
        if (b.open) text += " open";
        if (b.close) text += " close";
        if (b.partial) text += " partial";
        if (!b.reliable) text += " unreliable";
    }
    return text.empty() ? "no bunch read" : text;
}

namespace {

// The packet-open shape frame_bunch and OutgoingPacketBuilder both need:
// the sc_packet_prefix (net/connection/sc_packet_prefix.h) + PacketInfo
// (hasPacketInfo=1, jitter=1023 (max), no ServerFrameTime). Lands `off` at
// kPacketPrefixBits, ready for the first bunch's bits. Does not touch
// cs.out_seq -- the caller reads it for the packet's own reserved sequence,
// on its own schedule (frame_bunch reads it once and advances immediately;
// OutgoingPacketBuilder reads it once per packet and defers the advance to
// flush).
void write_packet_open(uint8_t* buf, size_t cap, size_t& off, const ClientState& cs) {
    off = 0;
    write_sc_packet_prefix(buf, cap, off, cs, /*handshake=*/false);
    ue5::write_bits(buf, cap, off, 1,    1);
    ue5::write_bits(buf, cap, off, 1023, 10);
    ue5::write_bits(buf, cap, off, 0,    1);
}

// The packet-close shape frame_bunch and OutgoingPacketBuilder both need:
// the AoC PacketHandler's extra sentinel bit (see frame_bunch's own comment
// on it) then ue5::add_termination. Returns the packet's total byte length.
size_t write_packet_close(uint8_t* buf, size_t cap, size_t off) {
    ue5::write_bits(buf, cap, off, 1, 1);
    return ue5::add_termination(buf, cap, off);
}

}  // namespace

FramedPacket frame_bunch(uint8_t* buf, size_t cap, ClientState& cs,
                          const uint8_t* bunch_data, size_t bunch_bits) {
    size_t off;
    write_packet_open(buf, cap, off, cs);

    // The bunch's bits (ue5::copy_bits: what a write_bits(.., 1) per bit wrote; test_bit_copy).
    ue5::copy_bits(buf, cap, off, bunch_data, 0, bunch_bits);

    FramedPacket packet;
    packet.length   = write_packet_close(buf, cap, off);
    packet.sequence = cs.out_seq;
    cs.out_seq = (cs.out_seq + 1) & ClientState::SEQ_MASK;
    return packet;
}

FramedPacket frame_generated_bunch(uint8_t* buf, size_t cap, ClientState& cs, const aoc::GeneratedBunch& gb) {
    size_t off;
    write_packet_open(buf, cap, off, cs);

    // Bunch header: unreliable, non-control
    ue5::write_bits(buf, cap, off, 0, 1);                                   // bControl=0
    ue5::write_bits(buf, cap, off, gb.b_is_replication_paused ? 1 : 0, 1);  // bIsReplicationPaused
    ue5::write_bits(buf, cap, off, 0, 1);                                   // bReliable=0
    ue5::write_sip(buf, cap, off, gb.channel);                              // ChIndex (SerializeIntPacked)
    ue5::write_bits(buf, cap, off, 0, 1);                                   // bHasExports=0
    ue5::write_bits(buf, cap, off, 0, 1);                                   // bHasMustMap=0 (a.k.a. bGuids)
    ue5::write_bits(buf, cap, off, 0, 1);                                   // bPartial=0
    ue5::write_bunch_data_bits(buf, cap, off, gb.bit_count);  // SerializeInt(bits, MaxPacket*8): 14 bits under 32, else 13

    // Payload, LSB-first: full bytes, then the fractional bits.
    const uint32_t full_bytes = gb.bit_count / 8;
    const uint32_t tail_bits  = gb.bit_count - full_bytes * 8;
    for (uint32_t i = 0; i < full_bytes; ++i) {
        ue5::write_bits(buf, cap, off, gb.payload[i], 8);
    }
    if (tail_bits > 0) {
        const uint32_t tail = gb.payload[full_bytes] & ((1u << tail_bits) - 1u);
        ue5::write_bits(buf, cap, off, tail, static_cast<int>(tail_bits));
    }

    // write_packet_close's own add_termination call is the one place that knows whether the sentinel and
    // termination bits fit; a bunch that leaves no room for them comes back with length 0, refused before
    // it spends a sequence number.
    FramedPacket packet;
    packet.length = write_packet_close(buf, cap, off);
    if (packet.length == 0) return FramedPacket{};
    packet.sequence = cs.out_seq;
    cs.out_seq = (cs.out_seq + 1) & ClientState::SEQ_MASK;
    return packet;
}

OutgoingPacketBuilder::OutgoingPacketBuilder(ClientState& cs, Sender send)
    : cs_(cs), send_(std::move(send)) {}

OutgoingPacketBuilder::~OutgoingPacketBuilder() {
    // A forgotten explicit flush() still sends rather than silently drops
    // whatever was open -- the same "nothing left holding a packet across a
    // scope" guarantee ClientState::active_batch's own comment describes,
    // now enforced even if a caller's own flush() call is missed on some
    // early-return path.
    flush();
}

void OutgoingPacketBuilder::ensure_clean(size_t bytes) {
    const size_t target = std::min(bytes, sizeof(buf_));
    if (target > clean_prefix_) {
        std::memset(buf_ + clean_prefix_, 0, target - clean_prefix_);
        clean_prefix_ = target;
    }
}

void OutgoingPacketBuilder::open_packet() {
    // write_bits ORs into the buffer; clear only what the previous packet touched,
    // and incrementally zero any newly reached tail on demand via ensure_clean().
    if (dirty_bytes_ > 0) {
        std::memset(buf_, 0, dirty_bytes_);
        dirty_bytes_ = 0;
    }
    ensure_clean((kPacketPrefixBits + 7) / 8);
    size_t off;
    write_packet_open(buf_, sizeof(buf_), off, cs_);
    bit_off_   = off;
    sequence_  = cs_.out_seq;
    bunch_count_ = 0;
}

uint16_t OutgoingPacketBuilder::append(const uint8_t* bunch_data, size_t bunch_bits, bool track_chseq) {
    if (bunch_count_ > 0 && cs_.out_seq != sequence_) {
        // Some other path framed a packet on this connection while bunches
        // were waiting in this one -- the invariant ClientState::active_batch
        // exists to hold (only the scope that opened a batch may touch
        // cs.out_seq until it flushes). Logged, not fixed here: by the time
        // this is seen, that other packet has already gone out carrying a
        // sequence this batch also reserved.
        spdlog::error("[OutgoingPacketBuilder] cs.out_seq moved from {} to {} while {} bunch(es) "
                     "waited in an open batch -- some other path framed a packet outside it",
                     sequence_, cs_.out_seq, bunch_count_);
    }

    if (bunch_count_ > 0 && (bit_off_ - kPacketPrefixBits) + bunch_bits > kMaxAppendBits) {
        flush();
    }
    if (bunch_count_ == 0) {
        open_packet();
    }

    // The bunch's bits at the packet's bit offset (ue5::copy_bits: what a write_bits(.., 1) per bit wrote; fuzzed
    // against frame_bunch's bitwise loop in test_bit_copy.cpp). +8 keeps copy_bits's 8-byte RMW initialized.
    const size_t needed = (bunch_bits >= sizeof(buf_) * 8 || bit_off_ >= sizeof(buf_) * 8)
        ? sizeof(buf_)
        : ((bit_off_ + bunch_bits + 7) / 8 + 8);
    ensure_clean(needed);
    ue5::copy_bits(buf_, sizeof(buf_), bit_off_, bunch_data, 0, bunch_bits);
    ++bunch_count_;

    if (track_chseq) {
        const size_t bunch_bytes = (bunch_bits + 7) / 8;
        const auto parsed = parse_outgoing_bunches(bunch_data, bunch_bytes, bunch_bits, 0);
        // AOC_RELIABLE_TRACE, the same line send_bunch_packet_locked's own
        // immediate path writes per reliable bunch, filed under the packet
        // this bunch really rides -- without it every batched bunch was
        // missing from the trace.
        if (aoc::net::reliable_trace::enabled())
            for (const auto& b : parsed)
                if (b.reliable)
                    spdlog::info("[ReliableTrace] send seq={} ch={} chSeq={} bits={} open={} close={} "
                                 "partial={} t={}ms batched",
                                 sequence_, b.channel, b.ch_seq, b.bunch_data_bits, b.open, b.close,
                                 b.partial, aoc::net::reliable_trace::now_ms());
        apply_outgoing_chseq(cs_.last_outgoing_reliable_chseq, parsed);
    }
    return sequence_;
}

void OutgoingPacketBuilder::flush() {
    if (bunch_count_ == 0) return;
    const size_t close_bytes = (bit_off_ >= sizeof(buf_) * 8)
        ? sizeof(buf_)
        : ((bit_off_ + 2 + 7) / 8);
    ensure_clean(close_bytes);
    const size_t pkt_len = write_packet_close(buf_, sizeof(buf_), bit_off_);
    dirty_bytes_ = (pkt_len == 0)
        ? sizeof(buf_)
        : std::min(sizeof(buf_), std::max(pkt_len, close_bytes));
    const int sent = send_(buf_, pkt_len);
    if (sent <= 0) {
        spdlog::warn("[OutgoingPacketBuilder] flush: send failed ({} bunch(es), seq={})",
                     bunch_count_, sequence_);
    }
    cs_.out_seq = (cs_.out_seq + 1) & ClientState::SEQ_MASK;
    bunch_count_ = 0;
    bit_off_ = 0;
}

TickBatchScope::TickBatchScope(ClientTable& clients, bool native_mode, Sender send)
    : send_(std::move(send)) {
    // Native mode and world_bootstrap_complete only -- the eligibility
    // predicate this scope exists to hold, so game_server.h does not: login
    // and the replay path never set either, and stay untouched.
    if (!native_mode) return;
    size_t eligible = 0;
    for (const auto& entry : clients) {
        const ClientState& cs = entry.second;
        if (cs.phase >= ClientState::CONNECTED && cs.world_bootstrap_complete) ++eligible;
    }
    if (eligible == 0) return;
    batches_ = TickBatchSlab::thread_local_instance().acquire(eligible);
    capacity_ = eligible;
    try {
        for (auto& entry : clients) {
            ClientState& cs = entry.second;
            if (cs.phase < ClientState::CONNECTED || !cs.world_bootstrap_complete) continue;
            if (count_ == capacity_) break;
            auto cb = [sender = &send_, &cs](const uint8_t* data, size_t len) {
                return (*sender)(cs, data, len);
            };
            static_assert(sizeof(cb) <= 2 * sizeof(void*) &&
                          alignof(decltype(cb)) <= alignof(void*) &&
                          std::is_trivially_copyable_v<decltype(cb)>);
            OutgoingPacketBuilder* slot = std::construct_at(batches_ + count_, cs, cb);
            cs.active_batch = slot;
            ++count_;
        }
    } catch (...) {
        for (size_t i = count_; i > 0; --i) {
            batches_[i - 1].connection().active_batch = nullptr;
            std::destroy_at(batches_ + i - 1);
        }
        TickBatchSlab::thread_local_instance().release(batches_, capacity_);
        batches_ = nullptr;
        count_ = 0;
        capacity_ = 0;
        throw;
    }
}

TickBatchScope::~TickBatchScope() {
    for (size_t i = 0; i < count_; ++i) {
        batches_[i].flush();
        batches_[i].connection().active_batch = nullptr;
    }
    for (size_t i = count_; i > 0; --i) {
        std::destroy_at(batches_ + i - 1);
    }
    if (batches_) {
        TickBatchSlab::thread_local_instance().release(batches_, capacity_);
    }
}

ConnectionBatchScope::ConnectionBatchScope(ClientState& cs, Sender send)
    : builder_(cs, std::move(send)) {
    cs.active_batch = &builder_;
}

ConnectionBatchScope::~ConnectionBatchScope() {
    builder_.flush();
    builder_.connection().active_batch = nullptr;
}

}  // namespace aoc::net
