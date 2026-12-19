// Out-of-line GameServer members split from game_server_world_entry.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "features/nodes/data/node_roles_projection.h"
#include "world/npc_turn.h"
#include "protocol/wire/bit_copy.h"
#include "protocol/emit/game_state_open_codec.h"

void GameServer::on_world_bootstrap_complete(const std::string& client_key,
                                   const sockaddr_in& addr) {
    // ── PM27 (2026-04-29) — DEADLOCK FIX ──
    //
    // PM26 called send_client_restart_native while holding client_mu_,
    // but that function ALSO takes client_mu_, causing a deadlock that
    // froze the server.  Fix: capture state under lock, RELEASE the
    // lock, fire native CR (which takes the lock internally), then
    // re-acquire to drain SULV ACKs as before.
    bool should_fire_cr = false;
    uint16_t tracker_ch3 = 0;
    {
        std::lock_guard<std::mutex> lk(client_mu_);
        auto it = clients_.find(client_key);
        if (!it) return;
        ClientState& cs = *it;
        cs.world_bootstrap_complete = true;

        // POSSESSION FIX (2026-06-09): the legacy writer flipped
        // pkt78_emitted only when a bunch of exactly 4725 bits shipped
        // (game_server.h:2034) — a fossil constant no current pkt#78 stream
        // matches (streams are 3083/4749/5160), so in --native mode the flag
        // never flipped and ClientRestart deferred forever (the 932x
        // "pkt#78 not yet emitted" loading-screen loop). By the time the
        // bootstrap completes, the native player Pawn (minted GUID
        // block.player_pawn = 16777218) HAS been emitted, so a possessable
        // pawn exists now. Mark it so the CR-fire below (and the reactive
        // ServerNotifyLoadedWorld handler) become eligible.
        if (!cs.pkt78_emitted) {
            cs.pkt78_emitted = true;
            spdlog::warn("[POST-BOOTSTRAP] native pawn emitted — "
                         "pkt78_emitted set, possession now eligible");
        }

        if (cs.pkt78_emitted && !cs.reactive_clientrestart_sent) {
            cs.reactive_clientrestart_sent = true;
            should_fire_cr = true;
            auto trk = cs.last_outgoing_reliable_chseq.find(3);
            if (trk != cs.last_outgoing_reliable_chseq.end()) {
                tracker_ch3 = trk->second;
            }
        }
    } // ← LOCK RELEASED HERE

    // Fire native CR WITHOUT holding the lock
    if (should_fire_cr) {
        spdlog::warn("[POST-BOOTSTRAP] firing ClientRestart ONCE "
                     "(handle 31, native pawn; tracker[ch=3]={}, chSeq={})",
                     tracker_ch3,
                     (uint16_t)((tracker_ch3 + 1) & 0x3FF));
        // RANK 4 (2026-06-09): fire EXACTLY ONCE.  The old 6× loop sent the
        // correct ClientRestart (wire handle 31) followed by 5 mis-handled
        // RPCs (32..36) on the SAME reliable channel — those corrupt the
        // client's RPC stream right after the good one.  Pawn GUID is set to
        // the native minted pawn inside send_client_restart_native.  If the
        // client needs another, it asks via ClientRetryClientRestart.
        bool ok = send_client_restart_native(
            client_key, addr,
            /*pawn_obj_id=*/0,     // set to native pawn inside the function
            /*pawn_server_id=*/0,
            /*pawn_randomizer=*/0);
        if (!ok) {
            spdlog::warn("[POST-BOOTSTRAP] native ClientRestart send FAILED");
        }

        // RANK 4 (2026-06-09): INDEPENDENT possession path via the
        // AController::Pawn replicated property (OnRep_Pawn →
        // AcknowledgePossession).  DEFAULT-OFF — gated by
        // probe_pawn_property_emit.txt (ABSENT or "0" ⇒ skip; "1" ⇒
        // emit the Pawn-property bunch immediately AFTER the ClientRestart
        // RPC bunch, on the same ch=3 reliable channel via the contiguous
        // chSeq tracker).  This gives possession a second shot even if the
        // ClientRestart RPC's FClassNetCache index is wrong, because both
        // paths share the same receiver framing + FieldNetIndex space
        // (docs/re-plan/poss/CLASSNETCACHE-TABLE.md §6).  Failure is
        // non-fatal — log a warning and continue the SULV drain.
        auto read_probe_emit = [](const char* path) -> uint32_t {
            std::FILE* fp = std::fopen(path, "r");
            if (!fp) return 0u;
            uint32_t n = 0u;
            std::fscanf(fp, "%u", &n);
            std::fclose(fp);
            return n;
        };
        if (read_probe_emit("probe_pawn_property_emit.txt") != 0u) {
            spdlog::warn("[POST-BOOTSTRAP] probe_pawn_property_emit=1 — "
                         "firing independent Pawn-property possession path");
            bool pawn_ok = send_pawn_property_native(client_key, addr);
            if (!pawn_ok) {
                spdlog::warn("[POST-BOOTSTRAP] native Pawn-property send FAILED "
                             "(non-fatal — ClientRestart path unaffected)");
            }
        }
    }

    // Now do the original SULV drain (re-acquire lock)
    std::lock_guard<std::mutex> lk(client_mu_);
    auto it = clients_.find(client_key);
    if (!it) return;
    ClientState& cs = *it;

    // Account combat settings a 1006 brought before the controller channel
    // took anything (combat_settings.inl). Normally a no-op: the client
    // sends them about a second after it acknowledges possession.
    flush_combat_settings(cs, client_key);
    // FriendsList / PendingFriendRequests deferred while bootstrap was still running (#1754).
    if (config_.native_mode && !is_relay_mode()) friends_.tick(client_key);

    if (cs.pending_sulv_acks.empty()) {
        spdlog::info("[GameServer] on_world_bootstrap_complete: no SULV "
                      "acks queued — nothing to drain");
        return;
    }

    uint16_t ch3_seq_seen = 0;
    auto trk = cs.last_outgoing_reliable_chseq.find(3);
    if (trk != cs.last_outgoing_reliable_chseq.end()) {
        ch3_seq_seen = trk->second;
    }
    spdlog::warn("[GameServer] Draining {} pending SULV ACKs (ch=3 last "
                  "outgoing chSeq={})",
                  cs.pending_sulv_acks.size(), ch3_seq_seen);

    // Move queue out so we can release the lock during sends (the send
    // function takes the lock internally via cs reference; we already
    // hold it, so we'll send under the same lock — that's OK).
    auto queue = std::move(cs.pending_sulv_acks);
    cs.pending_sulv_acks.clear();

    for (const auto& ack : queue) {
        // send_client_ack_update_level_visibility reads
        // cs.last_outgoing_reliable_chseq[3] and bumps it for the next
        // call, so successive ACKs pick contiguous chSeq values.
        (void)send_client_ack_update_level_visibility(
            cs, addr, client_key, ack.package_name, ack.triggering_ch_idx,
            ack.visibility_request_id);
    }
}

