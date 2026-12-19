// ============================================================================
//  net/native_connect_sequencer.h
//
//  Authoritative-server connect sequencer.  Replaces `replay_thread` when
//  the server runs in --native mode.  Drives the post-NMT handshake flow
//  entirely from server-side state — no captured bytes played verbatim.
//
//  ────────────────────────────────────────────────────────────────────────
//  PROJECT GOAL (Path B — decided 2026-04-24)
//  ────────────────────────────────────────────────────────────────────────
//  "Enter the world without replay, custom character, real-time state,
//   multiplayer capable."
//
//  Replay is acknowledged as a debugging reference.  Going forward the
//  server is the authority for all game state.  Each packet it emits is
//  derived from local data structures, not byte-for-byte copy of captured
//  bytes.
//
//  ────────────────────────────────────────────────────────────────────────
//  MILESTONES
//  ────────────────────────────────────────────────────────────────────────
//  M1.0  Scaffolding (THIS FILE) — sequencer state machine + --native flag.
//        After NMT completes, sequencer logs "native flow would continue"
//        but doesn't yet emit world data.  DONE criterion:
//           server accepts connection, completes NMT, does NOT panic or
//           disconnect the client; client may timeout (expected for M1.0).
//
//  M1.1  World bootstrap — channel-0 control bunches, level reference,
//        GameState, initial NetGUID exports.
//
//  M1.2  PlayerController + PlayerState emission — native, from config.
//        Uses existing ActorBuilder (byte-identical for pkt#22).
//
//  M1.3  Keep-alive + ACK handling — periodic heartbeat, reliability
//        window advance.  Prevents the "client timeout" DONE state
//        from M1.0 becoming permanent.
//
//  M1.4  Movement input — parse ServerMove bunches, update server position,
//        broadcast corrections to client.
//
//  ────────────────────────────────────────────────────────────────────────
//  STATE MACHINE
//  ────────────────────────────────────────────────────────────────────────
//     ┌──────────────────┐  NMT_Join / NMT_GameSpecific fired by dispatcher
//     │  AWAIT_NMT_JOIN  │───────────────────────────────────┐
//     └──────────────────┘                                   │
//                                                             ▼
//     ┌──────────────────┐                          ┌─────────────────┐
//     │   SEND_BOOTSTRAP │  (M1.1 — channel 0, lvl) │  SEND_BOOTSTRAP │
//     │    [M1.0: stub]  │◀─────────────────────────│                 │
//     └──────────────────┘                          └─────────────────┘
//               │ (all bootstrap ACK'd)
//               ▼
//     ┌──────────────────┐
//     │ SEND_PC_OPEN     │  (M1.2 — ActorBuilder for PlayerController)
//     └──────────────────┘
//               │
//               ▼
//     ┌──────────────────┐
//     │ SEND_PC_PROPS    │  (M1.2 — Name, Pawn NetGUID, etc.)
//     └──────────────────┘
//               │
//               ▼
//     ┌──────────────────┐
//     │     MAINTAIN     │  (M1.3 — heartbeat + M1.4 input handling)
//     └──────────────────┘
//
//  LAYER:   net / connect-orchestration
//  OWNER:   Path B (authoritative server)
//  SESSION: M1.0
// ============================================================================
#pragma once

#include "world/appearance.h"
#include <optional>
#include "protocol/net_guid_allocator.h"
#include "net/character/character_position.h"
#include <optional>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>

struct sockaddr_in;

namespace aoc { namespace net {

/// State machine for the native-mode connect flow.
enum class NativeConnectState : uint8_t {
    Idle = 0,            ///< Not started yet (pre-NMT)
    AwaitNmtJoin,        ///< NMT dispatcher should have fired us
    SendBootstrap,       ///< M1.1 — channel 0 control + world refs
    SendPcOpen,          ///< M1.2 — PlayerController ActorOpen
    SendPcProps,         ///< M1.2 — Name, Pawn NetGUID, stats
    SendPawn,            ///< M1.4.b — Pawn ActorOpen (spliced pkt#78)
    Maintain,            ///< M1.3/M1.4 — heartbeat + input handling
    Done,
    Error,
};

/// Forward decl (the sequencer uses GameServer's send primitives via a
/// narrow callback interface; we don't include game_server.h here to avoid
/// circular-include pain).
class IGameServerHost {
public:
    virtual ~IGameServerHost() = default;

