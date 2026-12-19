#pragma once
// ============================================================================
//  outgoing_packet.h — one bunch, framed into a server->client packet.
//
//  Pulled out of send_bunch_packet_locked (net/game_server/game_server_send.inl)
//  as a pure move: the prefix, PacketInfo, bunch bits, AoC sentinel bit,
//  termination, and the out_seq assignment that used to sit inline there,
//  now in one place so a later packing of several bunches into one packet
//  (the outgoing-burst work this exists for) has one framer to extend
//  instead of the three call sites that used to build a packet by hand.
//
//  Step 3 of that work: this is a move, not a behaviour change. Every packet
//  `frame_bunch` produces is byte-identical to what send_bunch_packet_locked
//  built inline before it.
//
//  Forward-declares ClientState (net/connection/client_state.h) rather than
//  including it: only a reference is needed here, and client_state.h pulls
//  in most of the server's domain types the way outgoing_chseq_scan.h's own
//  comment already explains for its own independence.
//
//  The result struct is named `FramedPacket`, not `OutgoingPacket`: that name
//  is already `aoc::net::OutgoingPacket` in net/connection/client_session.h,
//  an unrelated queued-packet record from the Session-E layer (ClientSession/
//  SessionRegistry). Different subsystem, same namespace -- picked a name
//  that does not collide rather than touch it.
//
//  Step 4 adds `OutgoingPacketBuilder`, which packs several bunches into one
//  packet the way retail does (see kMaxAppendBits below) instead of one
//  packet per bunch. `frame_bunch` above stays the single-bunch shape:
//  everything outside the two batch scopes (TickBatchScope,
//  ConnectionBatchScope, below; step 5) still frames immediately through it,
//  byte-identical to before either step existed.
//
//  Step 5 adds the two scopes themselves: GameServer only forwards (this
//  repo's own rule) -- no loop over connections, no eligibility check, no
//  cs.active_batch bookkeeping belongs in game_server.h, so both live here,
//  as RAII. GameServer's combat_loop and resend_lost_bunches each become one
//  line: construct the scope, let it go out of scope.
// ============================================================================

#include "protocol/wire/ue5_primitives.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

struct ClientState;
class ClientTable;

namespace aoc { struct GeneratedBunch; }

