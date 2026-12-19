// Out-of-line GameServer members split from game_server_bootstrap.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows

// Included inside GameServer (net/game_server/game_server.h). The embedded
// bootstrap: what a client is sent between the handshake finishing and the
// world existing for it.
//
// This is EMULATION mode -- a bare launch with none of --native, --replay
// or --use-embedded-bootstrap (game_server_receive.inl's NORMAL branch), or
// a failed --replay load falling back to it. The launch scripts in
// scripts/ all pass --use-embedded-bootstrap or --native, so neither takes
// this path today; "every live session takes this path" (the claim this
// comment used to make) does not hold (docs/open-defects.md). It ships
// captured packets and splices our own bunches into them where the capture
// has nothing to say.
//
// It used to also open the PlayerController's actor channel at the end of
// the run. That send (`send_player_controller_spawn`) wrote its ChSeq as
// 12 bits where the client reads 10 (client_routine.txt:1441) and encoded
// its NetGUIDs as SIP bytes where the client reads a 128-bit
// FIntrepidNetworkGUID (client_routine.txt) -- corrupt on every send,
// independent of any ChSeq value. It is gone; see docs/open-defects.md for
// what replacing it needs.
//
// A file split, not a class split -- see game_server_combat.inl.


// ═══════════════════════════════════════════════════════════════════
// Bootstrap Sender — sends embedded world-state data after NMT_Join
// ═══════════════════════════════════════════════════════════════════

// ── ChSequence patching infrastructure ──────────────────────────
// The bootstrap data contains ChSequence values from the original
// capture session. The client initializes InReliable[ch] from the
// connection's own sequence and expects ChSequence = InReliable[ch] + N.
// We must rewrite all ChSequence values to fit this session's base.
// ChSequence is 10 bits on the AoC wire: the client reads it with
// SerializeInt(MAX=1024) and masks 0x3FF (client_routine.txt:1441-1442;
// the same 10 bits client_state.h's `init_sequences` and
// ReplayPacketWriter::find_chseq_offsets / patch_replay_chseq already
// use). A 12-bit patch here also overwrites the two header bits that
// follow the field (bHardcoded / the ChName SIP byte's continuation bit
// on a non-partial bunch, or bPartialInitial / bPartialCustomExportsFinal
// on a partial one -- see the bunch-header spec below).

// ═══════════════════════════════════════════════════════════════════════
// AoC S>C bunch header — canonical wire-format spec
// ═══════════════════════════════════════════════════════════════════════
//
// This is the authoritative format description for the file.  All bunch
// readers/writers below MUST match this layout.  Empirically validated
// by replay_inspect against 56833 captured bunches.
//
//   bControl(1)
//   if bControl:
//       bCtrlOpen(1)
//       bClose(1)
//       if bClose: CloseReason(SerializeInt MAX=15, 1-4 adaptive bits;
//                  client_routine.txt:330 -- this spec used to claim
//                  MAX=7, one of find_chseq_offsets' two drift bugs)
//   bIsReplicationPaused(1)                     ← always, outside ctrl
//   bReliable(1)
//   ChIndex(SerializeIntPacked — LSB=continuation, 7 data bits per byte)
//   bHasPackageMapExports(1)                    ("bExports" in code)
//   bHasMustBeMappedGUIDs(1)                    ("bGuids"   in code)
//   bPartial(1)
//   if bReliable: ChSequence(10 bits, ReadInt MAX=1024; client_routine.txt:1441)
//   if bPartial:  bPartialInitial(1)
//                 bPartialCustomExportsFinal(1) ← AoC extension (3 flags)
//                 bPartialFinal(1)
//   if bReliable || bCtrlOpen: ChName = bHardcoded(1) + (SerializeIntPacked | FString + FName number),
//                 no exception for a partial continuation
//                 (client_routine.txt:664-669; this spec used to gate it
//                 on `!bPartial || bPartialInitial` too)
//   BunchDataBits(ReadInt MAX=8224 -- the client's real
//                 UNetConnection::MaxPacket*8, docs/bunch-header-data-bits.md;
//                 14 bits when the bunch has under 32 data bits, 13
//                 otherwise -- this spec used to claim a fixed 13/MAX=8192)
//   <payload of BunchDataBits bits>
//
// KEY DIFFERENCES from standard UE5 C>S format:
//   - NO bDataOpen/bDataClose for non-ctrl bunches — channel opens/closes
//     always use bControl=1
//   - ChName has a bHardcoded(1) prefix bit (UPackageMap::StaticSerializeName)
//   - bPartial has 3 sub-fields (not 2) — AoC adds bPartialCustomExportsFinal
//   - ChSequence is 10 bits, same width as stock UE5 (client_routine.txt:1441;
//     this file used to claim 12 here, which is what let the patcher below
//     drift for a while — see docs/open-defects.md)
//
// NOTE: a prior `has_control_bunch()` helper (dead code, never called)
// was removed in the April 2026 cleanup pass.  If you need to scan for
// ch=0 bunches again, use aoc::net::ReplayPacketWriter::find_chseq_offsets() + check the ch_index
// field on each ChSeqPatch entry.
// ═══════════════════════════════════════════════════════════════════════