    /// Send a raw UDP packet to the connected client.  Returns bytes sent
    /// (>0) or <=0 on error.
    virtual int send_to_client(const uint8_t* buf, size_t n,
                                const sockaddr_in& addr) = 0;

    /// Read-only access to the server's Config — sequencer reads
    /// `custom_name`, character profile, etc.
    virtual const std::string& custom_name() const = 0;

    /// The customization of the character this connection plays, once the
    /// creation blob has been read. The pawn spawn carries it so the client
    /// knows the race while it builds the pawn rather than a moment after
    /// (docs/character-customization-wire.md). Absent by default, so hosts
    /// without character state keep the stream they had.
    virtual std::optional<aoc::world::CharacterCustomization>
    customization_for(const std::string& /*client_key*/) const { return std::nullopt; }

    /// M1.3: emit a keepalive packet for the given client.  This is a
    /// tiny (< 32 B) data-less packet that carries a PacketInfo header
    /// and a termination sentinel — just enough to prevent the client's
    /// UE5 NetConnection from timing out (default 20 s inactivity).
    /// Handles seq/ack advancement internally via the host's ClientState.
    /// Returns true on successful send.
    virtual bool send_keepalive_for(const std::string& client_key,
                                     const sockaddr_in& addr) = 0;

    /// M1.2: wrap a bit-packed bunch payload in a complete UDP packet
    /// (SC packet prefix + PacketInfo + bunch bits + termination) and
    /// send it.  The host handles seq/ack advancement internally.
    ///
    /// `bunch_data` is the raw bit-packed bunch (header + payload) as
    /// produced by e.g. ActorBuilder or BunchWriter; `bunch_bits` is
    /// the number of valid bits.  Returns true on successful send.
    virtual bool send_bunch_packet(const std::string& client_key,
                                    const sockaddr_in& addr,
                                    const uint8_t* bunch_data,
                                    size_t bunch_bits) = 0;

    /// 2026-06-11 — emit a large ActorOpen as a bPartialInitial…bPartialFinal
    /// reliable partial-bunch CHAIN, instead of a single oversized bunch.
    ///
    /// `payload_bits`/`payload_bit_count` are the BunchData ONLY (no bunch
    /// header) — exactly what `ActorBuilder::build_spawn_payload` returns.
    /// The host frames it into two fragments on `channel` exactly like the
    /// retail server's ch=3 PC ActorOpen (chSeq 954 [bOpen+bPartialInitial,
    /// carries exports+ChName] → chSeq 955 [continuation, bPartialFinal]),
    /// splitting the payload at `split_bit`, and ships BOTH fragments in one
    /// UDP packet.  `ch_sequence` is the first fragment's chSeq; the second
    /// fragment uses ch_sequence+1.  `ename_idx` is the open fragment's
    /// hardcoded ChName (102 = NAME_Actor for PC).  `has_exports` sets the
    /// open fragment's bHasPackageMapExports.
    ///
    /// Returns true on successful send.  Default no-op so non-native hosts
    /// (tests, replay) need not implement it.
    virtual bool send_partial_open_chain(const std::string& client_key,
                                         const sockaddr_in& addr,
                                         const uint8_t* payload_bits,
                                         size_t payload_bit_count,
                                         uint32_t channel,
                                         uint32_t ch_sequence,
                                         uint32_t ename_idx,
                                         bool has_exports,
                                         size_t split_bit) {
        (void)client_key; (void)addr; (void)payload_bits;
        (void)payload_bit_count; (void)channel; (void)ch_sequence;
        (void)ename_idx; (void)has_exports; (void)split_bit;
        return false;
    }

    /// M1.4.d — Fix #36 equivalent.  True once the client has signalled
    /// that its game thread has finished `LoadMap()` (i.e. it sent a
    /// post-NMT packet with any bunch bits and no NMT opcodes).  The
    /// sequencer MUST wait for this before emitting world-data bunches
    /// (PC ActorOpen, GameState, etc.).  If we emit earlier, bunches
    /// are dropped while the client's game thread is still loading and
    /// the player spawns underwater at world-origin with an empty
    /// world — exactly the symptom observed in emu-20260424-130202.log.
    /// `client_key` is this sequencer's own key: one driver per connection,
    /// so the flag it reads must be this client's, not any other's.
    virtual bool has_client_finished_map_load(const std::string& client_key) const = 0;

