// ============================================================================
//  net/native_connect_sequencer.cpp
//
//  M1.0 implementation — scaffolding only.  The state machine walks
//  AwaitNmtJoin → SendBootstrap (stub) → SendPcOpen (stub) → SendPcProps
//  (stub) → Maintain (stub).  Each stub currently logs a message and
//  advances; M1.1-M1.4 will fill them in with real packet emission.
//
//  What M1.0 proves:
//    * --native flag is plumbed end-to-end through CLI → Config → GameServer
//    * After NMT completes, GameServer hands control to the sequencer
//    * Sequencer runs as a dedicated thread alongside the main UDP loop
//    * Replay thread is NOT started when --native is set
//
//  What M1.0 explicitly does NOT do:
//    * Emit any real game packets.  Client will time out after ~20s of
//      silence — expected and intended for M1.0.
//
//  LAYER:   net / connect-orchestration
//  OWNER:   Path B
//  SESSION: M1.0
// ============================================================================
#include "net/connection/native_connect_sequencer.h"
#include "net/emitters/bootstrap_emitter.h"
#include "net/emitters/pc_emitter.h"
#include "net/emitters/pawn_emitter.h"
#include "net/emitters/world_bootstrap_emitter.h"

#include <spdlog/spdlog.h>

#ifdef _WIN32
#  include <winsock2.h>
#  include <ws2tcpip.h>
#else
#  include <sys/socket.h>
#  include <netinet/in.h>
#  include <arpa/inet.h>
#endif

#include <chrono>
#include <cstring>
#include <thread>

