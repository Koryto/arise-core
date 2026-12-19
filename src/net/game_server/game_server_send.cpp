// Out-of-line GameServer members split from game_server_send.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "protocol/wire/bit_copy.h"
#include "net/connection/reliable_trace.h"

// Included inside GameServer (net/game_server.h). How a bunch becomes a
// packet on the wire, and what has to be tracked while it goes.
//
// Everything that sends to a client passes through here: the sequence
// numbers in both directions, the per-channel reliable chSeq, the framing of
// a bunch too large for one packet, and the acknowledgement history the
// client reads to decide what it missed.
//
// Two things in it are not obvious and cost sessions to learn.
//
// `send_partial_open_chain` exists because an actor open larger than a
// packet is not split by the engine for us: it goes out as
// bPartialInitial ... bPartialFinal fragments on one channel, both in the
// same UDP packet, exactly as retail frames a PlayerController's open.
//
// `scan_outgoing_packet_chseq` reads back what was just sent. The chSeq of a
// spliced captured bunch is not a number this server chose, so the only way
// to know what the client now expects next is to parse our own outgoing
// packet and record what went by. Getting that wrong leaves the tracker
// behind and every later bunch on that channel is silently dropped.
//
// A file split, not a class split -- see game_server_combat.inl.

bool GameServer::send_bunch_packet(const std::string& client_key,
                         const sockaddr_in& addr,
                         const uint8_t* bunch_data,
                         size_t bunch_bits)  {
    // Build a full UDP packet wrapping the given bunch bits, using the
    // client's current seq/ack state.  Mirrors the keepalive emission
    // path but with a real bunch payload between the PacketInfo and
    // the termination sentinel.
    std::lock_guard<std::mutex> lk(client_mu_);
    auto it = clients_.find(client_key);
    if (!it) return false;
    if (it->phase < ClientState::CONNECTED) return false;
    ClientState& cs = *it;
    const auto packet_seq = send_bunch_packet_locked(cs, client_key, addr, bunch_data, bunch_bits);
    if (!packet_seq) return false;
    // ── 2026-09-25 — every native emitter's reliable open, recorded once ──
    // Every native emitter (NpcEmitter::spawn_class/spawn_monster, PcEmitter,
    // PawnEmitter, PlayerPawnEmitter, PlayerStateEmitter, AppearanceEmitter,
    // PlayerPawnSplicer) reaches the wire only through this one
    // IGameServerHost method, and each call hands it exactly one bunch's
    // bits (header + payload) built by a BunchWriter -- the same shape
    // send_channel_close/send_ch0_reliable_payload pass to
    // remember_reliable elsewhere in this file (docs/wire-format.md §18,
    // "Still unrecorded"). Recording HERE, once, covers every one of them
    // without a change at any call site. This does not double-record:
    // GameServer's own internal sends that already call remember_reliable
    // (send_reliable_blocks, send_partial_open_chain, send_channel_close,
    // ...) go through `send_bunch_packet_locked` directly, never through
    // this wrapper. `parse_outgoing_bunches` (outgoing_chseq_scan.h) reads
    // the same header shape every writer in this codebase and the
    // client's own reader (client_routine) agree on; the bunch starts at
    // bit 0 here, there is no outer packet framing to skip. `size()==1`
    // guards against a caller that ever passed something other than one
    // whole bunch -- none does today, but a parse that found anything
    // else has already lost alignment and must not be trusted to record.
    const size_t bunch_bytes = (bunch_bits + 7) / 8;
    const auto parsed = aoc::net::parse_outgoing_bunches(bunch_data, bunch_bytes, bunch_bits, 0);
    if (parsed.size() == 1 && parsed[0].reliable) {
        remember_reliable(cs, client_key, *packet_seq, parsed[0].channel, bunch_data, bunch_bits);
    }
    return true;
}


