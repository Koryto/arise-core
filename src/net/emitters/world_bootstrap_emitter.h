// ============================================================================
//  net/world_bootstrap_emitter.h
//
//  Road A — Phase B.0 (2026-04-26).  Drives the post-NMT world bootstrap
//  flow as a SINGLE actor instead of the legacy hybrid+native split
//  (separate replay thread + native sequencer running in parallel).
//
//  ── Why this exists ──────────────────────────────────────────────────────
//
//  Before this class:
//    - replay_loop sent the first 150 captured packets verbatim
//    - NativeConnectSequencer ran in parallel and ALSO sent native
//      opcode-3 + PC ActorOpen + Pawn ActorOpen
//    - The two paths overlapped: client received DUPLICATE PC + Pawn
//      bunches, one captured-NetGUID and one server-minted-NetGUID
//    - Toggling "what runs natively" required editing both paths
//
//  After this class:
//    - WorldBootstrapEmitter is the SINGLE driver of the bootstrap
//      stream.  It walks an ordered plan; each entry says either
//        "splice captured packet N from ReplayData"
//      or
//        "call native emitter X (PcEmitter, PawnEmitter, ...)"
//      or
//        "skip (sentinel keepalive — our Maintain path covers it)"
//    - Promoting a packet from splice → native is a one-line change:
//      flip one EmissionMode in the plan and add a dispatch case.
//    - The replay thread is no longer needed for native mode.
//      `--replay-max-packets 0` (or omitting --replay) is the default
//      pure-native path; we still load the replay file because the
//      `Splice` plan rows reach into it for captured byte content.
//
//  ── Architecture (mirrors docs/NATIVE-EMISSION-ARCHITECTURE.md) ─────────
//
//      AwaitNmtJoin → SendBootstrap → Maintain
//                          │
//                          ▼
//                ┌─────────────────────────┐
//                │ WorldBootstrapEmitter   │
//                │   walks kDefaultPlan    │
//                │     ↓ for each entry    │
//                │   ┌─────────────────┐   │
//                │   │  EmissionMode   │   │
//                │   │  ─────────────  │   │
//                │   │  Skip           │ ← keepalive; sleep, advance
//                │   │  Splice         │ ← host_.send_captured_packet
//                │   │  NativePc0      │ ← BootstrapEmitter   (pkt#0)
//                │   │  NativePc22     │ ← PcEmitter::emit_open + props
//                │   │  NativePawn78   │ ← PawnEmitter::emit_captured
//                │   └─────────────────┘   │
//                └─────────────────────────┘
//
//  ── Pacing ───────────────────────────────────────────────────────────────
//  Captured session spaced bootstrap packets at ~15 ms.  Sending faster
//  risks overflowing the client's receive buffer (Fix #36 territory).
//  Each plan entry carries a `delay_ms_before` field; we sleep that long
//  before emitting it.  Default: 15 ms.
//
//  LAYER:   net / connect-orchestration
//  OWNER:   Road A
// ============================================================================
#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <memory>
#include <vector>

struct sockaddr_in;

namespace aoc { namespace net {

class IGameServerHost;

/// What to do for each plan entry.
enum class EmissionMode : uint8_t {
    Skip,            ///< Don't emit (sentinel/keepalive).  Maintain covers it.
    Splice,          ///< host_.send_captured_packet(replay_idx)
    NativePc0,       ///< BootstrapEmitter::emit_aoc_opcode_3
    NativePc22,      ///< PcEmitter::emit_open  (also emits Name property update)
    NativePawn78,    ///< PawnEmitter::emit_captured (Guard NPC — still spliced bytes)
    NativePlayerPawn,///< PlayerPawnEmitter::emit_open — PM39 (2026-04-30) Phase 2.
                     ///< Native player Pawn ActorOpen with minted NetGUID.
    NativeNpcs,      ///< NpcEmitter::spawn for every entry of the NPC roster
                     ///< (config/npcs.json, 2026-09-08), unless the bundled world
                     ///< population stands the spawn's own NPCs
                     ///< (IGameServerHost::population_replaces_npc_roster).
                     ///< Captured NPC opens replayed under our own NetGUIDs; see
                     ///< docs/npc-actor-open-format.md.
};

/// One entry in the bootstrap plan.
struct PacketEmissionSpec {
    uint32_t      replay_idx;        ///< For Splice: index into ReplayData
    EmissionMode  mode;
    const char*   description;       ///< For logs: "PC ActorOpen", "ch=85 GUIDExport #1"
    uint32_t      delay_ms_before;   ///< Pacing — sleep this long before emit
};

/// The default plan that reproduces the first ~100 packets of the captured
/// session.  Defined in world_bootstrap_plan.cpp.  The plan is `extern` so
/// tests / future modes can substitute alternative plans.
extern const std::vector<PacketEmissionSpec> kDefaultBootstrapPlan;

/// Drives the bootstrap plan to completion.  Owns no state beyond what
/// the plan dictates; all emission state (chSeq, NetGUID block, etc.)
/// lives in the host's per-client structures.
class WorldBootstrapEmitter {
public:
    WorldBootstrapEmitter(IGameServerHost& host,
                           const std::string& client_key);