/// Bootstrap loop: sends embedded world-state packets to bootstrap the client.
/// Called after NMT_Join in emulation mode (no .rply file needed).
void GameServer::bootstrap_loop(const std::string& client_key, sockaddr_in client_addr) {
    spdlog::warn("[Bootstrap] ========================================");
    spdlog::warn("[Bootstrap]  BOOTSTRAP MODE STARTING (after NMT)");
    spdlog::warn("[Bootstrap]  Embedded packets: {}", bootstrap::BOOTSTRAP_PACKET_COUNT);

    // ── Phase 1: Find each packet's ChSequence positions ────────────────
    // AoC initializes InReliable[ch] from this connection's own base for
    // ALL channels. Client expects first reliable ChSequence on any
    // channel = InReliable + 1.
    // S>C ChSequence is 10-bit (MAX_CHSEQUENCE = 1024; client_routine.txt:1441).
    using PktPatchInfo = aoc::net::ReplayPacketWriter::PktPatchInfo;
    std::vector<PktPatchInfo> pkt_info(bootstrap::BOOTSTRAP_PACKET_COUNT);

    int total_patches = 0;
    for (size_t i = 0; i < bootstrap::BOOTSTRAP_PACKET_COUNT; ++i) {
        const auto& bpkt = bootstrap::PACKETS[i];
        if (!bpkt.bunch_data || bpkt.bunch_bits == 0) continue;

        auto aligned = bootstrap::extract_bunch_bits(bpkt);
        auto patches = aoc::net::ReplayPacketWriter::find_chseq_offsets(aligned.data(), aligned.size(), bpkt.bunch_bits);

        total_patches += static_cast<int>(patches.size());
        pkt_info[i].aligned = std::move(aligned);
        pkt_info[i].patches = std::move(patches);
    }
    spdlog::warn("[Bootstrap]  Found {} ChSeq patch candidates", total_patches);

    // Get current session's InReliable base
    uint16_t current_base = 0;
    {
        std::lock_guard<std::mutex> lk(client_mu_);
        auto it = clients_.find(client_key);
        if (!it) return;
        auto& cs = *it;
        current_base = cs.in_reliable_base;
        spdlog::warn("[Bootstrap]  Session state: out_seq={} in_ack_seq={} out_ack_seq={}",
                     cs.out_seq, cs.in_ack_seq, cs.out_ack_seq);
        spdlog::warn("[Bootstrap]  reliable_seq={} in_reliable_base={} custom_field={}",
                     cs.reliable_seq, cs.in_reliable_base,
                     cs.custom_field_captured ? "yes" : "NO");
    }

    // ── Phase 1b + Phase 2 ───────────────────────────────────────────────
    // Retransmit-aware coherence filter, then sequential renumbering.
    // Shared with test_bootstrap_chseq_width.cpp so the loop and its test
    // run the same code -- see
    // aoc::net::ReplayPacketWriter::renumber_chseq_for_bootstrap for the
    // rules and what it still gets wrong (a false first occurrence on a
    // channel still seeds that channel; docs/open-defects.md).
    aoc::net::ReplayPacketWriter::renumber_chseq_for_bootstrap(pkt_info, current_base);

    spdlog::warn("[Bootstrap]  Adaptive pacing: 1ms/20ms/100ms/500ms");
    spdlog::warn("[Bootstrap] ========================================");

    // ── Phase 3: Send packets ──────────────────────────────────────
    constexpr size_t BUF_CAP = 16384;
    std::vector<uint8_t> buf_vec(BUF_CAP, 0);
    uint8_t* buf = buf_vec.data();

    size_t sent_count = 0;
    size_t error_count = 0;
    size_t skip_count = 0;
    uint16_t prev_client_ack = 0;   // stall detection (per-loop locals, not static)
    int stall_count = 0;

    for (size_t i = 0; i < bootstrap::BOOTSTRAP_PACKET_COUNT && running_; ++i) {
        const auto& bpkt = bootstrap::PACKETS[i];

        // Skip empty packets (no bunch data)
        if (!bpkt.bunch_data || bpkt.bunch_bits == 0) {
            ++skip_count;
            continue;
        }

        // (ch=0 filtering is now done at generation time by gen_bootstrap_data.py)

        // ── Adaptive pacing ────────────────────────────────────────
        {
            int ahead = 0;
            {
                std::lock_guard<std::mutex> lk(client_mu_);
                auto it = clients_.find(client_key);
                if (!it) break;
                auto& cs = *it;
                if (cs.phase < ClientState::CONNECTED) {
                    spdlog::warn("[Bootstrap] Client disconnected, stopping");
                    break;
                }
                ahead = static_cast<int>((cs.out_seq - cs.out_ack_seq) & ClientState::SEQ_MASK);
                if (ahead > 8192) ahead -= 16384;
                if (ahead > 500) {
                    spdlog::warn("[Bootstrap] Client unresponsive (ahead={}), stopping", ahead);
                    break;
                }
            }

            // Conservative pacing to prevent client UDP buffer overflow.
            // Windows default UDP rcvbuf ~8KB = ~8 packets of 978B.
            // Even on localhost, aggressive sending overflows the client.
            int delay_ms = 5;  // base: 200 pkt/s max
            if (ahead >= 40) delay_ms = 500;   // ~2 pkt/s
            else if (ahead >= 30) delay_ms = 200; // ~5 pkt/s
            else if (ahead >= 20) delay_ms = 50;  // ~20 pkt/s
            else if (ahead >= 10) delay_ms = 20;  // ~50 pkt/s

            std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
        }

        // ── Build and send packet ──────────────────────────────────
        std::memset(buf, 0, BUF_CAP);
        size_t pkt_len = 0;
        uint16_t pkt_seq = 0, pkt_ack = 0, client_ack = 0;

        {
            std::lock_guard<std::mutex> lk(client_mu_);
            auto it = clients_.find(client_key);
            if (!it || it->phase < ClientState::CONNECTED) {
                spdlog::error("[Bootstrap] Client {} gone, stopping", client_key);
                break;
            }
            auto& cs = *it;
            pkt_seq = cs.out_seq;
            pkt_ack = cs.in_ack_seq;
            client_ack = cs.out_ack_seq;
            // Use patched aligned data if available
            const uint8_t* pdata = pkt_info[i].aligned.empty()
                ? nullptr : pkt_info[i].aligned.data();
            pkt_len = replay_writer_.build_bootstrap_packet(buf, BUF_CAP, bpkt, cs, pdata);
            if (pkt_len > 0) {
                cs.out_seq = (cs.out_seq + 1) & ClientState::SEQ_MASK;
            } else {
                ++skip_count;
            }
        }

        if (pkt_len > 0) {
            int sent = send_to_client(buf, pkt_len, client_addr);
            if (sent > 0) {
                ++sent_count;
                int ahead = static_cast<int>((pkt_seq - client_ack) & 0x3FFF);
                if (ahead > 8192) ahead -= 16384;

                // ── Bunch summary for diagnostics (skip=false only) ──
                std::string bunch_summary;
                {
                    const auto& pi = pkt_info[i];
                    if (!pi.patches.empty() || !pi.aligned.empty()) {
                        // Skip false-positive positions; annotate retransmits with 'r'
                        // Also show bit_off so we can verify the patch lands at a
                        // plausible ChSeq position (helps spot false-positive seeds).
                        for (const auto& p : pi.patches) {
                            if (p.skip) continue;
                            uint16_t chseq = static_cast<uint16_t>(
                                ue5::read_bits_at(pi.aligned.data(), pi.aligned.size(),
                                                 p.bit_offset, 10));
                            if (!bunch_summary.empty()) bunch_summary += ", ";
                            bunch_summary += "ch=" + std::to_string(p.ch_index)
                                + "@" + std::to_string(p.bit_offset)
                                + ":" + std::to_string(chseq);
                            if (p.retransmit) bunch_summary += "r"; // retransmit marker
                        }
                    }
                    if (bunch_summary.empty()) bunch_summary = "(no-rel)";
                }

                // Log ALL bootstrap packets (full visibility)
                spdlog::info("[Bootstrap] >> #{} {}B seq={} ack={} ahead={} [{}]",
                             i + 1, pkt_len, pkt_seq, pkt_ack, ahead, bunch_summary);

                // Detect client ack stall (non-static: per-bootstrap-loop locals)
                if (sent_count > 1 && client_ack == prev_client_ack) {
                    ++stall_count;
                    if (stall_count == 5)
                        spdlog::warn("[Bootstrap] ⚠ Client ack STALLED at {} for {} packets",
                                     client_ack, stall_count);
                    else if (stall_count == 20)
                        spdlog::warn("[Bootstrap] ⚠ Client ack STALLED at {} for {} packets — likely disconnected",
                                     client_ack, stall_count);
                } else {
                    if (stall_count > 3)
                        spdlog::info("[Bootstrap] Client ack resumed after {} stalled packets (now={})",
                                     stall_count, client_ack);
                    stall_count = 0;
                }
                prev_client_ack = client_ack;

                // Log first 3 packets hex header for verification
                if (sent_count <= 3)
                    spdlog::info("[Bootstrap]    first16: {}", ue5::hex_dump(buf, std::min(pkt_len, size_t(16)), 16));
            } else {
                ++error_count;
                if (error_count <= 5)
                    spdlog::warn("[Bootstrap] Send failed at #{}", i + 1);
            }
        }
    }

    spdlog::warn("[Bootstrap] ========================================");
    spdlog::warn("[Bootstrap]  BOOTSTRAP COMPLETE");
    spdlog::warn("[Bootstrap]  Sent: {} (skipped {}, errors {})",
                 sent_count, skip_count, error_count);
    spdlog::warn("[Bootstrap] ========================================");

    // Reset last_activity so the idle timer starts fresh from now.
    // bootstrap_active stays TRUE here — the timeout check uses it to
    // apply the 300s limit instead of 30s.  We clear it only AFTER the
    // post-bootstrap keepalive loop so the timeout never reverts to 30s
    // while the client is still loading the world.
    {
        std::lock_guard<std::mutex> lk(client_mu_);
        auto it = clients_.find(client_key);
        if (it)
            it->last_activity = std::chrono::steady_clock::now();
    }

    // Keep connection alive after bootstrap.
    // bootstrap_active remains true throughout so the 300s idle timeout
    // stays in effect while the client finishes loading the world.
    while (running_) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        std::lock_guard<std::mutex> lk(client_mu_);
        auto it = clients_.find(client_key);
        if (!it || it->phase < ClientState::CONNECTED) break;
        send_keepalive((*it), client_addr, client_key);
    }

    // Clear the per-client flag NOW (after keepalive loop) so a reconnect
    // can trigger a fresh bootstrap, and so the normal 30s idle timeout
    // resumes only after the client has fully entered the world.
    {
        std::lock_guard<std::mutex> lk(client_mu_);
        auto it = clients_.find(client_key);
        if (it) it->bootstrap_active = false;
    }
}