namespace aoc::net {

// What framing one bunch into a packet produces: how many bytes of the
// caller's buffer it filled, and the out_seq that packet was assigned.
struct FramedPacket {
    size_t   length   = 0;  // bytes written into `buf`, ready for send_to_client_impl
    uint16_t sequence = 0;  // the out_seq this packet carries
};

// Frames `bunch_data`/`bunch_bits` into `buf` (capacity `cap`) exactly as
// send_bunch_packet_locked has always built a single-bunch packet:
//   - the sc_packet_prefix (net/connection/sc_packet_prefix.h);
//   - PacketInfo -- hasPacketInfo=1, jitter=1023 (max), no ServerFrameTime;
//   - the bunch's own bits;
//   - the AoC PacketHandler's extra sentinel bit (send_bunch_packet_locked's
//     own long-standing comment on it: without this bit, AoC's
//     PacketHandler reports "0's in last byte" and silently drops the
//     packet);
//   - ue5::add_termination.
//
// Also does the sequence assignment send_bunch_packet_locked always did in
// the same breath: the prefix is written while `cs.out_seq` still holds the
// sequence THIS packet carries, and only once that is done does `cs.out_seq`
// advance by one (ClientState::SEQ_MASK-wrapped). The returned `sequence` is
// that pre-advance value, so a caller reading `cs.out_seq` back out after
// this call sees the NEXT packet's number, never this one's -- unchanged
// from before this moved out of game_server_send.inl.
FramedPacket frame_bunch(uint8_t* buf, size_t cap, ClientState& cs,
                          const uint8_t* bunch_data, size_t bunch_bits);

// Frames one generated bunch (net/bunch_generator.h; GameServer::send_generated_bunch, replay mode) into
// `buf`: the packet open frame_bunch writes, the bunch
// header of an unreliable, non-control, non-partial bunch with no exports or must-map (bControl,
// bIsReplicationPaused, bReliable, ChIndex, bHasExports, bHasMustMap, bPartial, BunchDataBits), the payload's
// bit_count bits LSB-first, then frame_bunch's packet close and sequence advance. BunchDataBits is
// SerializeInt(bits, MaxPacket * 8), 14 bits under 32 data bits (docs/bunch-header-data-bits.md). A bunch
// whose packet does not fit `cap` comes back with length 0 and cs.out_seq untouched. The caller has checked
// the flags and that the payload holds bit_count bits.
FramedPacket frame_generated_bunch(uint8_t* buf, size_t cap, ClientState& cs, const aoc::GeneratedBunch& gb);

// Bits reserved before any bunch data in every packet this component builds:
// the 150-bit sc_packet_prefix (magic/session/client/handshake 38 +
// PacketNotify packed header 32 + one history word 32 + the AoC custom
// field 48; sc_packet_prefix.h:35-56) + the 12-bit PacketInfo (hasPacketInfo
// 1 + jitter 10 + hasServerFrameTime 1).
inline constexpr size_t kPacketPrefixBits = 150 + 12;

// The most bunch bits that can share ONE packet and stay within the
// client's own MaxPacket -- ue5::kMaxPacketBytes, 1028 B = 8224 bits
// (docs/bunch-header-data-bits.md: "The client's UNetConnection::MaxPacket
// is 1028"; protocol/wire/ue5_primitives.h, kBunchDataBitsMax). Out of that
// 8224: kPacketPrefixBits (150 prefix + 12 PacketInfo) above, the AoC
// sentinel bit frame_bunch always writes, and the UE5 termination bit
// ue5::add_termination always writes on top of it -- 8224 - 162 - 1 - 1 =
// 8060. Retail itself fills packets up to that same 8224-bit wire cap: the
// three largest bunch_bits entries the whole 500-packet bootstrap capture
// holds are exactly this shape (src/data/bootstrap_data.h:18157, 18173,
// 18193 -- pkt_0160/0176/0196).
inline constexpr size_t kMaxAppendBits =
    ue5::kBunchDataBitsMax - kPacketPrefixBits - 1 - 1;

// Whether a datagram of `bytes` reaches the client at all. Its receive
// refuses anything past its MaxPacket (ue5::kMaxPacketBytes, 1028) before
// UNetConnection ever sees it -- AOC.log "Malformed_Packet: Received Packet
// with bytes > max MTU", RecvFrom SE_EMSGSIZE -- so such a packet is never
// acknowledged either. Retail never sends one: 1028 bytes is the largest
// game-server datagram in 593 protocol observations. A bunch longer than
// kMaxAppendBits is one even alone in its packet. GameServer's
// send_to_client_impl holds every datagram to this (2026-10-01: two
// Aven's End trainers' opens were such datagrams, resent 38,688 times).
inline constexpr bool fits_client_datagram(size_t bytes) { return bytes <= ue5::kMaxPacketBytes; }

// The bunches a server-to-client datagram carries, as one log line --
// "ch 8440 chSeq 954 bits 7976 open partial" for each, "; " between, an
// unreliable one without a chSeq -- read back with scan_outgoing_packet
// (outgoing_chseq_scan.h); "no bunch read" when none can be. For the line a
// datagram that fails fits_client_datagram is reported with.
std::string describe_outgoing_bunches(const uint8_t* packet, size_t len);

// Packs several bunches into as few packets as kMaxAppendBits allows,
// instead of one packet per bunch (frame_bunch, above) -- the shape retail
// itself sends (see kMaxAppendBits). One per connection, opened and flushed
// inside a single client_mu_ scope; never held across scopes, since a
// packet held open would queue every OTHER sender on this connection behind
// it without their knowing (see ClientState::active_batch's own comment).
class OutgoingPacketBuilder {
public:
    // Does the actual socket write when a packet is ready: send(bytes, len)
    // -> bytes sent, <=0 on failure, the same contract send_to_client_impl
    // already has. A callable rather than a GameServer reference, so this
    // stays a pure aoc::net component; the caller already has
    // send_to_client_impl and `addr` in scope.
    using Sender = std::function<int(const uint8_t*, size_t)>;

    OutgoingPacketBuilder(ClientState& cs, Sender send);
    ~OutgoingPacketBuilder();

    OutgoingPacketBuilder(const OutgoingPacketBuilder&) = delete;
    OutgoingPacketBuilder& operator=(const OutgoingPacketBuilder&) = delete;
    OutgoingPacketBuilder(OutgoingPacketBuilder&&) = delete;
    OutgoingPacketBuilder& operator=(OutgoingPacketBuilder&&) = delete;

    // Appends one bunch to the currently open packet if it fits
    // (kMaxAppendBits); otherwise flushes what is open and starts a new one.
    // A bunch bigger than kMaxAppendBits by itself still goes alone, the
    // same as it would through frame_bunch: nothing here splits it -- a
    // reliable bunch's chSeq is already its own, so only its builder can
    // (NpcEmitter::open_fragments, open_pieces). Such a packet fails
    // fits_client_datagram (above), and GameServer's send_to_client_impl
    // reports it and does not send it.
    //
    // `track_chseq` mirrors send_bunch_packet_locked's own `read_back`:
    // false for a resend, which must not move
    // cs.last_outgoing_reliable_chseq (see that function's own long-standing
    // comment on why). When true, this bunch's own chSeq is folded into the
    // tracker right here, at append -- not at flush -- which is why the
    // scan moved from whole-packet (scan_outgoing_packet) to per-bunch
    // (parse_outgoing_bunches on just this bunch's own bytes,
    // outgoing_chseq_scan.h): test_outgoing_chseq_scan.cpp already proves
    // the two parses agree.
    //
    // Returns the sequence this bunch's packet will carry: reserved now
    // (cs.out_seq, read but not yet advanced) and assigned for real only at
    // flush, so a caller's remember_reliable files the bunch under the
    // packet it will really ride.
    uint16_t append(const uint8_t* bunch_data, size_t bunch_bits, bool track_chseq = true);