// Shared framing for normal emitters and character updates. Caller holds
// client_mu_; this avoids re-entering the connection lock from its heartbeat.
//
// `read_back` false skips what is learnt from a packet after it goes --
// the chSeq scanner and the pkt#78 fingerprint -- and is for a resend
// only (GameServer::resend_lost_bunches). A resent bunch carries a
// sequence the tracker has already passed, so it can teach the tracker
// nothing, and since 2026-09-22 what is resent includes the partial open
// chain and the channel-0 payloads, which the scanner was never given:
// it loses its place on their partial and name headers (the reason
// send_partial_open_chain sets the tracker by hand). On a resent chain it
// reads BunchDataBits out of bPartialInitial, CustomExportsFinal,
// PartialFinal, bIsHardcoded, the SIP(102) byte and the low bit of the
// real count -- 7369 for the default split of 3545, more than the packet
// holds, so it gives up; an even split (the probe overrides,
// pc_emitter.cpp, player_pawn_emitter.cpp) reads 3273 and walks on into
// the payload, where its first-touch rule could seed any untouched
// channel's tracker -- a population index's among them -- with whatever
// it found there. The bits and the framing are the same either way.
// Framing itself lives in net/connection/outgoing_packet.h now
// (`aoc::net::frame_bunch`), where it is testable without a
// ClientState/GameServer at all (test_outgoing_packet.cpp) -- the same
// move outgoing_chseq_scan.h already made for reading a packet back.
// What stays here is what needs the connection and the socket: sending
// the framed bytes, and -- unless this is a resend (`read_back=false`,
// see this function's own doc comment above) -- what is learnt from the
// packet afterwards.
std::optional<uint16_t> GameServer::send_bunch_packet_locked(ClientState& cs, const std::string& client_key,
                             const sockaddr_in& addr, const uint8_t* bunch_data,
                             size_t bunch_bits, bool read_back) {
    // ── Step 4/5 of the outgoing-burst plan — batched, when one is open ──
    // cs.active_batch is only ever set by combat_loop or
    // resend_lost_bunches, for their own locked scope (ClientState's own
    // comment on the field). Appending defers the actual send to that
    // scope's flush(); `read_back` becomes `track_chseq`, the same gate,
    // moved to per-bunch (OutgoingPacketBuilder::append's own comment).
    // Outside those two scopes cs.active_batch is always null and this
    // sends exactly as before either step existed.
    if (cs.active_batch) {
        const uint16_t seq = cs.active_batch->append(bunch_data, bunch_bits, /*track_chseq=*/read_back);
        spdlog::trace("[GameServer] send_bunch_packet: batched seq={} ({} bunch bits)", seq, bunch_bits);
        return seq;
    }
    uint8_t buf[4096] = {};
    const aoc::net::FramedPacket packet =
        aoc::net::frame_bunch(buf, sizeof(buf), cs, bunch_data, bunch_bits);

    int sent = send_to_client_impl(buf, packet.length, addr);
    if (sent > 0) {
        spdlog::trace("[GameServer] send_bunch_packet: seq={} {}B "
                     "({} bunch bits)", packet.sequence, packet.length, bunch_bits);
        if (!read_back) return packet.sequence;
        // ── chSeq-seed (2026-06-09, batch wgk1sjya4 RANK 1) ──────────────
        // Advance the per-channel reliable chSeq tracker for bunches shipped
        // via THIS path (the native PC chain: emit_open=954, emit_pawn_link=
        // 955, emit_player_state_link=956).  This path previously bypassed
        // scan_outgoing_packet_chseq, so cs.last_outgoing_reliable_chseq[3]
        // stayed 0 and the later native sends read tracker+1 = chSeq 1 —
        // which the client's InReliable[3] (~957 after the PC chain) discards
        // as a STALE DUPLICATE, silently dropping BOTH the ClientRestart (no
        // possession) AND the CALV (WP streaming never finalizes).  Re-using
        // the proven full-packet scanner on the packet we just built advances
        // the tracker to 956, so send_client_restart_native picks chSeq=957
        // (accepted) and the SULV/CALV drain follows contiguously.  One bug,
        // both symptoms.
        scan_outgoing_packet_chseq(cs, buf, packet.length, packet.sequence);
        // Phase B.0p4 (2026-04-28 PM) — flag pkt#78 emission so the
        // SNLW reactive handler knows NetGUID 88 is now registered on
        // the client and a native ClientRestart can be safely fired.
        // pkt#78's bunch stream is 4725 bits in v3 (bunch[0]+bunch[2]).
        // PawnEmitter is the only caller that ships exactly that many
        // bits, so use it as a fingerprint.  If pkt#78 size changes
        // again, update this constant.
        constexpr size_t kPkt78BunchBits_v3 = 4725;
        if (bunch_bits == kPkt78BunchBits_v3) {
            cs.pkt78_emitted = true;
            spdlog::info("[GameServer] (pkt#78 emission flagged on '{}' — "
                         "reactive ClientRestart now eligible)", client_key);
        }
        return packet.sequence;
    }
    spdlog::warn("[GameServer] send_bunch_packet: send failed");
    return std::nullopt;
}