bool GameServer::send_client_initialize_character_native(
        const std::string& client_key,
        const sockaddr_in& addr,
        const std::string& character_name) {
    (void)character_name;  // SDK confirms ClientInitializeCharacter() takes NO params

    // 2026-05-06 — REWRITTEN to use PropertyUpdateBunchBuilder, which is
    // the SAME path that ClientRestart RPC uses successfully (proven by
    // PM97 — possession works).  The PRIOR manual bunch construction
    // produced a "Bunch data overflowed" error on the client (per
    // AOC.log).
    //
    // Probe knobs (no rebuild required):
    //   probe_cic_handle.txt   — wire handle (default 142 -- refuted, see
    //                            the function header above; 173 is what
    //                            net_function_table.inc derives)
    //   probe_cic_max.txt      — SerializeInt MAX (default 1024)
    //   probe_cic_chseq.txt    — ch=3 reliable chSeq (default 957)
    //   probe_cic_autofuzz.txt — if "1", auto-increment handle each restart
    //                            using probe_cic_handle.txt as state
    auto read_probe_uint = [](const char* path, uint32_t default_val) -> uint32_t {
        std::FILE* fp = std::fopen(path, "r");
        if (!fp) return default_val;
        uint32_t n = default_val;
        std::fscanf(fp, "%u", &n);
        std::fclose(fp);
        return n;
    };
    auto write_probe_uint = [](const char* path, uint32_t value) {
        std::FILE* fp = std::fopen(path, "w");
        if (!fp) return;
        std::fprintf(fp, "%u\n", value);
        std::fclose(fp);
    };
    const uint32_t wire_handle = read_probe_uint("probe_cic_handle.txt", 142u);
    const uint32_t handle_max  = read_probe_uint("probe_cic_max.txt",   1024u);
    const uint32_t cic_chseq   = read_probe_uint("probe_cic_chseq.txt",  957u);
    const uint32_t auto_fuzz   = read_probe_uint("probe_cic_autofuzz.txt", 0u);

    // Auto-fuzz: write the NEXT handle to try after this run.
    // 2026-05-06 update: empirical findings via dispatch:
    //   handle 142 → ClientDebugNpc (SDK pos 12)
    //   handle 160 → ClientGMReceiveServiceBuildingPlotData (not in SDK,
    //                added in current build between SDK pos 25 and 26)
    // Target ClientInitializeCharacter alphabetizes between
    // ClientHitConfirmationsReliable (SDK pos 29) and ClientInterruptCraft
    // (pos 31).  Walking upward from 160 to find it.
    if (auto_fuzz != 0) {
        static const uint32_t fuzz_order[] = {
            160, 161, 162, 163, 164, 165, 166, 167, 168, 169,
            170, 171, 172, 173, 174, 175, 176, 177, 178, 179, 180
        };
        const size_t fuzz_count = sizeof(fuzz_order) / sizeof(fuzz_order[0]);
        uint32_t next = fuzz_order[0];
        for (size_t i = 0; i < fuzz_count; ++i) {
            if (fuzz_order[i] == wire_handle) {
                next = fuzz_order[(i + 1) % fuzz_count];
                break;
            }
        }
        write_probe_uint("probe_cic_handle.txt", next);
        spdlog::warn("[CIC-FUZZ] this run handle={} → next launch will try handle={}",
                     wire_handle, next);
    }

    spdlog::warn("[CIC] ClientInitializeCharacter() — wire_handle={} "
                 "(MAX={})  [SDK: zero params, builder-routed]",
                 wire_handle, handle_max);

    // ── Build via PropertyUpdateBunchBuilder (mirrors emit_pawn_link) ──
    aoc::protocol::emit::PropertyUpdateBunchBuilder b;
    b.set_channel(3);
    b.set_ch_sequence(static_cast<uint16_t>(cic_chseq & 0x3FFu));
    b.set_reliable(true);
    b.set_ch_name_hardcoded(102);   // NAME_Actor (matches PC channel open)

    b.v3_begin_content_block_channel_actor(handle_max);
    b.v3_add_rpc_no_params(wire_handle);
    b.v3_end_content_block();
    b.v3_finish_bunch();

    aoc::protocol::emit::BunchWriter bw;
    const size_t bunch_bits = b.build(bw);
    if (bunch_bits == 0) {
        spdlog::error("[CIC] builder returned 0 bits");
        return false;
    }

    // Locked here (rather than through send_bunch_packet) so the packet
    // sequence this send lands on is known and the reliable bunch above
    // (b.set_reliable(true)) can be kept for resending, like every other
    // reliable send on this channel.
    bool ok = false;
    {
        std::lock_guard<std::mutex> lk(client_mu_);
        auto it = clients_.find(client_key);
        if (it && it->phase >= ClientState::CONNECTED) {
            ClientState& cs = *it;
            const auto packet_seq = send_bunch_packet_locked(cs, client_key, addr, bw.data(), bunch_bits);
            ok = packet_seq.has_value();
            if (ok) remember_reliable(cs, client_key, *packet_seq, 3, bw.data(), bunch_bits);
        }
    }
    spdlog::warn("[GameServer] >> ★ NATIVE ClientInitializeCharacter() "
                  "(NO PARAMS) wire_handle={} chSeq={} bunch_bits={} ok={}",
                  wire_handle, cic_chseq, bunch_bits, ok);
    return ok;
}

const aoc::world::CityNodeCatalog& GameServer::city_node_catalog() {
    return catalogs_.city_nodes(config_.design_directory);
}

bool GameServer::send_node_roles(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                    int64_t mayor, int64_t citizen) {
    namespace emit = aoc::protocol::emit;
    // Project stateless GMs onto retail's off-map CheckMayor_OfTestNode on the wire only, so right-clicking
    // mayor mounts passes client ValidateItemUse without altering stored DB roles or real Verra citizenship.
    const bool is_gm = character_states_.read(client_key, [](const auto& c) {
        return c.identity().game_master;
    }).value_or(false);
    const auto wire = aoc::nodes::NodeRolesProjection::for_wire(mayor, citizen, is_gm);
    const auto block = emit::OwnerInfoCodec::node_roles_block(owner_info_guid(client_key),
                                                               std::optional<int64_t>(wire.mayor),
                                                               std::optional<int64_t>(wire.citizen));
    if (!send_pawn_blocks(cs, addr, client_key, block)) {
        spdlog::warn("[Mayor] Node roles for {} could not be sent", client_key);
        return false;
    }
    spdlog::info("[Mayor] Node roles sent to {}: mayor={} citizen={}", client_key, wire.mayor, wire.citizen);
    // A citizen of a node at war is told so and sent its wars (docs/node-wars.md), once the client knows its node.
    // Strip the synthetic GM test node so NodeWars only ever sees real Verra citizenship.
    if (node_wars_) node_wars_->logged_in(client_key, aoc::nodes::NodeRolesProjection::real_citizen_id(citizen));
    return true;
}

