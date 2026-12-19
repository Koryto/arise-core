// ============================================================================
//  net/world_bootstrap_emitter.cpp
//
//  Implementation of the Road A WorldBootstrapEmitter.  See header for
//  architecture rationale.  This file is intentionally short — the
//  per-mode logic delegates to the existing native emitters
//  (BootstrapEmitter / PcEmitter / PawnEmitter) and to the host's
//  send_captured_packet primitive for splice rows.
// ============================================================================
#include "net/emitters/world_bootstrap_emitter.h"
#include "net/connection/native_connect_sequencer.h"   // IGameServerHost
#include "net/emitters/bootstrap_emitter.h"
#include "net/emitters/pc_emitter.h"
#include "net/emitters/pawn_emitter.h"
#include "net/emitters/player_pawn_emitter.h"        // PM39 (2026-04-30) Phase 2
#include "net/npc/npc_spawn_service.h"         // NPC roster and per-client spawn state
#include "net/npc/npc_roster_file.h"
#include "world/npc.h"
#include <nlohmann/json.hpp>
#include <cstdio>
#include <fstream>
#include "net/emitters/player_pawn_splicer.h"         // PM106 (2026-05-04) Phase D Step 2.2
#include "net/emitters/appearance_emitter.h"          // PM103 (2026-05-04) Phase D Step 2
#include "net/emitters/player_state_emitter.h"        // PD3 (2026-05-05) Phase D Step 3

#ifdef _WIN32
#  include <winsock2.h>
#  include <ws2tcpip.h>
#else
#  include <sys/socket.h>
#  include <netinet/in.h>
#endif

#include <spdlog/spdlog.h>