// ── 2026-06-11 — PARTIAL-BUNCH FRAGMENTATION for large ActorOpen ───────
//
// The retail server splits the ch=3 PlayerController ActorOpen (4859
// BunchData bits) into a reliable partial chain:
//   b0: bControl=1 bOpen=1 bReliable=1 bPartial=1 bPartialInitial=1
//       bHasPackageMapExports=1 ChName=EName[102] chSeq=954  bdb=3545
//   b1: bControl=0 bOpen=0 bReliable=1 bPartial=1 bPartialFinal=1
//       (continuation: NO exports, but DOES carry ChName=EName[102] —
//        the client reads ChName whenever bReliable||bOpen) chSeq=955 bdb=1314
// (docs/re-plan/poss/fleet/pc-channel-identify.md §2.)  Our emitter shipped
// this as ONE non-partial bunch (bPartial=0, bdb=4859).  The client's
// UChannel::ReceivedNextBunch validates the reassembled partial total and a
// single oversized OPEN bunch trips `Bunch.IsError() after ReceivedNextBunch`
// → "Received corrupted packet data".  This method reproduces the capture's
// two-fragment framing exactly.  Both fragments ride ONE UDP packet (the
// capture's pkt#22 carried all 4 ch=3 bunches in a single packet).
bool GameServer::send_partial_open_chain(const std::string& client_key,
                             const sockaddr_in& addr,
                             const uint8_t* payload_bits,
                             size_t payload_bit_count,
                             uint32_t channel,
                             uint32_t ch_sequence,
                             uint32_t ename_idx,
                             bool has_exports,
                             size_t split_bit)  {
    std::lock_guard<std::mutex> lk(client_mu_);
    auto it = clients_.find(client_key);
    if (!it) return false;
    if (it->phase < ClientState::CONNECTED) return false;
    ClientState& cs = *it;

    if (payload_bit_count == 0 || split_bit == 0 || split_bit >= payload_bit_count) {
        spdlog::warn("[GameServer] send_partial_open_chain: bad split "
                     "(payload={} split={})", payload_bit_count, split_bit);
        return false;
    }

    const size_t b0_bits = split_bit;
    const size_t b1_bits = payload_bit_count - split_bit;

    // Build the two fragment bunches into a temp bit buffer, back-to-back.
    // Each bunch = [header][BunchData bits].  Header layout mirrors
    // actor_builder.cpp::write_bunch_header (LSB-first, see
    // docs/wire-format.md §3 and client_routine).
    uint8_t chain[2048] = {};
    size_t  cb = 0;

    // ── Fragment 0 — bOpen + bPartialInitial (carries exports + ChName) ──
    ue5::write_bits(chain, sizeof(chain), cb, 1, 1);  // bControl=1
    ue5::write_bits(chain, sizeof(chain), cb, 1, 1);  // bOpen=1
    ue5::write_bits(chain, sizeof(chain), cb, 0, 1);  // bClose=0
    ue5::write_bits(chain, sizeof(chain), cb, 0, 1);  // bIsReplicationPaused=0
    ue5::write_bits(chain, sizeof(chain), cb, 1, 1);  // bReliable=1
    ue5::write_sip (chain, sizeof(chain), cb, channel);          // ChIndex
    ue5::write_bits(chain, sizeof(chain), cb, has_exports ? 1 : 0, 1); // bHasPME
    ue5::write_bits(chain, sizeof(chain), cb, 0, 1);  // bHasMustBeMappedGUIDs=0
    ue5::write_bits(chain, sizeof(chain), cb, 1, 1);  // bPartial=1
    ue5::write_serialize_int(chain, sizeof(chain), cb, ch_sequence, 1024); // ChSeq (10-bit)
    ue5::write_bits(chain, sizeof(chain), cb, 1, 1);  // bPartialInitial=1
    ue5::write_bits(chain, sizeof(chain), cb, 0, 1);  // bPartialCustomExportsFinal=0
    ue5::write_bits(chain, sizeof(chain), cb, 0, 1);  // bPartialFinal=0
    ue5::write_bits(chain, sizeof(chain), cb, 1, 1);  // ChName.bIsHardcoded=1
    ue5::write_sip (chain, sizeof(chain), cb, ename_idx);        // ChName EName
    ue5::write_serialize_int(chain, sizeof(chain), cb,
                             static_cast<uint32_t>(b0_bits), ::ue5::kBunchDataBitsMax); // BDB
    ue5::copy_bits(chain, sizeof(chain), cb, payload_bits, 0, b0_bits);

    // ── Fragment 1 — continuation + bPartialFinal (no exports) ──
    ue5::write_bits(chain, sizeof(chain), cb, 0, 1);  // bControl=0
    ue5::write_bits(chain, sizeof(chain), cb, 0, 1);  // bIsReplicationPaused=0
    ue5::write_bits(chain, sizeof(chain), cb, 1, 1);  // bReliable=1
    ue5::write_sip (chain, sizeof(chain), cb, channel);          // ChIndex
    ue5::write_bits(chain, sizeof(chain), cb, 0, 1);  // bHasPME=0 (continuation)
    ue5::write_bits(chain, sizeof(chain), cb, 0, 1);  // bHasMustBeMappedGUIDs=0
    ue5::write_bits(chain, sizeof(chain), cb, 1, 1);  // bPartial=1
    ue5::write_serialize_int(chain, sizeof(chain), cb, ch_sequence + 1, 1024); // ChSeq
    ue5::write_bits(chain, sizeof(chain), cb, 0, 1);  // bPartialInitial=0
    ue5::write_bits(chain, sizeof(chain), cb, 0, 1);  // bPartialCustomExportsFinal=0
    ue5::write_bits(chain, sizeof(chain), cb, 1, 1);  // bPartialFinal=1
    // ── 2026-06-11 BIT-EXACT FIX — the continuation fragment DOES carry a
    //    ChName on the wire.  The client's bunch-header reader
    //    (client_routine, UNetConnection::ReceivedPacket) gates the ChName
    //    read on `bReliable || bOpen` — it does NOT skip ChName on partial
    //    continuations (docs/re-plan/poss/fleet/mine-bunch-header.md §2
    //    row 14; phase1_parser.parse_bunch_header line 298).  Decoding the
    //    capture's pkt#22 b1 (chSeq 955) confirms a ChName=EName[102] field
    //    sits between bPartialFinal and the 13-bit BDB, and the BDB only
    //    reads as the correct 1314 WHEN that ChName is present (3545+1314=
    //    4859 = the reassembled PC ActorOpen).  Omitting it made the client
    //    consume our BDB+payload bits as a phantom hardcoded/FString name —
    //    desyncing every subsequent bit, so the client read b1.bPartial=0,
    //    OpenPacketId stayed -1, and the channel never opened ("Reliable
    //    bunch before channel was fully open … bPartial: 0").  Writing the
    //    ChName here makes our b1 header byte-identical to the capture.
    ue5::write_bits(chain, sizeof(chain), cb, 1, 1);  // ChName.bIsHardcoded=1
    ue5::write_sip (chain, sizeof(chain), cb, ename_idx); // ChName EName (=102)
    ue5::write_serialize_int(chain, sizeof(chain), cb,
                             static_cast<uint32_t>(b1_bits), ::ue5::kBunchDataBitsMax); // BDB
    ue5::copy_bits(chain, sizeof(chain), cb, payload_bits, split_bit, b1_bits);

    const size_t chain_bits = cb;

    // ── Wrap both fragments in ONE UDP packet (same shape as
    //    send_bunch_packet: prefix + PacketInfo + bunch bits + sentinel) ──
    uint8_t buf[4096] = {};
    size_t  off = 0;
    write_sc_packet_prefix(buf, sizeof(buf), off, cs, /*handshake=*/false);
    ue5::write_bits(buf, sizeof(buf), off, 1,    1);   // bHasPacketInfo
    ue5::write_bits(buf, sizeof(buf), off, 1023, 10);  // jitter=max
    ue5::write_bits(buf, sizeof(buf), off, 0,    1);   // bHasServerFrameTime
    ue5::copy_bits(buf, sizeof(buf), off, chain, 0, chain_bits);
    // EXTRA SENTINEL BIT (AoC PacketHandler requirement — see send_bunch_packet).
    ue5::write_bits(buf, sizeof(buf), off, 1, 1);
    size_t pkt_len = ue5::add_termination(buf, sizeof(buf), off);

    uint16_t sent_seq = cs.out_seq;
    cs.out_seq = (cs.out_seq + 1) & ClientState::SEQ_MASK;

    int sent = send_to_client_impl(buf, pkt_len, addr);
    if (sent > 0) {
        spdlog::info("[GameServer] send_partial_open_chain: seq={} {}B "
                     "ch={} chSeq {}+{} bdb {}+{} (payload={} split={})",
                     sent_seq, pkt_len, channel, ch_sequence, ch_sequence + 1,
                     b0_bits, b1_bits, payload_bit_count, split_bit);
        // Both fragments are reliable (bReliable=1 on each, above); a
        // packet the client reports lost has to bring both back, so the
        // whole chain is kept as one fragment under this packet's
        // sequence, same as it went out (below).
        // Both fragments were emitted under client_mu_. Record the final
        // sequence directly: the generic scanner does not skip partial/name
        // header fields correctly and only recorded the first fragment.
        // That made ClientRestart reuse the second fragment's sequence,
        // which the client discarded as a duplicate before RPC dispatch.
        cs.last_outgoing_reliable_chseq[channel] =
            static_cast<uint16_t>((ch_sequence + 1u) & 0x3ffu);
        // Kept for resending, both fragments as one, since they went in
        // one packet (net/reliable_resend.h). Sent again, they go out as
        // they are, framed as send_bunch_packet_locked frames any bunch --
        // the same prefix, PacketInfo and sentinel bit as above -- but
        // not read back by the scanner, which is skipped here for the
        // reason above and skipped for every resend
        // (send_bunch_packet_locked, `read_back`). Before 2026-09-22
        // nothing sent them again, and a lost PlayerController or pawn
        // open left its channel waiting for good.
        remember_reliable(cs, client_key, sent_seq, channel, chain, chain_bits);
        return true;
    }
    spdlog::warn("[GameServer] send_partial_open_chain: send failed");
    return false;
}