    /// Walk the given plan in order, emitting each entry.  Returns true
    /// on full completion; false on first hard failure (e.g. send_to
    /// returned an error).  Soft failures (Splice for a packet not in
    /// loaded ReplayData, NativeBuild for a packet whose schema isn't
    /// ready) log a warning and continue — partial bootstrap is better
    /// than none, and the user-visible test will reveal what's missing.
    ///
    /// `should_stop` (empty = never) is asked before every plan row, after
    /// every pacing wait and before every NPC open. Once it answers true no
    /// further packet is sent: emit_all returns false and does NOT call
    /// host_.on_world_bootstrap_complete, which would fire ClientRestart on
    /// whatever session now owns the client key. A row already being sent is
    /// not interrupted (at most one in flight). The native sequencer passes
    /// its stop request, so a reconnect retires an old pass within one
    /// pacing step instead of after the whole plan.
    using StopCheck = std::function<bool()>;
    bool emit_all(const sockaddr_in& addr,
                   const std::vector<PacketEmissionSpec>& plan,
                   const StopCheck& should_stop = {});

    /// Sleep `ms`, in slices of kStopSlice, returning early once
    /// `should_stop` is true. Returns true when the stop was requested.
    static bool pace(uint32_t ms, const StopCheck& should_stop);

    /// Where a walk without a thread of its own stands (`emit_due`): the
    /// next row, the time its pacing runs out, and for the NPC roster row
    /// the roster and the next placement. Owned by the caller across calls.
    struct RosterWalk;   // world_bootstrap_emitter.cpp
    struct Cursor {
        size_t row = 0;
        bool waiting = false;   // the row's delay is running until `due`
        std::chrono::steady_clock::time_point due{};
        std::shared_ptr<RosterWalk> roster;   // NativeNpcs, from the row's first visit
        size_t emitted = 0;
        bool done = false;
    };

    /// emit_all's walk for the combat thread (the inbound queue on,
    /// net/connection/inbound_queue.h), which drives the connect sequencers
    /// and must never sleep: every row whose pacing has run out by `now` is
    /// sent, and the call returns. A row's `delay_ms_before`, and the
    /// roster's 30 ms between two NPC opens, are due times instead of
    /// sleeps. Returns true once the plan is through, after
    /// host_.on_world_bootstrap_complete, as emit_all does at its end.
    bool emit_due(const sockaddr_in& addr,
                  const std::vector<PacketEmissionSpec>& plan,
                  Cursor& cursor,
                  std::chrono::steady_clock::time_point now);

private:
    static constexpr std::chrono::milliseconds kStopSlice{10};
    static constexpr std::chrono::milliseconds kNpcPace{30};   // one NPC open every ~30 ms, as the capture

    /// The NativeNpcs row for `emit_due`: the roster loaded at the first
    /// call (false: nothing to stand, or it could not be read), then one NPC
    /// open per call. `done` is set once the last placement went.
    bool roster_begin(Cursor& cursor);
    bool roster_next(const sockaddr_in& addr, Cursor& cursor, bool& done);

    bool dispatch_one(const sockaddr_in& addr,
                       const PacketEmissionSpec& spec,
                       const StopCheck& should_stop);

    IGameServerHost& host_;
    std::string client_key_;
};

}} // namespace aoc::net