namespace aoc { namespace net {

struct WorldBootstrapEmitter::RosterWalk {
    RosterWalk(IGameServerHost& host, const std::string& client_key, world::NpcRoster loaded)
        : roster(std::move(loaded)), spawns(host, client_key) {}
    world::NpcRoster roster;
    NpcSpawnService spawns;   // the single owner of NPC IDs/channels for this client, as in dispatch_one
    size_t next = 0;
};

bool WorldBootstrapEmitter::roster_begin(Cursor& cursor) {
    // As dispatch_one's NativeNpcs case, which emit_all still takes.
    if (host_.population_replaces_npc_roster()) {
        spdlog::info("[WorldBootstrap] NPC roster not stood: the world population stands the spawn's own NPCs");
        return false;
    }
    try {
        auto loaded = load_npc_roster(host_.npc_roster_path());
        spdlog::info("[WorldBootstrap] NPC roster: {} entries from {}",
                     loaded.roster.placements().size(), loaded.path.string());
        cursor.roster = std::make_shared<RosterWalk>(host_, client_key_, std::move(loaded.roster));
        return true;
    } catch (const std::exception& error) {
        spdlog::error("[WorldBootstrap] {}", error.what());
        return false;
    }
}

bool WorldBootstrapEmitter::roster_next(const sockaddr_in& addr, Cursor& cursor, bool& done) {
    auto& walk = *cursor.roster;
    const auto& placements = walk.roster.placements();
    bool ok = true;
    if (walk.next < placements.size()) {
        const auto result = walk.spawns.spawn(addr, placements[walk.next++]);
        if (!result.succeeded()) {
            ok = false;
            spdlog::error("[WorldBootstrap] NPC '{}' {}: {}", result.id, npc_spawn_status_name(result.status),
                          result.detail);
        }
    }
    done = walk.next >= placements.size();
    return ok;
}

bool WorldBootstrapEmitter::dispatch_one(const sockaddr_in& addr,
                                          const PacketEmissionSpec& spec,
                                          const StopCheck& should_stop)
{
    switch (spec.mode) {
    case EmissionMode::Skip:
        // Sentinel/keepalive — Maintain handles these naturally.
        spdlog::debug("[WorldBootstrap]   [skip] idx={} '{}'",
                      spec.replay_idx, spec.description ? spec.description : "");
        return true;

    case EmissionMode::Splice:
        return host_.send_captured_packet(client_key_, addr, spec.replay_idx);

    case EmissionMode::NativePc0: {
        BootstrapEmitter em(host_, client_key_);
        // For now BootstrapEmitter::emit_all is one call (opcode-3 + the
        // welcome no-op); ideally we'd split it, but it's already minimal.
        return em.emit_all(addr);
    }

    case EmissionMode::NativePc22: {
        // PcEmitter::emit_properties (the initial Name property update this
        // case used to send after emit_open, plus the 15ms inter-bunch gap
        // before it) was deleted — it had been a no-op since PM57 disabled
        // the V2 format it wrote. PlayerNamePrivate now goes out via
        // PlayerStateEmitter::emit_player_name.
        PcEmitter pc(host_, client_key_);
        if (!pc.emit_open(addr)) {
            spdlog::error("[WorldBootstrap] NativePc22: emit_open failed");
            return false;
        }
        return true;
    }

    case EmissionMode::NativePawn78: {
        PawnEmitter pe(host_, client_key_);
        return pe.emit_captured(addr);
    }

    case EmissionMode::NativeNpcs: {
        // The roster doubled world.json's villagers at the spawn, so while the
        // bundled population is up it stands the spawn's NPCs alone. An
        // operator-named roster or population, or no population at all,
        // stands the roster as before (net/npc/npc_roster_rules.h).
        if (host_.population_replaces_npc_roster()) {
            spdlog::info("[WorldBootstrap] NPC roster not stood: the world population stands the spawn's own NPCs");
            return true;
        }
        world::NpcRoster roster;
        try {
            auto loaded = load_npc_roster(host_.npc_roster_path());
            roster = std::move(loaded.roster);
            spdlog::info("[WorldBootstrap] NPC roster: {} entries from {}",
                         roster.placements().size(), loaded.path.string());
        } catch (const std::exception& error) {
            spdlog::error("[WorldBootstrap] {}", error.what());
            return false;
        }
        // The service is the single owner of NPC IDs/channels for this client.
        // Later population, GM and quest callers use the same API instead of
        // creating an emitter and making up a channel themselves.
        NpcSpawnService spawns(host_, client_key_);
        bool all_ok = true;
        for (const auto& placement : roster.placements()) {
            if (should_stop && should_stop()) return false;
            const auto result = spawns.spawn(addr, placement);
            if (!result.succeeded()) {
                all_ok = false;
                spdlog::error("[WorldBootstrap] NPC '{}' {}: {}",
                              result.id, npc_spawn_status_name(result.status),
                              result.detail);
            }
            // Pace like the captured stream: one NPC open every ~30 ms.
            if (pace(30, should_stop)) return false;
        }
        return all_ok;
    }

    case EmissionMode::NativePlayerPawn: {
        // PM39 (2026-04-30) — Path C Phase 2: native player Pawn ActorOpen.
        // Distinct from NativePawn78 above (which spliced a captured Guard
        // NPC).  This emits a fresh Pawn actor on its own channel with a
        // server-minted NetGUID for the connected player.
        PlayerPawnEmitter ppe(host_, client_key_);
        if (!ppe.emit_open(addr)) return false;

        // ── PM106 (2026-05-04) — Phase D Step 2.2: pkt#78 verbatim splice ──
        //
        // Ship the captured pkt#78 (full 3-bunch inner stream, 5160 bits)
        // AFTER our synthetic PlayerPawnEmitter has opened the player Pawn
        // channel.  This registers the captured archetype + level paths in
        // the client's PackageMap and creates a SECOND pawn (NetGUID 54)
        // alongside our minted one (NetGUID 16777218).
        //
        // Goal: validate that the captured pawn appears with a visible
        // mesh (proves AOC mesh assembly works given the right replicated
        // data).  If yes, next step is to either possess the captured pawn
        // OR rewrite the captured Pawn NetGUID to match our minted one.
        //
        // Gated on probe_pkt78_splice.txt (default disabled).  Failure is
        // non-fatal — possession still works via the synthetic path.
        //
        // We send the splice BEFORE the PC.Pawn link below so the splice's
        // ch=0 control message bunch doesn't compete with our PC channel
        // updates that follow.  ch=85 GUIDExport carries the archetype
        // path registration that the synthetic Pawn already emitted, but
        // duplicate registrations are harmless to the client's PackageMap.
        PlayerPawnSplicer pps(host_, client_key_);
        if (!pps.emit_captured_stream(addr)) {
            spdlog::warn("[WorldBootstrap] pkt#78 splice failed "
                         "(non-fatal — synthetic path still active)");
        }

        // ── PM53 (2026-04-30) — Phase C: link PC.Pawn → AcknowledgePossession ──
        //
        // Now that the Pawn actor is registered on the client (RegisterNetGUID
        // confirmed in test logs at line 3999, channel 19 IsDynamic:1), we send
        // a property update on the PC channel telling the client our PC's
        // .Pawn = <our minted Pawn NetGUID>.  Client's OnRep_Pawn then fires
        // AcknowledgePossession() — camera attaches, input routes, player is
        // in-world and controllable.
        //
        // Failure here is non-fatal: Pawn channel is open, just orphaned from
        // the PC.  Log warn and proceed; user will iterate cmd_handle if needed.
        PcEmitter pc(host_, client_key_);
        // DISABLED (2026-06-09) — emit_pawn_link's body is the PM79 ClientRestart
        // PROBE: it ships a wrong-handle (auto-incrementing, last seen 11; the
        // real ClientRestart handle is 31) RPC bunch on ch=3 at chSeq 955, right
        // BEFORE the clean send_client_restart_native CR at 956.  A malformed/
        // mis-dispatched bunch at 955 makes the client reject it, leaving its
        // InReliable[3] stuck at 955 so the CORRECT CR (956) buffers behind it
        // and never runs — silent no-possession.  The clean CR (handle 31, §1
        // field-loop, 128-bit pawn GUID) itself calls SetPawn(NewPawn) +
        // AcknowledgePossession, so the property-path PC.Pawn link is not needed
        // for the RPC trigger.  Removing it keeps the chain clean (954 open,
        // 955 ClientRestart, 956 CALV) so the real CR is processed.
        // (Re-introduce a CLEAN PC.Pawn property update later — needs the PC
        //  RepLayout field index for AController::Pawn, tracked in the batch.)
        // if (!pc.emit_pawn_link(addr)) { ... }
        (void)pc;

        // PM103 (2026-05-04) — Phase D Step 2: appearance seed (Option A test).
        //
        // Fire the AppearanceEmitter AFTER possession completes.  Currently
        // sends a near-no-op bunch (single ForceHideHeldItems=1 property at
        // a placeholder handle).  Goal: prove the property update pipeline
        // reaches CharacterAppearanceComponent end-to-end.  If this bunch
        // is accepted without errors, we have the infrastructure to send
        // real appearance data once we extract the property RepIndices and
        // struct layouts from the captured replay (Phase D Step 2.1).
        //
        // Failure here is non-fatal — possession is already complete.

        // ── PM151 — ClientSetBlockOnAsyncLoading() asset-registry pre-warm ───
        //
        // Fire the stock UE5 param-less `ClientSetBlockOnAsyncLoading()` RPC
        // (ch=3 reliable) IMMEDIATELY BEFORE the appearance bunch so the
        // connection's async-load-flush flag is armed when
        // OnRep_CharacterCustomization arrives — converting the racy async
        // cosmetic-asset load into a synchronous one so AcknowledgePossession
        // survives with real asset IDs.  Ordering matters: the flag must be set
        // FIRST, then the appearance OnRep runs its loads to completion.
        // See docs/re-plan/re-appearance-asset-preload.md §c.
        //
        // Probe-gated DEFAULT-OFF: probe_async_block_emit.txt ABSENT ⇒ OFF, so
        // the current working appearance path is unaffected until intentionally
        // testing the real-ID path.  Set probe_async_block_emit.txt=1 to enable.
        // Handle override via probe_async_block_handle.txt (default 40).
        //
        // The emitter lives on the host (GameServer mirrors
        // emit_level_streaming_status's live-chSeq + lock discipline); the
        // IGameServerHost default is a no-op.  Failure is non-fatal.
        {
            bool async_block_enabled = false;     // ABSENT ⇒ OFF
            if (std::FILE* fp = std::fopen("probe_async_block_emit.txt", "r")) {
                int v = 0;
                std::fscanf(fp, "%d", &v);
                std::fclose(fp);
                async_block_enabled = (v != 0);
            }
            if (async_block_enabled) {
                if (!host_.emit_client_set_block_on_async_loading(client_key_, addr)) {
                    spdlog::warn("[WorldBootstrap] ClientSetBlockOnAsyncLoading "
                                 "emit failed (non-fatal — appearance path "
                                 "still proceeds)");
                }
            } else {
                spdlog::info("[WorldBootstrap] ClientSetBlockOnAsyncLoading "
                              "skipped (probe_async_block_emit.txt absent/0)");
            }
        }

        AppearanceEmitter app(host_, client_key_);
        if (!app.emit_default_seed(addr)) {
            spdlog::warn("[WorldBootstrap] Appearance seed emission failed "
                         "(non-fatal — possession is already established)");
        }

        // Phase D Step 3 (2026-05-05) — PlayerState emission.
        //
        // After possession + appearance, emit the PlayerState ActorOpen
        // carrying real character identity (PlayerName, CharacterArchetype,
        // etc.) so the client's mesh assembler sees who the player is.
        // Probe-gated; default disabled (no-op success).
        //
        // Iter2: ActorOpen on ch=21 chSeq=954 (just channel registration).
        // Iter3: PlayerName property update on ch=21 chSeq=955 immediately
        //        after the open lands.
        PlayerStateEmitter ps(host_, client_key_);
        if (!ps.emit_open(addr)) {
            spdlog::warn("[WorldBootstrap] PlayerState ActorOpen failed "
                         "(non-fatal)");
        }
        if (!ps.emit_player_name(addr)) {
            spdlog::warn("[WorldBootstrap] PlayerName update failed "
                         "(non-fatal)");
        }
        // Iter4: link PC.PlayerState → our minted PS NetGUID so the
        // nameplate widget re-binds to OUR PS (where we sent PlayerName).
        // Reuses pc but only fires when probe_player_state_emit.txt = 1.
        if (!pc.emit_player_state_link(addr)) {
            spdlog::warn("[WorldBootstrap] PC.PlayerState link failed "
                         "(non-fatal)");
        }

        // ── PM147 (2026-05-08) — World Partition cell keepalive ──────────
        //
        // After possession + PS link, send ClientUpdateLevelStreamingStatus
        // to keep World Partition cells alive past the GC sweep that fires
        // when the loading screen drops.  Probe-gated via
        // probe_streaming_keepalive.txt (default off).  See pc_emitter.cpp
        // for the full RE rationale.
        // ── DISABLED (2026-06-09) — chSeq-gap fix ────────────────────────
        // This legacy one-shot emitted ClientUpdateLevelStreamingStatus on ch=3
        // at a HARDCODED chSeq=957 (it assumed the player_state_link at 956 had
        // fired — but player_state_link is probe-gated OFF, so it does not).
        // That left a GAP at 956 in the ch=3 reliable stream: the client's
        // InReliable[3] stuck at 956 and buffered EVERYTHING after it (the 957
        // prime, the CIC, ClientRestart=958, CALV=959) indefinitely — so BOTH
        // possession and WP make-visible silently hung.  The retail client
        // streams the WP grid autonomously (POSSESSION-RESOLUTION §4) and the
        // PM150 Maintain keepalive (emit_level_streaming_status) re-pins cells at
        // ~1 Hz, so this one-shot prime is redundant.  Removing it keeps the ch=3
        // chain contiguous (954 open, 955 pawn-link, 956 ClientRestart, 957 CALV).
        // if (!pc.emit_client_update_level_streaming_status(addr)) {
        //     spdlog::warn("[WorldBootstrap] streaming keepalive failed (non-fatal)");
        // }

        // ── 2026-05-05 — ClientInitializeCharacter() RPC ──────────────
        //
        // After possession (PC.Pawn link via ClientRestart) and PS
        // wiring, fire `ClientInitializeCharacter()` to tell the client
        // to run its local character init (SetRace, SetGender, populate
        // RaceGenderAppearanceId).  Without this, OnRep_CharacterCustomization
        // arrives but the appearance subobject has no race-specific
        // DataTable to look up, so the merge produces nothing.
        //
        // Wire handle 142 — refuted, not merely unconfirmed:
        // game_server_world_entry.inl:245-246 records a live dispatch of 142
        // landing on ClientDebugNpc, exactly what net_function_table.inc:115
        // gives (index 25, 117 + 25 = 142). docs/classnetcache-field-index.md's
        // "ClientInitializeCharacter's FieldNetIndex" section derives 173 for
        // this RPC from the same table (net_function_table.inc:146, index 56,
        // 117 + 56 = 173).  Probe-override via probe_cic_handle.txt; moving
        // the default to 173 is a functional fix out of scope here.
        //
        // Probe knob: probe_cic_emit.txt — set to 0 to disable.
        // DEFAULT FLIPPED TO false (2026-06-09): the CIC shipped an EXTRA ch=3
        // reliable bunch (wire handle 142, refuted per above) right before
        // ClientRestart, contributing to the chSeq pollution that buffered
        // possession.  Keep the bootstrap ch=3 chain minimal until bare
        // possession is confirmed, then re-enable (batch RANK 7).  Re-enable via
        // probe_cic_emit.txt=1 if needed for appearance init -- but move the
        // handle default to 173 first.
        bool cic_enabled = false;
        if (std::FILE* fp = std::fopen("probe_cic_emit.txt", "r")) {
            int v = 1;
            std::fscanf(fp, "%d", &v);
            std::fclose(fp);
            cic_enabled = (v != 0);
        }
        if (cic_enabled) {
            if (!host_.emit_client_initialize_character(client_key_, addr)) {
                spdlog::warn("[WorldBootstrap] ClientInitializeCharacter() "
                             "emit failed (non-fatal)");
            }
        } else {
            spdlog::info("[WorldBootstrap] ClientInitializeCharacter "
                          "skipped (probe_cic_emit.txt=0)");
        }

        return true;
    }
    }

    spdlog::error("[WorldBootstrap] unknown EmissionMode {} for idx {}",
                  static_cast<int>(spec.mode), spec.replay_idx);
    return false;
}

}} // namespace aoc::net