    /// Phase A.1 (2026-04-26) — emit a control-channel (ch=0) reliable
    /// data bunch carrying an arbitrary byte payload (e.g. AoC opcode
    /// bytes).  The host:
    ///   - Builds the bunch header with the client's current
    ///     `reliable_seq` (ch=0, 10-bit ChSeq, hardcoded ChName=255)
    ///   - Appends the caller's payload bytes
    ///   - Wraps in a UDP packet (prefix + PacketInfo + termination)
    ///   - Sends it and advances `reliable_seq`
    /// Returns true on successful send.  This is the foundation for
    /// every ch=0 control opcode we native-emit (opcode-3, etc.).
    virtual bool send_ch0_reliable_payload(const std::string& client_key,
                                            const sockaddr_in& addr,
                                            const uint8_t* payload,
                                            size_t payload_bytes) = 0;

    /// Phase A.3 (2026-04-26) — allocate (or fetch existing) per-client
    /// NetGUID block.  Returns a struct containing minted PC, Pawn, and
    /// PlayerState NetGUIDs (and room for components).  Idempotent: the
    /// first call for a given client_key allocates a fresh block from a
    /// monotonic counter; subsequent calls return the same block.
    ///
    /// Used by PcEmitter/PawnEmitter to replace the captured PC NetGUID
    /// (10341530) with a server-minted GUID in the safe range
    /// (≥0x01000000), so we can incrementally retire the captured
    /// fixtures.  Block layout:
    ///   .player_controller   = base + 0    (PC actor)
    ///   .pawn                = base + 1
    ///   .player_state        = base + 2
    ///   .ability_component   = base + 3
    ///   ...etc up to base + 8
    // A spawned NPC, reported once its ActorOpen is on the wire. The default
    // is empty: only a host that fights NPCs needs to know about them.
    virtual void on_npc_spawned(const std::string& /*roster_id*/,
                                const struct NpcSpawnReceipt& /*receipt*/) {}

    virtual aoc::protocol::PlayerNetGuidBlock allocate_player_block(
        const std::string& client_key) = 0;

    /// The customization JSON of the character THIS connection plays (the one its entry ticket named, read once from the
    /// stored row; features/players/net/character_profile.h). Used by AppearanceEmitter to populate
    /// FCharacterCustomizationSaveData fields with real per-character values instead of zero defaults. Empty when the
    /// connection has no stored character or the blob holds no JSON.
    virtual std::string current_character_customization_json(const std::string& client_key) = 0;

    /// The display name of the character THIS connection plays (e.g. "MaxPayne"), from the same profile. Used by
    /// PlayerStateEmitter to populate PlayerNamePrivate in the PlayerState ActorOpen / property update. Empty when the
    /// connection has no stored character.
    virtual std::string current_character_name(const std::string& client_key) = 0;

    virtual std::string npc_roster_path() const { return {}; }
    /// True when the bundled population stands the spawn's own NPCs, so the roster (config/npcs.json) is not stood.
    virtual bool population_replaces_npc_roster() const { return false; }

    // Optional per-connection grounded checkpoint. Existing hosts retain
    // their configured spawn when persistence is unavailable or disabled.
    virtual std::optional<CharacterPosition> saved_character_position(const std::string&) {
        return std::nullopt;
    }

    /// 2026-05-05 — emit `ClientInitializeCharacter()` RPC (no-param) on
    /// the PC channel.  Still defaults to wire handle 142, but that value is
    /// refuted, not merely unconfirmed: `game_server_world_entry.inl:245-246`
    /// records a live dispatch of 142 landing on `ClientDebugNpc`, exactly
    /// what `src/net/rpc/net_function_table.inc:115` gives (index 25,
    /// `117 + 25 = 142`).  `docs/classnetcache-field-index.md`'s
    /// "ClientInitializeCharacter's FieldNetIndex" section derives 173 for
    /// this RPC from the same table (`net_function_table.inc:146`, index 56,
    /// `117 + 56 = 173`).  Moving the default to 173 is a functional fix out
    /// of scope for this comment; probe-overridable
    /// via `dist/Release/probe_cic_handle.txt`.  Used by
    /// `WorldBootstrapEmitter::emit_all` (post-iter4) to trigger the
    /// client's local `SetRace()`/`SetGender()` flow that populates
    /// `RaceGenderAppearanceId` and unblocks
    /// `OnRep_CharacterCustomization` mesh assembly.
    virtual bool emit_client_initialize_character(
            const std::string& client_key,
            const sockaddr_in& addr) = 0;