bool GameServer::send_ch0_reliable_payload(const std::string& client_key,
                                 const sockaddr_in& addr,
                                 const uint8_t* payload,
                                 size_t payload_bytes)  {
    // Build a ch=0 reliable data bunch with the given payload bytes.
    // Mirrors the structure decoded from captured pkt#0 (opcode-3):
    //   [1] bControl=0
    //   [1] bIsReplicationPaused=0
    //   [1] bReliable=1
    //   [SIP] ChIdx = 0
    //   [1] bHasPME=0  [1] bHasMBG=0  [1] bPartial=0
    //   [10] ChSeq (ch=0 uses 10-bit ChSeq for NMT/control)
    //   [1] ChName.bIsHardcoded=1  [SIP] EName=255
    //   [13] BDB = payload_bytes * 8
    //   [N] payload bits
    //
    // Per native-bootstrap-sequence.md §2.1.  This is the foundation
    // call for any ch=0 control opcode we emit natively.
    std::lock_guard<std::mutex> lk(client_mu_);
    auto it = clients_.find(client_key);
    if (!it) return false;
    if (it->phase < ClientState::CONNECTED) return false;
    ClientState& cs = *it;

    // Build the bunch into a temp buffer
    uint8_t bunch_buf[512] = {};
    size_t bb = 0;
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb, 0, 1); // bControl=0
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb, 0, 1); // bIsReplicationPaused=0
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb, 1, 1); // bReliable=1
    ue5::write_sip (bunch_buf, sizeof(bunch_buf), bb, 0);    // ChIdx=0
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb, 0, 1); // bHasPME=0
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb, 0, 1); // bHasMBG=0
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb, 0, 1); // bPartial=0
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb,
                    cs.reliable_seq & 0x3FF, 10);            // ChSeq (10-bit ch=0)
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb, 1, 1); // ChName.bIsHardcoded=1
    ue5::write_sip (bunch_buf, sizeof(bunch_buf), bb, 255);  // EName=255 (control name)
    const uint32_t bdb_bits = static_cast<uint32_t>(payload_bytes * 8);
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb, bdb_bits, 13); // BDB
    // Payload bytes
    for (size_t i = 0; i < payload_bytes; ++i) {
        ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb, payload[i], 8);
    }
    const size_t bunch_bits = bb;

    // Wrap in UDP packet (same shape as send_bunch_packet)
    uint8_t buf[1024] = {};
    size_t off = 0;
    write_sc_packet_prefix(buf, sizeof(buf), off, cs, /*handshake=*/false);
    ue5::write_bits(buf, sizeof(buf), off, 1,    1);   // bHasPacketInfo
    ue5::write_bits(buf, sizeof(buf), off, 1023, 10);  // jitter=max
    ue5::write_bits(buf, sizeof(buf), off, 0,    1);   // bHasServerFrameTime
    // Splice bunch bits
    ue5::copy_bits(buf, sizeof(buf), off, bunch_buf, 0, bunch_bits);
    // ── EXTRA SENTINEL BIT (AoC requirement, see send_keepalive ~5659) ──
    // AoC client's PacketHandler expects an extra '1' bit BEFORE the
    // standard add_termination.  Without it the handler misprocesses
    // and reports "Received packet with 0's in last byte" → fault →
    // DisconnectCountdown.  Splice/captured packets bring this bit in
    // their payload; native packets must add it explicitly.
    ue5::write_bits(buf, sizeof(buf), off, 1, 1);
    size_t pkt_len = ue5::add_termination(buf, sizeof(buf), off);
    const uint16_t sent_seq = cs.out_seq;
    cs.out_seq = (cs.out_seq + 1) & ClientState::SEQ_MASK;
    const uint16_t sent_chseq = cs.reliable_seq & 0x3FF;
    cs.reliable_seq++;

    int sent = send_to_client_impl(buf, pkt_len, addr);
    if (sent > 0) {
        spdlog::info("[GameServer] >> ch=0 reliable bunch ({} payload B) "
                     "seq={} chSeq={} ({}B total)",
                     payload_bytes, sent_seq, sent_chseq, pkt_len);
        // Kept for resending (net/reliable_resend.h), since 2026-09-22:
        // its channel-0 sequence is `reliable_seq`, which only climbs, so
        // a resend is either a duplicate to the client or the bunch it is
        // missing.
        remember_reliable(cs, client_key, sent_seq, 0, bunch_buf, bunch_bits);
        return true;
    }
    spdlog::warn("[GameServer] send_ch0_reliable_payload: send failed");
    return false;
}