    // Sends whatever is open, if anything; safe to call on an empty
    // builder. Advances cs.out_seq by one for the packet just sent, the
    // same SEQ_MASK-wrapped step frame_bunch takes for its own one packet.
    void flush();

    // The connection this builder was opened for -- TickBatchScope's own
    // destructor needs it to clear cs.active_batch without keeping a second,
    // parallel list of connections in step with `batches_`.
    ClientState& connection() const { return cs_; }

private:
    void ensure_clean(size_t bytes);
    void open_packet();

    ClientState& cs_;
    Sender send_;
    uint8_t buf_[4096];           // same margin send_bunch_packet_locked always used; not zeroed here: ensure_clean
                                  // zeroes each newly reached prefix once, and open_packet clears only dirty_bytes_
    size_t  bit_off_ = 0;         // 0 == nothing open
    size_t  clean_prefix_ = 0;    // bytes [0, clean_prefix_) have been zero-initialized at least once
    size_t  dirty_bytes_ = 0;     // bytes [0, dirty_bytes_) were touched by the previous packet
    uint16_t sequence_ = 0;       // the open packet's reserved sequence
    int bunch_count_ = 0;
};

// Opens one OutgoingPacketBuilder per eligible connection in `clients` --
// native mode, CONNECTED, past world_bootstrap_complete (GameServer's own
// combat_loop, native-only and post-bootstrap so login and the replay path
// are untouched) -- and wires cs.active_batch to it, so every send that
// scope makes for that connection, however deep the call chain (every
// tick_* function, not just one of them), packs through it. The destructor
// flushes every one and clears every cs.active_batch, before the client_mu_
// scope that constructed this releases -- nothing may observe a batch, or
// cs.active_batch pointing at one, once this goes out of scope.
//
// `native_mode` false makes construction a no-op: no connection is
// eligible, so there is nothing to flush or clear either.
class TickBatchScope {
public:
    // Sends bytes to a given connection: the caller (GameServer) already
    // has send_to_client_impl and knows to read `cs.addr`: e.g.
    // `[this](const ClientState& cs, const uint8_t* d, size_t n) { return
    // send_to_client_impl(d, n, cs.addr); }`.
    using Sender = std::function<int(const ClientState&, const uint8_t*, size_t)>;

    TickBatchScope(ClientTable& clients, bool native_mode, Sender send);
    ~TickBatchScope();

    TickBatchScope(const TickBatchScope&) = delete;
    TickBatchScope& operator=(const TickBatchScope&) = delete;
    TickBatchScope(TickBatchScope&&) = delete;
    TickBatchScope& operator=(TickBatchScope&&) = delete;

private:
    // Declared before `batches_` so it outlives every builder's flush.
    Sender send_;
    // Single contiguous allocation sized once to the eligible count: element
    // addresses stay fixed for cs.active_batch, and one allocation replaces
    // N deque-chunk + N std::function heap allocations per 60 Hz tick.
    OutgoingPacketBuilder* batches_ = nullptr;
    size_t count_ = 0;
    size_t capacity_ = 0;
};

// The same idea as TickBatchScope, for one connection: opens a batch for
// `cs` unconditionally (the caller already decided there is something to
// send -- resend_lost_bunches only constructs one after confirming a loss
// report is not empty), wires cs.active_batch, flushes and clears it on
// destruction. GameServer::resend_lost_bunches's own "a loss report's
// resends share packets".
class ConnectionBatchScope {
public:
    using Sender = OutgoingPacketBuilder::Sender;  // (bytes, len) -> sent; one connection, no cs param needed

    ConnectionBatchScope(ClientState& cs, Sender send);
    ~ConnectionBatchScope();

    ConnectionBatchScope(const ConnectionBatchScope&) = delete;
    ConnectionBatchScope& operator=(const ConnectionBatchScope&) = delete;
    ConnectionBatchScope(ConnectionBatchScope&&) = delete;
    ConnectionBatchScope& operator=(ConnectionBatchScope&&) = delete;

private:
    OutgoingPacketBuilder builder_;
};

}  // namespace aoc::net