    /// PM150 (2026-06-09) — emit ONE ClientUpdateLevelStreamingStatus for
    /// `package_name` on ch=3 reliable, stamping a LIVE contiguous chSeq from
    /// cs.last_outgoing_reliable_chseq[3]+1 and bumping the tracker.  This is
    /// the ONLY correct way to send the keepalive periodically:
    /// send_bunch_packet ships builder bits verbatim and does NOT renumber
    /// chSeq, so a static chSeq would collide / stall the reliable window.
    /// `transaction_id` echoes the client's VisibilityRequestId for the cell
    /// (0 when unknown).  Default no-op so non-native hosts need not implement.
    virtual bool emit_level_streaming_status(const std::string& client_key,
                                             const sockaddr_in& addr,
                                             const std::string& package_name,
                                             uint32_t transaction_id) {
        (void)client_key; (void)addr; (void)package_name; (void)transaction_id;
        return true;
    }

    /// PM151 -- emit ClientSetBlockOnAsyncLoading for the client, so the async
    /// cosmetic-asset load completes before the appearance OnRep (the
    /// WorldBootstrapEmitter calls it ahead of the appearance seed; the probe
    /// gating lives there). Default no-op so non-native hosts need not
    /// implement.
    virtual bool emit_client_set_block_on_async_loading(const std::string& client_key,
                                                        const sockaddr_in& addr) {
        (void)client_key; (void)addr;
        return true;
    }

    /// PM150 (2026-06-09) — periodic refresh: emit a
    /// ClientUpdateLevelStreamingStatus for every cell in
    /// cs.streaming_relevant_cells, each with a live contiguous chSeq.  Called
    /// from NativeConnectSequencer::do_maintain at ~1 Hz.  No-op (returns true)
    /// if the keepalive is disabled or the relevant-cell set is empty.
    /// Default no-op so non-native hosts don't have to implement it.
    virtual bool drive_streaming_keepalive(const std::string& client_key,
                                           const sockaddr_in& addr) {
        (void)client_key; (void)addr;
        return true;
    }

    /// Road A — Phase B.0 (2026-04-26) — splice a captured packet from
    /// loaded ReplayData and send it to the client with our session's
    /// outer header (seq/ack/PacketInfo).  Used by WorldBootstrapEmitter
    /// to splice the ~75 bootstrap packets we don't yet emit natively.
    ///
    /// `replay_idx` is the 0-based index into the loaded replay's packet
    /// vector (e.g. 0 = post-NMT opcode-3, 22 = PC ActorOpen).  Returns
    /// true on successful send.  Returns false if:
    ///   - No replay loaded (--replay was not set)
    ///   - Index out of range
    ///   - Captured packet has bunch_bits == 0 (sentinel keepalive — the
    ///     plan should mark these as Skip, not Splice)
    ///   - Send-to-socket failed
    ///
    /// This is the only packet-emission primitive a "splice mode" entry
    /// needs.  Client sees byte-equivalent content to what the legacy
    /// replay_loop would have sent, so the world loads identically.
    virtual bool send_captured_packet(const std::string& client_key,
                                       const sockaddr_in& addr,
                                       uint32_t replay_idx) = 0;

    /// Road A — Phase B.0 — total number of loaded replay packets
    /// (so the bootstrap plan can iterate without hardcoding the count).
    /// Returns 0 if no replay is loaded.
    virtual uint32_t loaded_replay_packet_count() const = 0;

    /// Road A — Phase B.0f (2026-04-26) — emit native ClientRestart RPC.
    /// Constructs a bunch on the PC's actor channel (ch=3 reliable)
    /// carrying the ClientRestart RPC: function index (varint) + Pawn
    /// NetGUID (128 bits FIntrepidNetGUID).
    ///
    /// Function index hypothesis: APlayerController's RPC table position
    /// for ClientRestart is 26 (filtered by FUNC_Net), with a +5 offset
    /// for reserved system RPCs giving wire index 31 (varint byte 0x3E).
    /// Validated against ServerNotifyLoadedWorld where table pos 62 + 5 =
    /// 67 matches the captured first byte 0x86 (=(67<<1)|0 in AoC SIP).
    ///
    /// Returns true on successful send.  Used by the NMT-DETECT
    /// recognizer to react to ServerNotifyLoadedWorld.
    virtual bool send_client_restart_native(const std::string& client_key,
                                              const sockaddr_in& addr,
                                              uint64_t pawn_obj_id,
                                              uint32_t pawn_server_id,
                                              uint32_t pawn_randomizer) = 0;