bool GameServer::has_client_finished_map_load(const std::string& client_key) const  {
    // M1.4.d — Set by the data-receive path when the client sends its
    // first non-empty bunch post-NMT.  Before this flag goes true,
    // the sequencer should NOT emit any world-data bunches (they'll
    // be dropped while the client's game thread is still in LoadMap).
    return drivers_.map_loaded(client_key);
}

aoc::protocol::PlayerNetGuidBlock GameServer::allocate_player_block(
    const std::string& client_key)  {
    // Quiet: the world's actors mint one block each at startup (~35 000 lines at info on the live
    // server, and journald dropped 53 000 more). The per-connection mint in the opcode dispatcher
    // goes to the allocator directly and keeps its info line.
    return allocate_player_block(client_key, /*quiet=*/true);
}

// The same idempotent mint, but at whatever `quiet` asks for
// (net_guid_allocator.h): a spawner-flagged node's own NetGUID block
// logs at debug instead of info (GatherableActorRelay::allocate_block,
// game_server.h). Not virtual: `IGameServerHost` only declares the
// one-arg form above, so this overload exists only to be called
// directly, and only from here on (item 7 -- there used to be a second,
// hand-rolled copy of this same idempotency check in the relay).
aoc::protocol::PlayerNetGuidBlock GameServer::allocate_player_block(const std::string& client_key, bool quiet) {
    // Idempotent — return existing block if already allocated for
    // this client.  This lets PcEmitter, PawnEmitter, and any future
    // emitter share the same block without coordinating allocation
    // order amongst themselves.
    auto existing = native_pc_allocator_.get_block(client_key);
    if (existing.is_valid()) return existing;
    return native_pc_allocator_.allocate_player_block(client_key, quiet);
}