bool GameServer::send_client_restart_native(const std::string& client_key,
                                  const sockaddr_in& addr,
                                  uint64_t pawn_obj_id,
                                  uint32_t pawn_server_id,
                                  uint32_t pawn_randomizer) {
    // PM23 (2026-04-28): use FULL FIntrepidNetGUID (128 bits), not BARE.
    // (Prior `(void)` annotations removed - we now use these fields.)

    std::lock_guard<std::mutex> lk(client_mu_);
    auto it = clients_.find(client_key);
    if (!it) return false;
    if (it->phase < ClientState::CONNECTED) return false;
    ClientState& cs = *it;

    // ── Phase B.0p11 (2026-04-28 PM11) — chSeq with safe floor past PC chain ──
    //
    // Previous attempts:
    //   - PM7: hardcoded 2080 — gap from real session
    //   - PM8: cs.last_outgoing_reliable_chseq[3]+1 — but tracker reads
    //          12 bits, conflated chSeq with neighboring fields
    //   - PM9: tracker reads 10 bits — correct, but also exposes that
    //          scan_outgoing_packet_chseq only walks bunch[0] of each
    //          packet (multi-bunch partial chains don't advance tracker)
    //   - PM10: cur==0 first-touch fix — tracker advances on each spliced
    //          packet's bunch[0], but stops at 955 because subsequent
    //          bunches in pkt#22 (chSeq 956, 957) aren't tracked
    //
    // Live test PM10: ClientRestart fired at chSeq=955+1=956, conflicting
    // with captured pkt#22 bunch[2] at chSeq=956 (same chSeq).  Client
    // dropped one as duplicate.  Loading screen alternates between
    // "Waiting for WP Streaming" (60s) and "No valid pawn" (recreated)
    // — flashing 0-100% pattern.
    //
    // Fix (PM11): apply a SAFETY FLOOR.  Captured PC chain occupies
    // chSeqs 954..957 (10-bit).  Continuation bunches in pkts 47-149
    // span up to ~970-980.  Use floor of 1000 to clear all of them.
    // Higher chSeqs in pkts 150-500 (deep splice) might wrap past 1023
    // back into single digits, but the client's reliable-seq window
    // tolerates wrap-back as forward via the half-window rule.
    // ── PM26 (2026-04-29) — REMOVE chSeq floor, use exact tracker+1 ──
    //
    // PM11's `kMinChSeqForCR=1000` floor was assumed to "clear" the PC
    // chain.  But UE5 reliable channels are STRICTLY contiguous.  If
    // client's InReliable[3] is at 985 and we send chSeq=1000, the
    // client QUEUES our bunch waiting for chSeq 986-999 that never
    // arrive — bunch sits in queue forever, never executed.
    //
    // This explains why ALL native CR attempts in PM7-PM25 silently
    // failed (queued, not processed).  The fix: use exact tracker+1,
    // NO floor.
    //
    // The tracker advances correctly for every bunch we ship (after
    // the PM26 multi-bunch tracker fix in scan_outgoing_packet_chseq).
    uint16_t last_ch3_seen = 0;
    auto trk = cs.last_outgoing_reliable_chseq.find(3);
    if (trk != cs.last_outgoing_reliable_chseq.end()) {
        last_ch3_seen = trk->second;
    }
    // Use exact next-in-sequence chSeq. Wrap at 1024 (10-bit); 0 is valid after 1023 (#1567).
    const uint16_t candidate = static_cast<uint16_t>((last_ch3_seen + 1u) & 0x3FFu);
    const uint32_t this_chseq_value = candidate;
    // send_kept advances the tracker through send_bunch_packet_locked's
    // outgoing scan only after each packet is sent. An early return or a
    // failed packet must leave its channel sequence available.

    // ── Phase B.0p12 (2026-04-28 PM12) — handle FUZZ across sessions ──
    //
    // PM7-PM11: chSeq alignment fixes succeeded.  Bunch now reaches the
    // client.  But handle=52 doesn't elicit any C>S Server* RPC response,
    // meaning either it's out-of-bounds or it's a property (not RPC).
    //
    // PM12 strategy: rotate through candidate handles, one per session.
    // Counter persists across reconnects (static thread_local).  After
    // each test, user reconnects → next handle is tried.  Watch C>S for
    // dispatch byte 0x76 (ServerAcknowledgePossession = SUCCESS) or
    // 0x7E (ServerCheckClientPossession = handle right, Pawn ref wrong).
    //
    // Candidate list (priority order):
    //   25, 26 — alphabetical pos in AOC Client* table (0/1 indexed)
    //   27-32 — adjacent (AOC's 18 added Client* RPCs may shift handle)
    //   50, 51, 53, 54, 55, 56 — if Server*=N preceding, then offset
    //   22 — same as ServerNotifyLoadedWorld empirically
    //   60, 65, 70 — far-out speculation
    // RANK 4 (2026-06-09): handle fuzz REMOVED — see the pinned wire_handle
    // below.  The old 18-way thread_local fuzz only hit the correct value
    // on the FIRST attempt of a fresh process and never restarted at the
    // right index on reconnect, so possession was effectively never tried
    // with the right handle after the very first server boot.
    // ── PM23 (2026-04-28) — wire_handle uses CALV +5 reserved offset ──
    //
    // PM22 retest with wire_handle = kFieldHandle + 1 (for handle=25,
    // wire_handle=26) elicited NO ServerAcknowledgePossession from client.
    // The bunch was clean (no CNSF) but possession didn't trigger.
    //
    // Comparison with CALV (which works after PM21 fix):
    //   CALV (alphabetical pos 2 1-indexed): wire_idx = 2 + 5 = 7
    //   Dispatch byte = (7<<1)|0 = 0x0E
    //
    // ClientRestart (alphabetical pos 26 1-indexed = 25 0-indexed):
    //   wire_idx = 26 + 5 = 31
    //   Our kFieldHandle is 0-indexed alphabetical pos.
    //   Therefore wire_handle = kFieldHandle + 6 (= +1 to make 1-indexed +5 reserved)
    //
    // For the default fuzz handle 25: wire_handle = 25 + 6 = 31 (matches PM7 prediction)
    // RepIndex = 31, read as a real SerializeInt(value, max(2,FieldCount)) —
    // NOT SIP, NOT fixed-8-bit (2026-06-09, docs/re-plan/REPINDEX-RESOLUTION.md).
    // The receiver ReadFieldHeaderAndPayload (protocol notes)
    // reads the selector via SerializeInt [vtable+400] with max = the CHANNEL
    // ACTOR class's full GetMaxIndex (AAoCPlayerControllerBP_C ≈ 1048), then
    // indexes FieldCache[RepIndex].  Value 31 = APlayerController FUNC_Net local
    // index 26 + the 5-slot block base, anchored to four captured C->S Server*
    // wire bytes (0x76/0x7E/0x80/0x86 => 59/63/64/67), incl. ground-truth
    // ServerNotifyLoadedWorld=67; ClientRestart = 67 - 36 (same FUNC_Net block) = 31.
    // The descriptor's 0x45=69 was the FFuncParams constant marker, not an index
    // (69 ≈ a Server* RPC, invalid on an S->C bunch -> empty slot -> close).
    // SerializeInt(31, 1048) = 10 bits, LSB-first bytes 0x1F 0x00.  Writing 31 in
    // the WRONG width (8-bit / SIP 0x3E) is why it failed before: the 10-bit
    // reader realigns and decodes a garbage field.
    // MaxIndex = 256 (NOT 1048).  LIVE EVIDENCE (client AOC.log oracle): the
    // prior 8-bit build (outer_payload_bits=152) reached "Invalid replicated
    // field" — i.e. the client read the selector as 8 bits and got into the
    // field lookup — so its runtime GetMaxIndex puts SerializeInt(31) in the
    // 8-bit window [160,287].  Writing it as 10 bits (max=1048) added 2 zero pad
    // bits that desynced the following NumPayloadBits SIP -> the client measured
    // the content block past the bunch end -> ContentBlockFail/Bunch.IsError.
    // SerializeInt(31, 256) = 8 bits = byte 0x1F.  Value 31 stays (well-anchored
    // to captured ServerNotifyLoadedWorld=67); only the width was wrong.
    //
    // Probe knobs (no rebuild required — mirrors send_client_initialize_
    // character_native above; one client relogin = one candidate tried):
    //   probe_cr_handle.txt   — RepIndex / FieldNetIndex (default 129 —
    //                           the SDK-derived FClassNetCache rank-1; the
    //                           old 31 is oracle-PROVEN-WRONG, see
    //                           docs/re-plan/poss/CLASSNETCACHE-TABLE.md)
    //   probe_cr_max.txt      — SerializeInt MAX (default 256 = 8 bits,
    //                           oracle-confirmed CORRECT — leave alone)
    //   probe_cr_autofuzz.txt — if "1", strided sweep: each connection emits
    //                           start + sweepidx*stride, advancing sweepidx by
    //                           one per relogin so the live client NAMES the
    //                           field at each index (OutField:) and we map the
    //                           FClassNetCache to find the ClientRestart
    //                           FUNCTION slot.  Knobs:
    //                             probe_cr_sweep_start.txt  (default 0)
    //                             probe_cr_sweep_stride.txt (default 1)
    //                             probe_cr_sweepidx.txt     (position; auto)
    //                           See docs/re-plan/poss/INDEX-NAME-MAP.md +
    //                           rpc-dispatch-path.md (need a function-tagged
    //                           slot, not a property slot).
    auto read_probe_uint = [](const char* path, uint32_t default_val,
                              bool* found = nullptr) -> uint32_t {
        std::FILE* fp = std::fopen(path, "r");
        if (found) *found = (fp != nullptr);
        if (!fp) return default_val;
        uint32_t n = default_val;
        std::fscanf(fp, "%u", &n);
        std::fclose(fp);
        return n;
    };
    auto write_probe_uint = [](const char* path, uint32_t value) {
        std::FILE* fp = std::fopen(path, "w");
        if (!fp) return;
        std::fprintf(fp, "%u\n", value);
        std::fclose(fp);
    };
    bool handle_from_file = false;
    bool max_from_file    = false;
    uint32_t wire_handle =                          // ClientRestart ClassNetCache FieldNetIndex
        read_probe_uint("probe_cr_handle.txt", 45u, &handle_from_file);
    const uint32_t kClientRestartMaxIndex =        // live FieldCount+1 (probe-overridable)
        read_probe_uint("probe_cr_max.txt", 1032u, &max_from_file);
    const uint32_t auto_fuzz = read_probe_uint("probe_cr_autofuzz.txt", 0u);

    // Auto-fuzz: STRIDED sweep to MAP the FClassNetCache empirically. The
    // live client logs "OutField: <name>" for every populated slot (property)
    // and routes function-tagged slots to the RPC dispatcher, so each relogin
    // names one index. We sweep start, start+stride, start+2*stride, ... to
    // locate the ClientRestart FUNCTION slot (analytic index derivation failed
    // 4x; see docs/re-plan/poss/REAL-RECEIVER-FRAMING.md + rpc-dispatch-path.md).
    const char* handle_source_dyn = nullptr;
    if (auto_fuzz != 0) {
        const uint32_t sweep_start  = read_probe_uint("probe_cr_sweep_start.txt", 0u);
        const uint32_t sweep_stride = std::max(1u, read_probe_uint("probe_cr_sweep_stride.txt", 1u));
        uint32_t sweep_idx = read_probe_uint("probe_cr_sweepidx.txt", 0u);
        const uint32_t this_val = sweep_start + sweep_idx * sweep_stride;
        wire_handle = this_val;
        handle_source_dyn = "autofuzz-sweep";
        write_probe_uint("probe_cr_sweepidx.txt", sweep_idx + 1u);
        // Mirror the value into probe_cr_handle.txt so the operator can read
        // back exactly what this run used even without the server log.
        write_probe_uint("probe_cr_handle.txt", this_val);
        spdlog::info("[CR-FUZZ] sweep#{} start={} stride={} -> handle={}; next relogin advances",
                     sweep_idx, sweep_start, sweep_stride, this_val);
    }

    const char* handle_source = (auto_fuzz != 0)   ? handle_source_dyn
                              : handle_from_file   ? "probe-file"
                                                   : "default";
    spdlog::info("[PAWN] ClientRestart RepIndex={} (SerializeInt max={} -> {} bits) "
                 "handle-source={} max-source={}",
                 wire_handle, kClientRestartMaxIndex,
                 ue5::serialize_int_bit_count(wire_handle, kClientRestartMaxIndex),
                 handle_source, max_from_file ? "probe-file" : "default");

    // ── PM24 (2026-04-29) — Pawn NetGUID candidates from packet scan ──
    //
    // PM18-PM23 RE confirmed AOC NetGUID is 128 bits (client_routine
    // reads 4× uint32 raw, client_routine cache hash uses 16 bytes).
    // Layout: {ObjectId u64, ServerId u32, Randomizer u32}.
    //
    // scan_actor_opens_pm24.py extracted NetGUIDs from all 1377 actor
    // opens in reference trace.  The PC is at pkt 22 ch=3 with:
    //   ObjectId u64 = 0x2254786600000006
    //   ServerId u32 = 0x613FAFEB
    //   Randomizer u32 = 0
    //
    // The Pawn's NetGUID is one of the SUBSEQUENT actor opens.  Strong
    // candidate: pkt 62 ch=14 (40 pkts after PC, biggest BDB=7329 bits).
    //
    // Cycle through candidates via thread_local fuzz_idx; each test
    // session = one attempt.  Server-restart advances to next candidate.
    // POSSESSION FIX (2026-06-09): the old kPawnCandidates fuzz cycled
    // CAPTURED-session GUIDs (pkt62 etc.) that the NATIVE client never
    // registers, so ServerAcknowledgePossession could never resolve them.
    // Point ClientRestart at the actual native player Pawn the client DID
    // register via PlayerPawnEmitter::emit_open: ObjectId = the per-client
    // native pawn from allocate_player_block(client_key) (idempotent — the
    // SAME block the emitter minted, robust across reconnects/slots),
    // ServerId = 60, Randomizer = aoc::protocol::randomizer_for(obj) — the
    // one the emitter registered it with, so the CR references the exact
    // 128-bit GUID the client has cached.
    const uint64_t native_pawn_obj = allocate_player_block(client_key).pawn;
    pawn_obj_id     = native_pawn_obj;
    pawn_server_id  = 60u;
    pawn_randomizer = aoc::protocol::randomizer_for(native_pawn_obj);
    spdlog::warn("[PAWN] ClientRestart -> NATIVE minted pawn "
                 "(obj={} srv=60 rnd=0x{:08x})",
                 pawn_obj_id, pawn_randomizer);

    auto sip_bit_count = [](uint32_t v) -> size_t {
        if (v == 0) return 8;
        size_t bits = 0;
        while (v > 0) { bits += 8; v >>= 7; }
        return bits;
    };

    // Install the HUD before possession. The crash at protocol-ref is
    // reached from controller input through GetHUD() with a null result.
    // These static export GUIDs and checksums are from replay22 bunch2.
    namespace emit = aoc::protocol::emit;
    constexpr uint64_t hud_class_guid = 8463636446363390223ULL;
    auto hud_class = emit::ExportEntry::asset(
        hud_class_guid, "BP_AOCHUD_C", 0xac6f1251);
    hud_class.outer = std::make_unique<emit::ExportEntry>(
        emit::ExportEntry::asset(7805116325763694055ULL,
                                 "/Game/UI/Widgets/BP_AOCHUD"));
    hud_class.outer->has_checksum = true; // captured zero checksum is present
    std::vector<emit::ExportEntry> hud_exports;
    hud_exports.push_back(std::move(hud_class));
    // Register the existing controller XPTracker for initial and runtime XP.
    const auto xp_block = allocate_player_block(client_key);
    auto xp_export = emit::ExportEntry::asset(xp_block.base + 23, "XPTracker");
    xp_export.outer = std::make_unique<emit::ExportEntry>();
    xp_export.outer->guid.ObjectId = xp_block.player_controller;
    xp_export.outer->guid.ServerId = 60;
    xp_export.outer->guid.Randomizer = aoc::protocol::randomizer_for(xp_block.player_controller);
    hud_exports.push_back(std::move(xp_export));
    emit::BunchWriter exports;
    emit::PackageMapExporter::write_export_section(exports, hud_exports);

    // Both RPCs have one UObject-derived parameter: presence + raw GUID.
    const auto hud_params = aoc::wire::client_restart_parameters(hud_class_guid, 0, 0);
    const auto pawn_params = aoc::wire::client_restart_parameters(
        pawn_obj_id, pawn_server_id, pawn_randomizer);
    constexpr size_t parameter_bits = aoc::wire::client_restart_parameter_bits;
    emit::BunchWriter fields;
    auto write_rpc = [&](uint32_t index, const auto& params) {
        fields.write_serialize_int(index, kClientRestartMaxIndex);
        fields.write_sip(parameter_bits);
        fields.write_bit_range(params.data(), 0, parameter_bits);
    };
    write_rpc(53, hud_params); // ClientSetHUD, confirmed live cache index
    write_rpc(wire_handle, pawn_params); // ClientRestart
    // CL439850 live FRepLayout: Controller.PlayerState handle 19,
    // Pawn.PlayerState handle 21. ReceiveProperties (protocol-ref)
    // consumes checksum=false, packed handle, raw object GUID, packed zero.
    // Create the PlayerState before either link or possession is processed.
    const uint64_t ps_obj = allocate_player_block(client_key).player_state;
    const uint32_t ps_rnd = aoc::protocol::randomizer_for(ps_obj);
    auto write_guid = [](emit::BunchWriter& out, uint64_t obj,
                         uint32_t server, uint32_t randomizer) {
        out.write_uint64(obj);
        out.write_uint32(server);
        out.write_uint32(randomizer);
    };
    auto state_link = [&](uint32_t handle) {
        emit::BunchWriter properties;
        properties.write_bit(0); // property checksums disabled
        properties.write_sip(handle);
        write_guid(properties, ps_obj, 60, ps_rnd);
        properties.write_sip(0); // end of changed handles
        emit::BunchWriter block;
        block.write_bit(1); // HasRepLayout
        block.write_bit(1); // IsActor
        block.write_sip(properties.bit_pos());
        block.write_bit_range(properties.data(), 0, properties.bit_pos());
        return block;
    };
    auto pc_state = state_link(19);
    // The pawn: RemoteRole, Owner and PlayerState (MountLinkCodec::possessed_pawn).
    // CL439850: RemoteRole handle 8 is received into local Role by
    // FRepLayout's role swap (protocol-ref). A locally controlled pawn must
    // be AutonomousProxy=2, not its CDO SimulatedProxy=1.
    // FByteProperty::NetSerializeItem protocol-ref uses 3 raw bits for
    // ENetRole (max enum value 5), not a full byte. The Owner, handle 15, is
    // this connection's PlayerController: it is the pawn's owning connection
    // whenever its Controller is null, which a ride's seat makes it, and
    // without it the client drops every server RPC on the pawn for the
    // length of the ride -- ServerSetActiveTarget among them, so a creature
    // targeted from the saddle never reached the server (2026-10-10).
    const auto pawn_owner = actor_reference(allocate_player_block(client_key).player_controller);
    auto pawn_state = emit::MountLinkCodec::possessed_pawn(pawn_owner, {ps_obj, 60, ps_rnd});
    // Server-assigned static export IDs (odd), distinct from captured IDs.
    constexpr uint64_t ps_cdo_guid = 0xc0dec0de00000001ULL;
    constexpr uint64_t ps_package_guid = 0xc0dec0de00000003ULL;
    auto ps_cdo = emit::ExportEntry::asset(
        ps_cdo_guid, "Default__AoCPlayerStateBP_C");
    ps_cdo.outer = std::make_unique<emit::ExportEntry>(
        emit::ExportEntry::asset(ps_package_guid,
            "/Game/ThirdPersonCPP/Blueprints/AoCPlayerStateBP"));
    std::vector<emit::ExportEntry> ps_exports;
    ps_exports.push_back(std::move(ps_cdo));
    emit::BunchWriter ps_payload;
    emit::PackageMapExporter::write_export_section(ps_payload, ps_exports);
    write_guid(ps_payload, ps_obj, 60, ps_rnd);
    write_guid(ps_payload, ps_cdo_guid, 0, 0);
    write_guid(ps_payload, 16442478405498561049ULL, 0, 0); // existing level
    ps_payload.write_bits(0, 4); // no location, rotation, scale or velocity
    // Live CL439850 PlayerState layout: PlayerNamePrivate handle 28,
    // FString at +0x400. Use this connection's own character (client_mu_ is held here); the --custom-name
    // argument stands in only for a connection without a stored character.
    aoc::world::CharacterSnapshot character_state{};
    // One profile read per connection (ProfileSlot keeps it), and it runs here under client_mu_: the first call of a connection
    // is a database read while the lock is held (and a failed read is not kept, so a second call here would repeat it): take
    // the reference once. Reading it before the lock would need the handshake to hand the character id over earlier.
    const auto& own_profile = profile_locked(cs);
    character_state.identity.name = own_profile.name.empty() ? custom_name() : own_profile.name;
    character_state.health = {100, 100};
    character_state.mana = {50, 50};
    character_state.stamina = {100, 100};
    try {
        if (!character_states_.snapshot(client_key)) seat_character(client_key, cs.char_id);
        if (const auto state = character_states_.snapshot(client_key)) character_state = *state;
    } catch (const std::exception& ex) {
        spdlog::warn("[Character] Cannot load character {}: {}; using bootstrap defaults", cs.char_id, ex.what());
    }
    spdlog::info("[Stats] {} {} level {}: HP={} MP={} stamina={}",
        character_state.identity.name, character_state.identity.class_name,
        character_state.identity.level, character_state.health.maximum,
        character_state.mana.maximum, character_state.stamina.maximum);
    // From the world's own record: on the error path above
    // `character_state` is still the bootstrap default.
    if (const auto world = character_states_.snapshot(client_key))
        spdlog::info("[GM] {} logs in; game_master={}", world->identity.name, world->identity.game_master);
    const auto ps_properties = emit::CharacterReplicationCodec::player_state_properties(character_state);
    ps_payload.write_bit(1); // HasRepLayout
    ps_payload.write_bit(1);
    ps_payload.write_sip(ps_properties.bit_pos());
    ps_payload.write_bit_range(ps_properties.data(), 0, ps_properties.bit_pos());
    auto wrap_actor_bunch = [](const emit::BunchWriter& payload,
                              uint32_t channel, uint32_t sequence,
                              bool open, bool package_exports) {
        emit::BunchWriter out;
        out.write_bit(open);
        if (open) { out.write_bit(1); out.write_bit(0); }
        out.write_bit(0); // not paused
        out.write_bit(1); // reliable
        out.write_sip(channel);
        out.write_bit(package_exports);
        out.write_bits(0, 2); // no must-map list or partial fragments
        out.write_bits(sequence, 10);
        out.write_bit(1);
        out.write_sip(102); // Actor
        out.write_serialize_int(static_cast<uint32_t>(payload.bit_pos()), ue5::kBunchDataBitsMax);
        out.write_bit_range(payload.data(), 0, payload.bit_pos());
        return out;
    };
    // Only the first restart opens this channel. Retry RPCs reuse the actor.
    const bool open_player_state =
        cs.last_outgoing_reliable_chseq.find(21) == cs.last_outgoing_reliable_chseq.end();
    const auto pawn_tracker = cs.last_outgoing_reliable_chseq.find(19);
    if (!ps_obj || pawn_tracker == cs.last_outgoing_reliable_chseq.end()) {
        spdlog::error("[PlayerState] missing actor allocation or Pawn channel sequence");
        return false;
    }
    const uint16_t pawn_sequence = static_cast<uint16_t>(
        (pawn_tracker->second + 1u) & 0x3ffu);
    // The minimal bootstrap had no World.GameState. GameState's
    // replicated BeginPlay flag starts the client world and actor ticks.
    // Loaded class path verified in CL439850. Slot +18 is the first unused
    // dynamic slot after the allocator's PC/Pawn/PS/component slots.
    const uint64_t gs_obj = allocate_player_block(client_key).base + 18;
    constexpr uint64_t gs_cdo_guid = 0xc0dec0de00000005ULL;
    auto gs_cdo = emit::ExportEntry::asset(gs_cdo_guid, "Default__AoCGameStateBP_C");
    gs_cdo.outer = std::make_unique<emit::ExportEntry>(
        emit::ExportEntry::asset(0xc0dec0de00000007ULL,
            "/Game/GameBlueprints/AoCGameStateBP"));
    std::vector<emit::ExportEntry> gs_exports;
    gs_exports.push_back(std::move(gs_cdo));
    emit::BunchWriter gs_payload;
    emit::PackageMapExporter::write_export_section(gs_payload, gs_exports);
    write_guid(gs_payload, gs_obj, 60, aoc::protocol::randomizer_for(gs_obj));
    write_guid(gs_payload, gs_cdo_guid, 0, 0);
    write_guid(gs_payload, 16442478405498561049ULL, 0, 0);
    gs_payload.write_bits(0, 4); // transform defaults
    // Actor contributes handles 1..18; GameModeClass=19, SpectatorClass=20, bReplicatedHasBegunPlay=21, and
    // CombatSettings.Abilities.WeaponComboTag=42 (protocol/emit/game_state_open_codec.h).
    const emit::BunchWriter gs_properties = emit::game_state_open_properties();
    gs_payload.write_bit(1);
    gs_payload.write_bit(1);
    gs_payload.write_sip(gs_properties.bit_pos());
    gs_payload.write_bit_range(gs_properties.data(), 0, gs_properties.bit_pos());
    const bool open_game_state =
        cs.last_outgoing_reliable_chseq.find(23) == cs.last_outgoing_reliable_chseq.end();
    auto gs_bunch = wrap_actor_bunch(gs_payload, 23, 954, true, true);
    auto ps_bunch = wrap_actor_bunch(ps_payload, 21, 954, true, true);
    // The level's WorldDataLayers, opened once per connection like
    // GameState: without it the client activates no data layer and
    // streams nothing of Riverlands or the desert
    // (net/emitters/world_data_layers_emitter.h).
    using aoc::net::WorldDataLayersEmitter;
    std::vector<emit::BunchWriter> data_layer_fragments;
    if (!data_layers_.empty() &&
        !cs.last_outgoing_reliable_chseq.count(WorldDataLayersEmitter::kChannel))
        data_layer_fragments = WorldDataLayersEmitter::build_open(
            data_layers_.instances(aoc::world::DataLayerState::Activated),
            data_layers_.instances(aoc::world::DataLayerState::Loaded),
            WorldDataLayersEmitter::kChannel, aoc::net::NpcEmitter::kFirstChannelSequence);
    // CL439850 component bootstrap, verified in the isolated client.
    // Retain the opt-in switch for other client builds and replay workflows.
    const bool gravity_stat_probe = 1;
    bool owner_info_in_bunch = false;
    emit::BunchWriter pawn_payload;
    if (gravity_stat_probe) {
        const uint64_t stats_guid = allocate_player_block(client_key).base + 19;
        auto stats_export = emit::ExportEntry::asset(stats_guid, "StatsComponent");
        stats_export.outer = std::make_unique<emit::ExportEntry>();
        stats_export.outer->guid.ObjectId = pawn_obj_id;
        stats_export.outer->guid.ServerId = pawn_server_id;
        stats_export.outer->guid.Randomizer = pawn_randomizer;
        std::vector<emit::ExportEntry> stats_exports;
        stats_exports.push_back(std::move(stats_export));
        auto info_export = emit::ExportEntry::asset(
            allocate_player_block(client_key).base + 21, "BaseCharacterInfo");
        info_export.outer = std::make_unique<emit::ExportEntry>();
        info_export.outer->guid.ObjectId = pawn_obj_id;
        info_export.outer->guid.ServerId = pawn_server_id;
        info_export.outer->guid.Randomizer = pawn_randomizer;
        stats_exports.push_back(std::move(info_export));
        if (config_.restore_equipment_at_login) {
            auto appearance_export = emit::ExportEntry::asset(
                emit::CharacterReplicationCodec::appearance_guid({allocate_player_block(client_key).base}),
                "Character Appearance");
            appearance_export.outer = std::make_unique<emit::ExportEntry>();
            appearance_export.outer->guid.ObjectId = pawn_obj_id;
            appearance_export.outer->guid.ServerId = pawn_server_id;
            appearance_export.outer->guid.Randomizer = pawn_randomizer;
            stats_exports.push_back(std::move(appearance_export));
        }
        // Export the existing class component for supported persisted classes.
        if (emit::ClassIdentityCodec::record_guid(character_state.identity.class_name)) {
            auto combat_export = emit::ExportEntry::asset(
                allocate_player_block(client_key).base + 22, "CombatInfo");
            combat_export.outer = std::make_unique<emit::ExportEntry>();
            combat_export.outer->guid.ObjectId = pawn_obj_id;
            combat_export.outer->guid.ServerId = pawn_server_id;
            combat_export.outer->guid.Randomizer = pawn_randomizer;
            stats_exports.push_back(std::move(combat_export));
        }
        {
            // The component that says who rides what: its MountPtr is
            // what makes a spawned mount the character's (docs/mounts.md).
            auto interact_export = emit::ExportEntry::asset(interact_info_guid(client_key), "InteractInfo");
            interact_export.outer = std::make_unique<emit::ExportEntry>();
            interact_export.outer->guid.ObjectId = pawn_obj_id;
            interact_export.outer->guid.ServerId = pawn_server_id;
            interact_export.outer->guid.Randomizer = pawn_randomizer;
            stats_exports.push_back(std::move(interact_export));
        }
        {
            // The ability component: its KnownAbilities array carries the
            // character's abilities (docs/abilities.md).
            auto ability_export = emit::ExportEntry::asset(ability_component_guid(client_key), "AbilityComponent");
            ability_export.outer = std::make_unique<emit::ExportEntry>();
            ability_export.outer->guid.ObjectId = pawn_obj_id;
            ability_export.outer->guid.ServerId = pawn_server_id;
            ability_export.outer->guid.Randomizer = pawn_randomizer;
            stats_exports.push_back(std::move(ability_export));
        }
        {
            // The alignment component: without its Alignments the client
            // has no relationship to anyone, draws every nameplate
            // friendly and refuses to attack (docs/abilities.md).
            auto alignment_export = emit::ExportEntry::asset(alignment_component_guid(client_key),
                                                            "AlignmentComponent");
            alignment_export.outer = std::make_unique<emit::ExportEntry>();
            alignment_export.outer->guid.ObjectId = pawn_obj_id;
            alignment_export.outer->guid.ServerId = pawn_server_id;
            alignment_export.outer->guid.Randomizer = pawn_randomizer;
            stats_exports.push_back(std::move(alignment_export));
        }
        if (config_.restore_equipment_at_login) {
            // OwnerInfo carries the resource container references (docs/resource-bag-wire.md).
            auto owner_export = emit::ExportEntry::asset(owner_info_guid(client_key), "OwnerInfo");
            owner_export.outer = std::make_unique<emit::ExportEntry>();
            owner_export.outer->guid.ObjectId = pawn_obj_id;
            owner_export.outer->guid.ServerId = pawn_server_id;
            owner_export.outer->guid.Randomizer = pawn_randomizer;
            stats_exports.push_back(std::move(owner_export));
            owner_info_in_bunch = true;
        }
        emit::PackageMapExporter::write_export_section(pawn_payload, stats_exports);
    }
    pawn_payload.write_bit_range(pawn_state.data(), 0, pawn_state.bit_pos());
    if (gravity_stat_probe) {
        // The ClientRestart bunch has to stay under the 8192-bit bunch cap:
        // the initial state carries the vitals and attributes only; the
        // complete stat array follows reliably once the client is in the world.
        const auto components = emit::CharacterReplicationCodec::pawn_components(
            initial_pawn_state(character_state), {allocate_player_block(client_key).base}, 1);
        pawn_payload.write_bit_range(components.data(), 0, components.bit_pos());
        if (!character_state.ranged_weapon_declared && emit::ClassIdentityCodec::record_guid(character_state.identity.class_name)) {
            const auto class_component = emit::ClassIdentityCodec::component(
                character_state.identity, allocate_player_block(client_key).base + 22);
            pawn_payload.write_bit_range(class_component.data(), 0, class_component.bit_pos());
        }
    }
    auto pawn_state_bunch = wrap_actor_bunch(
        pawn_payload, 19, pawn_sequence, false, gravity_stat_probe);
    const size_t total_bdb = exports.bit_pos() + pc_state.bit_pos() + 2
        + sip_bit_count(fields.bit_pos()) + fields.bit_pos();
    spdlog::info("[PAWN] ClientSetHUD then ClientRestart: exports={} bits, RPCs={} bits",
                 exports.bit_pos(), fields.bit_pos());

    uint8_t bunch_buf[1024] = {};
    size_t bb = 0;
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb, 0, 1); // control
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb, 0, 1); // paused
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb, 1, 1); // reliable
    ue5::write_sip(bunch_buf, sizeof(bunch_buf), bb, 3); // PlayerController
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb, 1, 1); // PME
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb, 0, 2); // MBG/partial
    const uint32_t this_chseq = this_chseq_value;
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb, this_chseq & 0x3ff, 10);
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb, 1, 1); // hardcoded FName
    ue5::write_sip(bunch_buf, sizeof(bunch_buf), bb, 102); // Actor
    ue5::write_bunch_data_bits(bunch_buf, sizeof(bunch_buf), bb, static_cast<uint32_t>(total_bdb));
    auto append_bits = [&](const emit::BunchWriter& source) {
        for (size_t i = 0; i < source.bit_pos(); ++i)
            ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb,
                             (source.data()[i / 8] >> (i % 8)) & 1, 1);
    };
    append_bits(exports);
    append_bits(pc_state);
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb, 0, 1); // HasRepLayout
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb, 1, 1); // IsActor
    ue5::write_sip(bunch_buf, sizeof(bunch_buf), bb, fields.bit_pos());
    append_bits(fields);

    const size_t bunch_bits = bb;

    // Each complete bunch gets its own packet. The combined bootstrap
    // grew to 1041 bytes when GUID fields were added, exceeding both the
    // old 1024-byte stack buffer and the client's accepted packet size.
    // Preserve PS -> Pawn -> possession/HUD -> BeginPlay ordering.
    emit::BunchWriter controller_bunch;
    controller_bunch.write_bit_range(bunch_buf, 0, bunch_bits);
    // AOC_CERT_OVERRIDE (game_server_gathering.inl) raises an overridden
    // profession's replicated XP to its tier's floor here, same as the
    // certification tier itself is raised below -- unset, this is a
    // no-op and field 2 goes out byte-identical to before the switch
    // existed.
    apply_leveling_experience_overrides(character_state);
    // Under the fixed ids the heartbeat's updates use (artisan_xp.inl,
    // docs/crafting.md C4), so no item changes its id afterwards.
    const auto xp_payload = emit::ExperienceReplicationCodec::component(
        emit::CharacterReplicationCodec::experience_items(character_state, experience_ids(), true), xp_block.base + 23, 1);
    auto xp_bunch = wrap_actor_bunch(xp_payload, 3,
        (this_chseq + 1) & 0x3ff, false, false);
    // No skill points are sent. Retail never replicates the leveling
    // component's `SkillPointFastMap` (field 3) for a player: the client
    // counts a character's points itself, per skill point type, from the
    // level data it holds, and a count keyed by the leveling type broke
    // that count (docs/experience-progress.md, "Retail sends no skill
    // points").
    //
    // Certifications, field 5 of the same component, in the next bunch
    // after the experience one (no skill points go between, above).
    // Every profession at the tier the character holds (Novice unless
    // promoted, player.character_certifications) -- or, under the
    // test-only AOC_CERT_OVERRIDE switch
    // (effective_certification(), game_server_gathering.inl), a higher
    // one -- without this the client refuses a harvest with "Requires
    // Novice Lumberjacking Certification" (docs/gathering-wire.md
    // "Certification gate"), and a starter crate's recipe, which asks
    // for Lumber Milling at Novice, cannot be crafted (docs/trading.md,
    // "M6 as built"). This one block is develop's (44cba531); playtest's
    // port of it (9e92ffa3) is gone, so the map goes out once. A missing
    // catalog leaves professions() empty, in which case the component
    // throws on an empty item list; guard it the same way the design
    // data is allowed to be absent everywhere else in this function.
    if (config_.native_mode && !cs.char_id.empty() && !stored_.certifications_restored(cs.char_id)) {
        stored_.retry_restore_certifications(cs.char_id);
    }
    reset_overcap_certifications(cs, character_state);
    const auto& professions = leveling_catalog().professions();
    std::optional<emit::BunchWriter> cert_bunch;
    if (!professions.empty() && leveling_catalog().starting_certification()) {
        const auto cert_payload = emit::ExperienceReplicationCodec::component(
            emit::CharacterReplicationCodec::certification_items(
                professions, [this, &cs](const aoc::world::LevelingType& profession) {
                    return effective_certification(cs.char_id, profession.id);
                }),
            xp_block.base + 23, 1, emit::ExperienceReplicationCodec::kCertificationField);
        cert_bunch = wrap_actor_bunch(cert_payload, 3, (this_chseq + 2) & 0x3ff, false, false);
    }

    // Each bunch with the channel it is on: 21 PlayerState, 19 pawn,
    // 3 controller (the ClientRestart itself, then experience, then the
    // certifications), 23 GameState, 24 WorldDataLayers.
    std::vector<std::pair<uint32_t, const emit::BunchWriter*>> packets;
    if (open_player_state) packets.push_back({21, &ps_bunch});
    packets.push_back({19, &pawn_state_bunch});
    packets.push_back({3, &controller_bunch});
    packets.push_back({3, &xp_bunch});
    if (cert_bunch) packets.push_back({3, &*cert_bunch});
    if (open_game_state) packets.push_back({23, &gs_bunch});
    for (const auto& fragment : data_layer_fragments)
        packets.push_back({WorldDataLayersEmitter::kChannel, &fragment});
    // Reserve 64 bytes for packet framing, ACK history and termination.
    // Reject an oversized individual bunch before sending any part;
    // splitting one bunch requires the separate partial-bunch protocol.
    for (const auto& [channel, packet] : packets) {
        if (packet->bit_pos() > (1024u - 64u) * 8u) {
            spdlog::error("ClientRestart bunch exceeds packet budget: {} bits", packet->bit_pos());
            return false;
        }
    }
    const uint16_t sent_seq = cs.out_seq;
    bool sent = true;
    // Kept for resending (GameServer::send_kept), since 2026-09-22. They
    // were left out as the bootstrap's, "whose retries are their own" --
    // and there are none: this chain is latched to fire once
    // (`reactive_clientrestart_sent`), and ClientRetryClientRestart is
    // only a name in net_function_table.inc. A lost packet of it left the
    // login without its pawn, or its channel stalled behind the gap. A
    // resend is the same bits under the same channel sequence, and these
    // sequences are used once per connection -- the PlayerState and
    // GameState open at 954 only when no tracker exists yet, the rest
    // continue their trackers -- so the client either drops it as a
    // duplicate or takes it into the gap it left. Not yet seen live
    // (docs/open-defects.md, "A lost packet stalled a channel").
    for (const auto& [channel, packet] : packets) {
        if (!send_kept(cs, addr, client_key, channel, std::span<const emit::BunchWriter>(packet, 1))) {
            sent = false;
            break;
        }
    }
    if (sent > 0) {
        // The map the client now holds is the one sent above under ArrayKey 1: a promotion's or demotion's delta stands
        // on it (certifications.inl).
        if (cert_bunch) cs.certifications.bootstrapped();
        // MemberStatus is addressed to OwnerInfo, so a game master is told
        // only once the client has that component (ClientState::member_status_owed).
        cs.owner_info_exported = owner_info_in_bunch;
        if (owner_info_in_bunch) chat_ignore_.reset_delivery(client_key);
        if (const auto world = character_states_.snapshot(client_key);
            world && world->identity.game_master && !owner_info_in_bunch)
            spdlog::warn("[GM] GM status not sent to {}: this server does not export OwnerInfo, "
                         "which MemberStatus is addressed to (start it with --restore-equipment)",
                         world->identity.name);
        if (gravity_stat_probe && character_states_.snapshot(client_key)) {
            cs.character_replication.initialized(character_state.revision, std::chrono::steady_clock::now());
            // The pawn just opened believes it is alive; a death still
            // standing goes out again (net/character/player_death.h).
            cs.player_death.reset();
            // And it stands where it was opened: a teleport still under
            // way was for the pawn before it (net/emberspring_service.h), and
            // so was the respawn window that asked where to get up; the
            // new pawn's asks again (net/emberspring_service.h). Its PlayerInfo
            // holds no attunement until it is told
            // (net/emberspring_service.h), and any shrine that prompted
            // the old pawn for a home is not this one's to answer for
            // (net/emberspring_service.h).
            cs.teleport.reset();
            cs.phased_out = false;   // the new pawn was never phased out
            // A lock's walk hold owes its release to the pawn that was held
            // (net/character/walk_hold.h); the new one was never held.
            cs.walk_hold = {};
            cs.respawn.reset();
            // Its stats component holds no CrowdControlState until it is
            // sent one, so what the old pawn was last told about its own
            // snare is not this one's to compare against
            // (`publish_character_crowd_control`).
            cs.own_crowd_control_sent = {};
            cs.attunement.reset();
            cs.home_attune_prompt.reset();
            // Nor any mount cosmetic: it is told again what is worn
            // (`tell_mount_cosmetics_at_login`).
            cs.mount_cosmetics_told.reset();
            // Its OwnerInfo holds no wallet until it is sent a whole one
            // (net/character/wallet_replication.h), and a store or a
            // crate sale the old pawn opened is not this one's to buy
            // from or sell to (trading.inl), nor a station's window or
            // craft this one's to finish (crafting_stations.inl).
            cs.wallet.reset();
            cs.reputation.reset();
            cs.known_recipes.reset();
            cs.trader_store.reset();
            cs.vendor_store.reset();
            cs.citizenship_manager.reset();
            crate_sales_.close(client_key);  // crate_sales.inl
            cs.station_window.reset();
            cs.station_craft.reset();
            cs.harbour_craft.reset();
            // Nor a crate drop or pick-up the old pawn began (crate_drop.inl).
            cs.crate_drop.end_pawn();
            // The client now holds the initial array under key 1.
            cs.stat_array_key = 1;
            cs.stat_items_sent.clear();
            cs.stat_items_revision = 0;
            for (const auto& item : emit::CharacterReplicationCodec::stat_items(initial_pawn_state(character_state)))
                cs.stat_items_sent[item.record] = {item.replication_id, item.value};
        }
        if (open_game_state) cs.last_outgoing_reliable_chseq[23] = 954;
        spdlog::info("[GameState] obj={} open={} BeginPlay handles 21,42", gs_obj, open_game_state);
        if (!data_layer_fragments.empty()) {
            spdlog::info("[DataLayers] WorldDataLayers open ch={} to {}: activated {}",
                         WorldDataLayersEmitter::kChannel, client_key,
                         data_layers_.assets(aoc::world::DataLayerState::Activated));
        }
        // The node table as a follow-up on ch23, right after the open:
        // one content block, [0 bHasRepLayout][1 bIsActor][SIP] and then
        // each field record's [field index][SIP][payload]
        // (NodeLevelService::field_block), the shape
        // docs/re-plan/poss/REAL-RECEIVER-FRAMING.md:40-97 derives from
        // the client's content-block header reader. ArrayReplicationKey 1
        // / Base 0: the capture used 230/0 (protocol notes); this
        // server's own rule is a positive key that changes per update.
        // NodeLevelService::send_table (features/nodes/net/node_level_service.h)
        // applies whatever level each node is stored at (Wilderness by
        // default) and adds idx 28/29 for the nodes that qualify.
        // Every open of the GameState carries it, as each of retail's
        // does: a login, a relog (a new session clears ch23's count, so
        // its GameState opens again) and any later reopen. It is the only
        // node table sent (playtest's own send_node_table is gone), and
        // the crate trade needs its PlayerCommodityOnBounty on every node
        // but Open Ocean, or a crate shows no price (docs/trading.md,
        // "Prices and the store").
        if (open_game_state) node_levels_.send_table(cs, addr, client_key);
        // The freehold estates' owners, the GameState's field 25 (EstateIDToOwnerGuid), as a follow-up of its own right
        // behind the node table. Retail's open carries it too, all 244 estates (protocol notes;
        // FreeholdService::send_table, docs/freeholds.md).
        if (open_game_state) freeholds_.send_table(cs, addr, client_key);
        // The live world events, the GameState's field 32 (ReplicatedGlobalQuestCache), behind it: retail's open carries
        // every live global quest (Harbinger Start pkt273); nothing while none is live (dynamic_events.inl).
        if (open_game_state) send_dynamic_event_table(cs, addr, client_key);
        // The character's processing jobs, read once per entry as the node levels are: the heartbeat's orphan check
        // reads only what is loaded, never the store under client_mu_ (ProcessingJobs::enter_world).
        if (open_game_state && plot_actors_) processing_jobs().enter_world(client_key);
        // Which clock this client's sky runs on, and -- on the world
        // clock -- GameTimeScalar after the open, as retail's open carries
        // it (world_time.inl, docs/time-of-day.md).
        if (open_game_state) begin_world_time(cs, addr, client_key);
        if (open_player_state) cs.last_outgoing_reliable_chseq[21] = 954;
        cs.last_outgoing_reliable_chseq[19] = pawn_sequence;
        // The pawn's bunch is the one nearest the budget (initial_pawn_state
        // says what was taken out of it); its size goes in the line. Measured
        // with the Owner: about 7020 bits for a short name once a weapon set
        // is stored (pawn_components then carries a second CombatInfo, about
        // 310 bits), about 7220 at the 32-byte name cap (docs/mounts.md).
        spdlog::info("[PlayerState] obj={} links PC=19 Pawn=21, open={}, pawn-chseq={}; the pawn is owned by "
                     "its controller obj={} (pawn bunch {} of {} bits)",
                     ps_obj, open_player_state, pawn_sequence, pawn_owner.object_id,
                     pawn_state_bunch.bit_pos(), (1024u - 64u) * 8u);
        spdlog::warn("[GameServer] >> ★ NATIVE ClientRestart "
                      "(FULL FIntrepidNetGUID obj={} srv={} rnd={} "
                      "wire_handle={} chSeq={} "
                      "bunch_bits={} packets={} first_seq={})",
                      pawn_obj_id, pawn_server_id, pawn_randomizer,
                      wire_handle, this_chseq,
                      bunch_bits, packets.size(), sent_seq);
        // Phase B.0p4 — flag the idempotent sentinel so the SNLW
        // handler won't fire ANOTHER ClientRestart on the next SNLW
        // retry.  This is crucial because PawnEmitter calls this
        // function directly (right after pkt#78 ships) AND the SNLW
        // detector may also call it later.  Whichever path fires
        // first, the second one short-circuits via this flag.
        cs.reactive_clientrestart_sent = true;
        return true;
    }
    spdlog::warn("[GameServer] send_client_restart_native: send failed");
    return false;
}

