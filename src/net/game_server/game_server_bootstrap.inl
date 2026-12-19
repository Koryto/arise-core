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
void bootstrap_loop(const std::string& client_key, sockaddr_in client_addr);