/// Walk an OUTGOING (S>C) packet's bunches and update
/// cs.last_outgoing_reliable_chseq with the highest chSeq seen per
/// channel. The header layout and the walk itself live in
/// net/connection/outgoing_chseq_scan.h now (`scan_outgoing_packet`),
/// which is best-effort the same way this used to be: a field that
/// would run past the packet, or a channel index this server never
/// addresses, stops that packet's walk rather than reading on.
/// Called after every send_captured_packet so we know what chSeq the
/// spliced bytes carried.  Used by send_client_ack_update_level_visibility
/// to pick the next contiguous chSeq for native ch=3 sends.
///
/// `packet_seq` is the caller's own `sent_seq` (the packet sequence this
/// buffer just went out under, or is about to) -- both callers already
/// have it in scope. Not used for tracking; only for AOC_RELIABLE_TRACE's
/// one-line-per-reliable-bunch log below, which needs to say which
/// packet carried a chSeq, not just that the tracker advanced.
void GameServer::scan_outgoing_packet_chseq(ClientState& cs,
                                 const uint8_t* buf, size_t pkt_len,
                                 uint16_t packet_seq) {
    // Parsing itself lives in net/connection/outgoing_chseq_scan.h now,
    // where it is testable without a ClientState/GameServer at all
    // (test_outgoing_chseq_scan.cpp). This wrapper keeps the two things
    // that need the connection: the tracker itself, and the two debug
    // logs that only make sense with a packet_seq/ClientState in scope.
    const auto bunches = aoc::net::scan_outgoing_packet(buf, pkt_len);
    for (const auto& b : bunches) {
        if (b.close && spdlog::should_log(spdlog::level::debug)) {
            // This is the OUTGOING scanner -- both callers hand it a
            // packet we just built -- so these bits are our own close
            // bunches, never the client's. It was tagged [C2S-CLOSE]
            // and read as the client confirming a close, which it
            // cannot be. Ours start 101 (bControl, bOpen clear,
            // bClose); a 111 here would mean this scanner lost
            // alignment before reaching this bunch, not a different
            // sender. Debug, because the format it was written to
            // capture is pinned by test_channel_close now.
            std::string bits;
            for (size_t k = b.header_start_bit;
                 k < pkt_len * 8 && k < b.header_start_bit + 160; ++k)
                bits += ((buf[k >> 3] >> (k & 7)) & 1) ? '1' : '0';
            spdlog::debug("[S2C-CLOSE] {} bits we are sending: {}", bits.size(), bits);
        }
        // AOC_RELIABLE_TRACE: one line per RELIABLE bunch this packet
        // carries -- every field the client's own chSeq bookkeeping
        // cares about, plus a monotonic timestamp to line up against its
        // log's "ReceiveNetGUIDBunch ... ChSequence N" lines.
        if (b.reliable && aoc::net::reliable_trace::enabled()) {
            spdlog::info("[ReliableTrace] send seq={} ch={} chSeq={} bits={} "
                         "open={} close={} partial={} t={}ms",
                         packet_seq, b.channel, b.ch_seq, b.bunch_data_bits,
                         b.open, b.close, b.partial, aoc::net::reliable_trace::now_ms());
        }
    }
    aoc::net::apply_outgoing_chseq(cs.last_outgoing_reliable_chseq, bunches);
}