    /// Phase B.0e2 (2026-04-27) — called by WorldBootstrapEmitter::emit_all
    /// once it has finished walking the plan.  Lets the host drain any
    /// queued post-bootstrap work — currently used to flush
    /// cs.pending_sulv_acks now that all spliced ch=3 reliable bunches
    /// have shipped (so cs.last_outgoing_reliable_chseq[3] is stable and
    /// our ACK can use the next contiguous chSeq).
    ///
    /// Default no-op so existing hosts that don't need it can skip it.
    virtual void on_world_bootstrap_complete(const std::string& client_key,
                                              const sockaddr_in& addr) {
        (void)client_key; (void)addr;
    }

    // NOTE: richer client-state access (seq counters etc.) intentionally
    // omitted; when a phase needs it, we'll add narrow accessors.
};

class NativeConnectSequencer {
public:
    NativeConnectSequencer(IGameServerHost& host,
                            std::string client_key,
                            sockaddr_in client_addr);
    ~NativeConnectSequencer();

    /// Called by GameServer when NMT_Join or NMT_GameSpecific arrives,
    /// signalling the client is ready to receive world data.  Kicks off
    /// the sequencer thread.
    void start();

    /// Signal the sequencer to wind down (client disconnected / server
    /// shutting down).  Joins the internal thread.
    void stop();

    /// Without a thread of its own: the owner calls tick() instead -- the
    /// combat thread, which handles the datagrams when the inbound queue is
    /// on (net/connection/inbound_queue.h). Until 2026-11 every connection
    /// had a thread here, ~90 live, each taking client_mu_ for its 200 ms
    /// heartbeat against the combat pass and the receive thread.
    void start_ticked();

    /// One step of the state machine at `now` that never waits, for the
    /// ticked mode: a keepalive every 500 ms while the client loads its map,
    /// the bootstrap rows whose pacing has run out
    /// (WorldBootstrapEmitter::emit_due), the heartbeat every 200 ms after.
    /// Called without client_mu_: the host calls take it themselves.
    void tick(std::chrono::steady_clock::time_point now);

    /// Only the signal, without the join: for a caller holding `client_mu_`.
    /// The thread takes that lock for every keepalive (`send_keepalive_for`),
    /// so joining it under the lock can wait forever. The caller keeps the
    /// sequencer alive and lets `stop()` or the destructor join it once the
    /// lock is released.
    void request_stop() {
        running_.store(false);
        if (ticked_) finished_.store(true);   // no thread to end: nothing is left to join
    }

    /// Current state — safe to read from any thread.
    NativeConnectState state() const { return state_.load(); }

    /// Earliest time at which `tick()` has work to perform in ticked mode.
    /// Returns `time_point::min()` when immediate work is pending, or
    /// `time_point::max()` when finished/terminal. Called by `ConnectionDrivers`
    /// on the ticking thread after `tick()` to update `DriverWakeSchedule`.
    std::chrono::steady_clock::time_point next_tick_due() const noexcept;

    /// Whether the thread body has returned, so a join returns at once (`ConnectionDrivers::join_finished`).
    bool finished() const { return finished_.load(); }

private:
    IGameServerHost& host_;
    std::string client_key_;

    // Storage for sockaddr_in — avoid pulling winsock2.h into the header.
    // The source file casts this to sockaddr_in.
    alignas(16) uint8_t client_addr_storage_[32]{};

    std::thread thread_;
    std::atomic<bool> running_{false};
    std::atomic<NativeConnectState> state_{NativeConnectState::Idle};
    std::atomic<bool> finished_{false};   // set as `run()`'s last statement, or by tick() / request_stop() when ticked

    // The ticked mode's clocks and counters (tick()); the thread's loop keeps its own in run()'s handlers.
    bool ticked_ = false;
    std::chrono::steady_clock::time_point wait_started_{}, next_keepalive_{}, next_heartbeat_{};
    int await_keepalives_ = 0, maintain_ticks_ = 0, maintain_keepalives_ = 0;
    struct Bootstrap;                       // the walk and its cursor (native_connect_sequencer.cpp)
    std::unique_ptr<Bootstrap> bootstrap_;

    void run();  // thread body — walks state machine

    // ── Per-state handlers (stubs in M1.0) ────────────────────────────
    void do_await_nmt_join();
    void do_send_bootstrap();   // M1.1
    void do_send_pc_open();     // M1.2
    void do_send_pc_props();    // M1.2
    void do_send_pawn();        // M1.4.b — spliced Pawn ActorOpen
    void do_maintain();         // M1.3 / M1.4
};

}} // namespace aoc::net