bool GameServer::send_pawn_property_native(const std::string& client_key,
                                 const sockaddr_in& addr) {
    std::lock_guard<std::mutex> lk(client_mu_);
    auto it = clients_.find(client_key);
    if (!it) return false;
    if (it->phase < ClientState::CONNECTED) return false;
    ClientState& cs = *it;

    // ── chSeq: exact next-in-sequence on ch=3, mirroring the CR path ──
    // UE5 reliable channels are strictly contiguous; use tracker+1, wrap
    // at 1024 (10-bit), never 0, and advance the tracker after the send.
    uint16_t last_ch3_seen = 0;
    auto trk = cs.last_outgoing_reliable_chseq.find(3);
    if (trk != cs.last_outgoing_reliable_chseq.end()) {
        last_ch3_seen = trk->second;
    }
    const uint16_t candidate = static_cast<uint16_t>((last_ch3_seen + 1u) & 0x3FFu);
    const uint32_t this_chseq_value = candidate;

    // ── Probe knobs (same read_probe_uint/write_probe_uint lambda style
    //    as send_client_restart_native) ──
    auto read_probe_uint = [](const char* path, uint32_t default_val,
                              bool* found = nullptr) -> uint32_t {
        std::FILE* fp = std::fopen(path, "r");
        if (found) *found = (fp != nullptr);
        if (!fp) return default_val;
        uint32_t n = default_val;
        std::fscanf(fp, "%u", &n);
        std::fclose(fp);
        return n;
    };
    auto write_probe_uint = [](const char* path, uint32_t value) {
        std::FILE* fp = std::fopen(path, "w");
        if (!fp) return;
        std::fprintf(fp, "%u\n", value);
        std::fclose(fp);
    };
    bool handle_from_file = false;
    bool max_from_file    = false;
    uint32_t pawn_repindex =                         // AController::Pawn FieldNetIndex
        read_probe_uint("probe_pawn_handle.txt", 73u, &handle_from_file);
    const uint32_t kPawnMaxIndex =                   // 8-bit window (probe-overridable)
        read_probe_uint("probe_pawn_max.txt", 256u, &max_from_file);
    const uint32_t auto_fuzz = read_probe_uint("probe_pawn_autofuzz.txt", 0u);

    // RANKED SDK candidates for the Pawn property (CLASSNETCACHE-TABLE.md
    // §6): 73 = rank-1 Pawn, 71 = rank-2 Pawn, 62 = rank-3 Pawn,
    // 60/74 = PlayerState neighbours under the rank-3/rank-1 shapes.
    static constexpr uint32_t kRankedPawn[] = {
        73u,  // rank-1: AController::Pawn (name-merged props+net-funcs)
        71u,  // rank-2: Pawn under [props alpha][net funcs alpha]
        62u,  // rank-3: Pawn under child-first global layout
        60u,  // rank-3: PlayerState neighbour
        74u,  // rank-1: PlayerState neighbour
    };
    const char* handle_source_dyn = nullptr;
    if (auto_fuzz != 0) {
        const uint32_t wrap = (kPawnMaxIndex > 0) ? kPawnMaxIndex : 1u;
        const uint32_t ranked_n =
            static_cast<uint32_t>(sizeof(kRankedPawn) / sizeof(kRankedPawn[0]));
        uint32_t sweep_idx = read_probe_uint("probe_pawn_sweepidx.txt", 0u);
        uint32_t this_val;
        if (sweep_idx < ranked_n) {
            this_val = kRankedPawn[sweep_idx];
            handle_source_dyn = "autofuzz-ranked";
        } else {
            this_val = (sweep_idx - ranked_n) % wrap;  // linear sweep tail
            handle_source_dyn = "autofuzz-linear";
        }
        pawn_repindex = this_val;
        write_probe_uint("probe_pawn_sweepidx.txt", sweep_idx + 1u);
        write_probe_uint("probe_pawn_handle.txt", this_val);
        spdlog::info("[PAWN-PROP-FUZZ] sweep#{} → repindex={} ({}); next relogin advances",
                     sweep_idx, this_val, handle_source_dyn);
    }

    const char* handle_source = (auto_fuzz != 0)   ? handle_source_dyn
                              : handle_from_file   ? "probe-file"
                                                   : "default";
    spdlog::info("[PAWN] Pawn-property RepIndex={} (SerializeInt max={} -> {} bits) "
                 "handle-source={} max-source={}",
                 pawn_repindex, kPawnMaxIndex,
                 ue5::serialize_int_bit_count(pawn_repindex, kPawnMaxIndex),
                 handle_source, max_from_file ? "probe-file" : "default");

    // ── Pawn NetGUID — IDENTICAL to send_client_restart_native ──
    // The randomizer the CR path uses (aoc::protocol::randomizer_for), so
    // both possession paths reference the SAME 128-bit pawn GUID the
    // client cached via PlayerPawnEmitter::emit_open.
    const uint64_t pawn_obj_id      = allocate_player_block(client_key).pawn;
    const uint32_t pawn_server_id   = 60u;
    const uint32_t pawn_randomizer  = aoc::protocol::randomizer_for(pawn_obj_id);
    spdlog::warn("[PAWN] Pawn-property -> NATIVE minted pawn "
                 "(obj={} srv=60 rnd=0x{:08x})",
                 pawn_obj_id, pawn_randomizer);

    auto sip_bit_count = [](uint32_t v) -> size_t {
        if (v == 0) return 8;
        size_t bits = 0;
        while (v > 0) { bits += 8; v >>= 7; }
        return bits;
    };

    // 128-bit FIntrepidNetGUID property value (4× uint32), same width as
    // the CR path's pawn parameter.
    constexpr size_t pawn_field_bits = 128;

    // Genuine receiver framing — ReadFieldHeaderAndPayload
    // (protocol notes), AoC-custom path:
    //   RepIndex       = SerializeInt(value, max(2,FieldCount))  [vtable+400]
    //   NumPayloadBits = SerializeIntPacked(value)               [vtable+408]
    //   <value>        = NumPayloadBits bits
    const size_t repindex_bits       =
        ue5::serialize_int_bit_count(pawn_repindex, kPawnMaxIndex);
    const size_t numpayload_sip_bits = sip_bit_count(static_cast<uint32_t>(pawn_field_bits));
    const size_t outer_payload_bits  = repindex_bits
                                     + numpayload_sip_bits
                                     + pawn_field_bits;
    const size_t outer_size_varint_bits =
        sip_bit_count(static_cast<uint32_t>(outer_payload_bits));
    const size_t total_bdb = 2 + outer_size_varint_bits + outer_payload_bits;

    // ── Bunch envelope (identical to the CR path) ──
    uint8_t bunch_buf[256] = {};
    size_t bb = 0;
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb, 0, 1); // bControl=0
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb, 0, 1); // bIsRepPaused=0
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb, 1, 1); // bReliable=1
    ue5::write_sip (bunch_buf, sizeof(bunch_buf), bb, 3);    // ChIdx=3 (PC)
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb, 0, 1); // bHasPME=0
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb, 0, 1); // bHasMBG=0
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb, 0, 1); // bPartial=0

    const uint32_t this_chseq = this_chseq_value;
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb,
                    this_chseq & 0x3FF, 10);                 // ChSeq 10-bit
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb, 1, 1); // ChName.bIsHardcoded=1
    ue5::write_sip (bunch_buf, sizeof(bunch_buf), bb, 102);  // EName=102 NAME_Actor
    ue5::write_bunch_data_bits(bunch_buf, sizeof(bunch_buf), bb, static_cast<uint32_t>(total_bdb)); // SerializeInt(8224)

    // ── Content block envelope ──
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb, 0, 1); // bHasRepLayout=0
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb, 1, 1); // bIsActor=1
    ue5::write_sip (bunch_buf, sizeof(bunch_buf), bb,
                    static_cast<uint32_t>(outer_payload_bits));

    // ── Outer payload — Pawn property field record ──
    //   RepIndex = SerializeInt(PawnRepIndex,max) → NumPayloadBits = SIP
    //   → 128-bit FIntrepidNetGUID value.
    ue5::write_serialize_int(bunch_buf, sizeof(bunch_buf), bb,
                             pawn_repindex, kPawnMaxIndex);
    ue5::write_sip (bunch_buf, sizeof(bunch_buf), bb,
                    static_cast<uint32_t>(pawn_field_bits));

    // 128-bit FIntrepidNetGUID (4× uint32 LSB-first), matching client_routine:
    //   ObjectId.lo, ObjectId.hi, ServerId, Randomizer
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb,
                    static_cast<uint32_t>(pawn_obj_id & 0xFFFFFFFFu), 32);
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb,
                    static_cast<uint32_t>((pawn_obj_id >> 32) & 0xFFFFFFFFu), 32);
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb, pawn_server_id, 32);
    ue5::write_bits(bunch_buf, sizeof(bunch_buf), bb, pawn_randomizer, 32);

    const size_t bunch_bits = bb;

    // ── Wrap in UDP packet (identical to the CR path) ──
    uint8_t buf[1024] = {};
    size_t off = 0;
    write_sc_packet_prefix(buf, sizeof(buf), off, cs, /*handshake=*/false);
    ue5::write_bits(buf, sizeof(buf), off, 1,    1);   // hasPktInfo
    ue5::write_bits(buf, sizeof(buf), off, 1023, 10);  // jitter
    ue5::write_bits(buf, sizeof(buf), off, 0,    1);   // hasFrameTime

    ue5::copy_bits(buf, sizeof(buf), off, bunch_buf, 0, bunch_bits);

    // AoC PacketHandler sentinel + standard termination
    ue5::write_bits(buf, sizeof(buf), off, 1, 1);
    size_t pkt_len = ue5::add_termination(buf, sizeof(buf), off);

    const uint16_t sent_seq = cs.out_seq;
    cs.out_seq = (cs.out_seq + 1) & ClientState::SEQ_MASK;

    int sent = send_to_client_impl(buf, pkt_len, addr);
    if (sent > 0) {
        cs.last_outgoing_reliable_chseq[3] = static_cast<uint16_t>(this_chseq_value);
        spdlog::warn("[GameServer] >> ★ NATIVE Pawn-property "
                      "(FULL FIntrepidNetGUID obj={} srv={} rnd={} "
                      "repindex={} chSeq={} "
                      "bunch_bits={} pkt={}B seq={})",
                      pawn_obj_id, pawn_server_id, pawn_randomizer,
                      pawn_repindex, this_chseq,
                      bunch_bits, pkt_len, sent_seq);
        return true;
    }
    spdlog::warn("[GameServer] send_pawn_property_native: send failed");
    return false;
}