bool GameServer::send_captured_packet(const std::string& client_key,
                            const sockaddr_in& addr,
                            uint32_t replay_idx)  {
    // Road A — Phase B.0.  Mirror the per-packet emission half of
    // replay_loop, but driven externally by WorldBootstrapEmitter
    // instead of the legacy replay thread.  This lets the native
    // sequencer act as the SOLE driver of the bootstrap stream
    // (no parallel replay thread), while still emitting captured
    // bytes for the ~75 packets we haven't yet promoted to native.
    if (!replay_data_ || replay_data_->packets.empty()) {
        spdlog::warn("[GameServer] send_captured_packet: no replay loaded");
        return false;
    }
    if (replay_idx >= replay_data_->packets.size()) {
        spdlog::warn("[GameServer] send_captured_packet: idx {} out of "
                      "range (have {} packets)",
                      replay_idx, replay_data_->packets.size());
        return false;
    }
    const ReplayPacketInfo& rpkt = replay_data_->packets[replay_idx];
    if (rpkt.bunch_bits == 0) {
        // Sentinel/keepalive — caller should have classified this
        // as Skip in the plan.  Quiet info, not warn.
        spdlog::info("[GameServer] send_captured_packet: idx {} is "
                      "sentinel (bunch_bits=0) — skipping",
                      replay_idx);
        return true;  // not an error, just nothing to send
    }

    // ── PM29 (2026-04-29) — REVERTED ──────────────────────────────
    // Tested skip of replay_idx=241 — CNSF still occurred 378ms later
    // at frame 9 with same Size=0x68000000.  Pkt241 NOT the trigger.
    // Skip removed.  See PM30 below for actual investigation.

    // ── PM34 (2026-04-29) — REVERTED in PM35 ─────────────────────
    // PM34 had a single-pkt skip for replay_idx=46.  PM35 (Path B2
    // Step 1) replaces the entire captured PC chain (replay_idx
    // 22-46) with native emit via PcEmitter, so the per-pkt skip
    // is now redundant — the world_bootstrap_plan.cpp marks all
    // those entries as Skip mode and they never reach this fn.
    // Keeping the comment for traceability.

    std::lock_guard<std::mutex> lk(client_mu_);
    auto it = clients_.find(client_key);
    if (!it) return false;
    if (it->phase < ClientState::CONNECTED) return false;
    ClientState& cs = *it;

    // Reuse the existing builder.  Same code path the replay thread
    // uses, so we get identical wire output.
    uint8_t buf[2048] = {};
    size_t pkt_len = replay_writer_.build_replay_packet(buf, sizeof(buf), rpkt, cs);
    if (pkt_len == 0) {
        spdlog::warn("[GameServer] send_captured_packet: build returned "
                      "0 for idx {} (size {} bunch_bits {})",
                      replay_idx, rpkt.raw.size(), rpkt.bunch_bits);
        return false;
    }

    // ── Phase B.0p4 (2026-04-27 morning) ──────────────────────────
    // NetGUID-88 collision detector (per UPackageMapClient::SerializeNewActor RE).
    //
    // The captured Pawn (pkt#78) uses NetGUID ObjectId=88 (BARE form
    // SIP(88)+0x2a flag).  The client's PackageMap caches a mapping
    // NetGUID → class.  If any earlier packet exports NetGUID 88 to
    // a different class, pkt#78's spawn fails silently (the
    // client_routine NOT_IN_CACHE / class-mismatch path).
    //
    // Scan every spliced packet's raw bytes for the SIP(88)=0xb0 byte
    // pattern and the inline u64 ObjectId=88 pattern.  Log every hit
    // so we can correlate with packet index.  One-time diagnostic;
    // remove once the question is answered.
    if (rpkt.bunch_bits > 0 && replay_idx <= 78) {
        const uint8_t* d = rpkt.raw.data();
        const size_t   n = rpkt.raw.size();
        int sip_hits = 0;
        int inline_hits = 0;
        // SIP-encoded BARE NetGUID 88: byte = (88<<1)|0 = 0xb0
        // Followed typically by the 0x2a flag byte.
        for (size_t i = 0; i + 1 < n; ++i) {
            if (d[i] == 0xb0 && d[i+1] == 0x2a) ++sip_hits;
        }
        // Inline 16-byte FIntrepidNetGUID with ObjectId=88 LE
        // (the 8 ObjectId bytes are 58 00 00 00 00 00 00 00, then any
        // ServerId+Randomizer follows).  Per client_routine RE: hash key
        // is the full 16 bytes, so different ServerId/Randomizer values
        // would hash differently — useful to detect even non-overlapping
        // ObjectId=88 exports that could still cause an ObjectId→FullGUID
        // table conflict.
        for (size_t i = 0; i + 15 < n; ++i) {
            if (d[i]==0x58 && d[i+1]==0 && d[i+2]==0 && d[i+3]==0 &&
                d[i+4]==0 && d[i+5]==0 && d[i+6]==0 && d[i+7]==0) {
                ++inline_hits;
                spdlog::warn("[GUID88-SCAN]   inline at byte {} : "
                              "ServerId={} Randomizer={}",
                              i,
                              *reinterpret_cast<const uint32_t*>(&d[i+8]),
                              *reinterpret_cast<const uint32_t*>(&d[i+12]));
            }
        }
        if (sip_hits || inline_hits) {
            spdlog::warn("[GUID88-SCAN] replay_idx={} bunch_bits={}: "
                          "SIP(0xb0+0x2a)={} | inline_88_xxxx={}",
                          replay_idx, rpkt.bunch_bits, sip_hits, inline_hits);
        }
    }

    const uint16_t sent_seq = cs.out_seq;
    cs.out_seq = (cs.out_seq + 1) & ClientState::SEQ_MASK;

    // Phase B.0e2 (2026-04-27): scan the OUTGOING packet's bunches and
    // update cs.last_outgoing_reliable_chseq so a later native send on
    // the same channel (e.g., the SULV ack on ch=3) can use the correct
    // next chSeq.
    scan_outgoing_packet_chseq(cs, buf, pkt_len, sent_seq);

    int sent = send_to_client_impl(buf, pkt_len, addr);
    if (sent > 0) {
        spdlog::info("[GameServer] >> [SPLICE] replay_idx={} ({}B, "
                      "{} bunch bits) seq={}",
                      replay_idx, pkt_len, rpkt.bunch_bits, sent_seq);
        // Not kept: a captured packet carries the capture's bunches,
        // several to a packet, and this scanner loses its place on their
        // partial and name headers, so they cannot yet be taken apart and
        // kept one by one. A marker is kept in their place, so that a loss
        // reported for this packet is at least said (resend_lost_bunches).
        cs.reliable_resend.sent(sent_seq, aoc::net::ReliableFragment::captured_packet(replay_idx));
        return true;
    }
    spdlog::warn("[GameServer] send_captured_packet: send_to_client failed "
                  "for idx {}", replay_idx);
    return false;
}