namespace aoc { namespace net {

static_assert(sizeof(sockaddr_in) <= 32, "client_addr_storage too small");

NativeConnectSequencer::NativeConnectSequencer(IGameServerHost& host,
                                                std::string client_key,
                                                sockaddr_in client_addr)
    : host_(host)
    , client_key_(std::move(client_key))
{
    std::memcpy(client_addr_storage_, &client_addr, sizeof(client_addr));
}

// The ticked mode's bootstrap: the walk and where it stands, kept across tick() calls.
struct NativeConnectSequencer::Bootstrap {
    Bootstrap(IGameServerHost& host, const std::string& client_key) : emitter(host, client_key) {}
    WorldBootstrapEmitter emitter;
    WorldBootstrapEmitter::Cursor cursor;
};

NativeConnectSequencer::~NativeConnectSequencer() {
    stop();
}

void NativeConnectSequencer::start_ticked() {
    if (running_.exchange(true)) {
        spdlog::warn("[NativeConnectSequencer] start_ticked() called twice — ignoring");
        return;
    }
    ticked_ = true;
    state_.store(NativeConnectState::AwaitNmtJoin);
    spdlog::warn("[NativeConnectSequencer] {} — native connect, ticked by the combat thread", client_key_);
}

void NativeConnectSequencer::tick(std::chrono::steady_clock::time_point now) {
    if (!ticked_ || finished_.load()) return;
    if (!running_.load()) {
        finished_.store(true);
        return;
    }
    const sockaddr_in* addr = reinterpret_cast<const sockaddr_in*>(client_addr_storage_);
    switch (state_.load()) {
    case NativeConnectState::AwaitNmtJoin: {
        // do_await_nmt_join's loop, one turn per call: until the client has
        // loaded its map, a keepalive every 500 ms so its NetConnection does
        // not time out; at 120 s, on regardless.
        if (wait_started_ == std::chrono::steady_clock::time_point{}) {
            wait_started_ = now;
            spdlog::warn("[NativeConnectSequencer] {} AwaitNmtJoin — waiting for the client's LoadMap", client_key_);
        }
        if (host_.has_client_finished_map_load(client_key_)) {
            spdlog::warn("[NativeConnectSequencer] ★ {} LoadMap complete — AwaitNmtJoin → SendBootstrap", client_key_);
            state_.store(NativeConnectState::SendBootstrap);
            break;
        }
        if (now >= next_keepalive_) {
            if (!host_.send_keepalive_for(client_key_, *addr)) {
                spdlog::warn("[NativeConnectSequencer] client {} disconnected during map-load wait — aborting",
                             client_key_);
                state_.store(NativeConnectState::Error);
                break;
            }
            next_keepalive_ = now + std::chrono::milliseconds(500);
            if ((++await_keepalives_ % 10) == 0)
                spdlog::info("[NativeConnectSequencer] {} still waiting for LoadMap ({}s elapsed)...", client_key_,
                             std::chrono::duration_cast<std::chrono::seconds>(now - wait_started_).count());
        }
        if (now - wait_started_ >= std::chrono::seconds(120)) {
            spdlog::warn("[NativeConnectSequencer] {} map-load wait timeout (120s) — advancing anyway", client_key_);
            state_.store(NativeConnectState::SendBootstrap);
        }
        break;
    }
    case NativeConnectState::SendBootstrap:
        if (!bootstrap_) bootstrap_ = std::make_unique<Bootstrap>(host_, client_key_);
        if (bootstrap_->emitter.emit_due(*addr, kDefaultBootstrapPlan, bootstrap_->cursor, now)) {
            bootstrap_.reset();
            spdlog::info("[NativeConnectSequencer] {} SendBootstrap → Maintain", client_key_);
            state_.store(NativeConnectState::Maintain);
            next_heartbeat_ = now;
        }
        break;
    case NativeConnectState::Maintain:
        // do_maintain's heartbeat: every 200 ms (every second 100 ms tick of the thread's loop), on this connection's own
        // phase. The next one is 200 ms after the one due, not after the pass that ran it: from the pass, two connections
        // whose heartbeats once fell in the same pass shared it from then on, a long pass merged more of them, and their
        // upkeep (send_keepalive_for: the stats, buffs and the rest of connection_upkeep_locked) piled into a few passes
        // of over 12 ms each (live server, 2026-11-03: 4.2 ms of upkeep in those, 0.03 ms in the rest). Missed ones are
        // skipped, not sent in a burst.
        if (now < next_heartbeat_) break;
        do next_heartbeat_ += std::chrono::milliseconds(200);
        while (next_heartbeat_ <= now);
        if (host_.send_keepalive_for(client_key_, *addr)) {
            ++maintain_keepalives_;
        } else {
            spdlog::info("[NativeConnectSequencer] client {} disconnected (send_keepalive_for returned false) — done",
                         client_key_);
            state_.store(NativeConnectState::Done);
            break;
        }
        if ((++maintain_ticks_ % 50) == 0)
            spdlog::info("[NativeConnectSequencer] {} Maintain tick {} (keepalives sent: {}) — connection alive",
                         client_key_, maintain_ticks_, maintain_keepalives_);
        break;
    case NativeConnectState::SendPcOpen:
    case NativeConnectState::SendPcProps:
    case NativeConnectState::SendPawn:
        // Unreachable since Road A, as in run(): the plan walk opens the PC and the pawn.
        state_.store(NativeConnectState::Maintain);
        break;
    case NativeConnectState::Idle:
    case NativeConnectState::Done:
    case NativeConnectState::Error:
        break;
    }
    const auto state = state_.load();
    if (state == NativeConnectState::Done || state == NativeConnectState::Error || state == NativeConnectState::Idle) {
        running_.store(false);
        finished_.store(true);
    }
}

std::chrono::steady_clock::time_point NativeConnectSequencer::next_tick_due() const noexcept {
    using TimePoint = std::chrono::steady_clock::time_point;
    if (!ticked_ || finished_.load()) return TimePoint::max();
    if (!running_.load()) return TimePoint::min();
    switch (state_.load()) {
    case NativeConnectState::Maintain:
        return next_heartbeat_;
    case NativeConnectState::AwaitNmtJoin:
        if (wait_started_ == TimePoint{}) return TimePoint::min();
        return std::min(next_keepalive_, wait_started_ + std::chrono::seconds(120));
    case NativeConnectState::SendBootstrap:
    case NativeConnectState::SendPcOpen:
    case NativeConnectState::SendPcProps:
    case NativeConnectState::SendPawn:
        return TimePoint::min();
    case NativeConnectState::Idle:
    case NativeConnectState::Done:
    case NativeConnectState::Error:
        return TimePoint::max();
    }
    return TimePoint::max();
}

void NativeConnectSequencer::start() {
    if (running_.exchange(true)) {
        spdlog::warn("[NativeConnectSequencer] start() called twice — ignoring");
        return;
    }
    state_.store(NativeConnectState::AwaitNmtJoin);
    thread_ = std::thread([this] { run(); });
}

void NativeConnectSequencer::stop() {
    running_.store(false);
    if (thread_.joinable()) thread_.join();
}

void NativeConnectSequencer::run() {
    spdlog::warn("[NativeConnectSequencer] ════════════════════════════════════");
    spdlog::warn("[NativeConnectSequencer]   Path B — AUTHORITATIVE SERVER MODE");
    spdlog::warn("[NativeConnectSequencer]   client_key = {}", client_key_);
    spdlog::warn("[NativeConnectSequencer]   custom_name = {}",
                 host_.custom_name().empty() ? "<empty>" : host_.custom_name());
    spdlog::warn("[NativeConnectSequencer] ════════════════════════════════════");

    // Walk the state machine.  Each handler either sets state_ to the next
    // state and returns, or sets state_ to Error and returns.  A short
    // delay per loop lets us coexist cleanly with the main UDP loop.
    while (running_.load()) {
        const auto s = state_.load();
        switch (s) {
        case NativeConnectState::Idle:
            // Shouldn't happen in run() — start() moves us to AwaitNmtJoin
            spdlog::error("[NativeConnectSequencer] Idle state in run() — aborting");
            state_.store(NativeConnectState::Error);
            break;

        case NativeConnectState::AwaitNmtJoin:
            do_await_nmt_join();
            break;

        case NativeConnectState::SendBootstrap:
            do_send_bootstrap();
            break;

        case NativeConnectState::SendPcOpen:
            do_send_pc_open();
            break;

        case NativeConnectState::SendPcProps:
            do_send_pc_props();
            break;

        case NativeConnectState::SendPawn:
            do_send_pawn();
            break;

        case NativeConnectState::Maintain:
            do_maintain();
            break;

        case NativeConnectState::Done:
        case NativeConnectState::Error:
            // Terminal — exit the loop
            running_.store(false);
            break;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    spdlog::warn("[NativeConnectSequencer] thread exiting (final state = {})",
                 static_cast<int>(state_.load()));
    finished_.store(true);
}

// ── State handlers ────────────────────────────────────────────────────────

void NativeConnectSequencer::do_await_nmt_join() {
    // M1.4.d — Fix #36 equivalent.  NMT is done by the time start() was
    // called, BUT the client's game thread hasn't finished LoadMap() yet.
    // We must wait for the "map loaded" signal (client sending any
    // non-NMT bunch post-NMT) before emitting world data.  Otherwise PC
    // ActorOpen is dropped while the client is still loading the level
    // and the player spawns in an empty-world limbo state.
    //
    // Pattern matches replay_loop's Fix #36 (game_server.h line ~3936).
    //
    // The main Maintain loop's keepalives aren't running yet (we're
    // pre-Maintain), so we emit our own keepalives while waiting so the
    // client's NetConnection doesn't time out during a long LoadMap.
    // (LoadMap on Verra_World_Master takes 10-30 s on typical hardware.)
    spdlog::warn("[NativeConnectSequencer] AwaitNmtJoin — waiting for "
                 "client to finish LoadMap (Fix #36 equivalent)...");

    const sockaddr_in* addr =
        reinterpret_cast<const sockaddr_in*>(client_addr_storage_);

    constexpr int kLoadWaitTimeoutSec = 120;
    auto wait_start = std::chrono::steady_clock::now();
    int tick = 0;
    while (running_.load() && !host_.has_client_finished_map_load(client_key_)) {
        // Keep the NetConnection alive during LoadMap (same cadence as
        // replay_loop's 500 ms keepalive interval).
        if (!host_.send_keepalive_for(client_key_, *addr)) {
            spdlog::warn("[NativeConnectSequencer] client {} disconnected "
                         "during map-load wait — aborting", client_key_);
            state_.store(NativeConnectState::Error);
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(500));

        // Periodic progress log (every ~5 s)
        if ((++tick % 10) == 0) {
            auto secs = std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::steady_clock::now() - wait_start).count();
            spdlog::info("[NativeConnectSequencer] still waiting for "
                         "LoadMap ({}s elapsed)...", secs);
        }

        // Safety timeout — at 120 s something is clearly wrong with the
        // client, but we still advance rather than hang forever so a
        // running sequencer can be stopped cleanly.
        auto secs = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::steady_clock::now() - wait_start).count();
        if (secs >= kLoadWaitTimeoutSec) {
            spdlog::warn("[NativeConnectSequencer] map-load wait timeout "
                         "({}s) — advancing anyway (client may reject)",
                         kLoadWaitTimeoutSec);
            break;
        }
    }
    if (!running_.load()) {
        state_.store(NativeConnectState::Error);
        return;
    }
    spdlog::warn("[NativeConnectSequencer] ★ LoadMap complete — "
                 "AwaitNmtJoin → SendBootstrap");
    state_.store(NativeConnectState::SendBootstrap);
}

void NativeConnectSequencer::do_send_bootstrap() {
    // Road A — Phase B.0 (2026-04-26).  Single integrated bootstrap pass:
    // WorldBootstrapEmitter walks kDefaultBootstrapPlan, emitting each of
    // the first ~150 packets either natively (BootstrapEmitter / PcEmitter
    // / PawnEmitter) or by splicing the captured bytes from ReplayData.
    //
    // This replaces the previous M1.1-M1.4.b chain
    //   SendBootstrap → SendPcOpen → SendPcProps → SendPawn
    // with a single state.  The chain emitted only 4 essential bunches
    // (opcode-3 + PC + Name + Pawn) and relied on an external replay
    // thread for the world-bootstrap heavy-lifting.  After Road A this
    // is the ONE path that drives the full bootstrap stream — no
    // parallel replay loop required.
    //
    // The plan rows individually identify which packets are Native vs
    // Splice, so the path to retiring the captured bytes entirely is
    // mechanical: build a new native emitter, flip a row, repeat.
    spdlog::info("[NativeConnectSequencer] SendBootstrap — invoking "
                  "WorldBootstrapEmitter (plan size {})",
                  kDefaultBootstrapPlan.size());

    const sockaddr_in* addr =
        reinterpret_cast<const sockaddr_in*>(client_addr_storage_);
    WorldBootstrapEmitter em(host_, client_key_);
    // request_stop() (a reconnect retiring this driver) ends the pass within
    // one pacing step; otherwise the receive thread joins us for the whole plan.
    bool ok = em.emit_all(*addr, kDefaultBootstrapPlan,
                          [this] { return !running_.load(); });
    if (!ok && running_.load()) {
        spdlog::error("[NativeConnectSequencer] WorldBootstrapEmitter failed "
                       "hard — Maintain will still try to keep the connection "
                       "alive");
        // Don't enter Error — let Maintain run so we can observe client
        // behaviour and keepalives prevent a 20s timeout disconnect.
    }
    spdlog::info("[NativeConnectSequencer] SendBootstrap → Maintain");
    state_.store(NativeConnectState::Maintain);
}

void NativeConnectSequencer::do_send_pc_open() {
    // Road A: this state is now an unreachable vestige — WorldBootstrapEmitter
    // handles PC ActorOpen as part of its plan walk.  Kept in the enum/switch
    // so older code paths that drove the state machine externally don't
    // crash; if we somehow land here, treat it as a no-op transition.
    spdlog::warn("[NativeConnectSequencer] do_send_pc_open() called — "
                  "Road A made this unreachable; advancing to Maintain");
    state_.store(NativeConnectState::Maintain);
}

void NativeConnectSequencer::do_send_pc_props() {
    spdlog::warn("[NativeConnectSequencer] do_send_pc_props() called — "
                  "Road A made this unreachable; advancing to Maintain");
    state_.store(NativeConnectState::Maintain);
}

void NativeConnectSequencer::do_send_pawn() {
    spdlog::warn("[NativeConnectSequencer] do_send_pawn() called — "
                  "Road A made this unreachable; advancing to Maintain");
    state_.store(NativeConnectState::Maintain);
}

void NativeConnectSequencer::do_maintain() {
    // M1.3: heartbeat — send a tiny keepalive packet every 200 ms so the
    // client's UE5 NetConnection doesn't time out (default 20 s).  This
    // also carries our current seq/ack as PacketInfo, which advances the
    // client's reliability-window view of the server.
    //
    // Our main loop runs at ~100 ms, so we emit every 2nd tick.  Client
    // ACKs are processed on the main recvfrom path (GameServer::start) and
    // update ClientState.out_ack_seq — we don't need to explicitly handle
    // them here.
    // Per sequencer, not thread_local: each thread has one sequencer, and the ticked mode keeps its own (tick()).
    int& tick_count = maintain_ticks_;
    int& keepalive_count = maintain_keepalives_;
    ++tick_count;

    const sockaddr_in* addr =
        reinterpret_cast<const sockaddr_in*>(client_addr_storage_);

    if ((tick_count % 2) == 0) {
        if (host_.send_keepalive_for(client_key_, *addr)) {
            ++keepalive_count;
        } else {
            spdlog::info("[NativeConnectSequencer] client {} disconnected "
                         "(send_keepalive_for returned false) — exiting",
                         client_key_);
            state_.store(NativeConnectState::Done);
            return;
        }
    }

    // ── PM150 (2026-06-09) — periodic World Partition cell keepalive (~1 Hz) ──
    // Every 10th tick (10 × 100 ms ≈ 1000 ms) re-pin every relevant cell the
    // client has reported via ServerUpdateLevelVisibility, so the GC sweep that
    // fires when the loading screen drops can't unload them.  The host owns the
    // relevant-cell set AND the ch=3 reliable chSeq tracker (each per-cell send
    // uses a live, contiguous chSeq).  drive_streaming_keepalive is a no-op when
    // the keepalive is disabled (probe_streaming_keepalive.txt=0) or the set is
    // empty, so this is cheap until the client actually reports cells.
    // DISABLED (2026-06-09) — realm-timeout root cause.  This 1 Hz re-pin shipped
    // 609 ClientUpdateLevelStreamingStatus bunches on ch=3 RELIABLE in a single
    // session, spanning the FULL 10-bit chSeq window (1..1023).  The retail
    // client streams the WP grid autonomously (POSSESSION-RESOLUTION §4) and does
    // NOT ack this server-driven status flood, so the outgoing-reliable buffer
    // fills and the game-UDP NetConnection drops minutes after the loading screen
    // drops — surfacing as "Connection to the Realm timed out".  The spawn cell
    // is already made-visible by the one-shot CALV; the continuous re-pin is
    // redundant and harmful.  (If post-drop GC unloads cells, re-introduce a
    // LOW-frequency, UNRELIABLE re-pin instead — tracked in the realm-fix batch.)
    // if ((tick_count % 10) == 0) {
    //     host_.drive_streaming_keepalive(client_key_, *addr);
    // }

    // Summary log every ~10 s (100 ticks × 100 ms)
    if ((tick_count % 100) == 0) {
        spdlog::info("[NativeConnectSequencer] Maintain tick {} "
                     "(keepalives sent: {}) — connection alive",
                     tick_count, keepalive_count);
    }
}

}} // namespace aoc::net
