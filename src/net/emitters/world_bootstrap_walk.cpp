// ============================================================================
//  net/emitters/world_bootstrap_walk.cpp
//
//  The plan walk of WorldBootstrapEmitter: constructor, pacing and emit_all.
//  Split from world_bootstrap_emitter.cpp (which includes game_server.h for
//  dispatch_one) so the walk, and its stop handling, can be linked and
//  tested without the whole server. Depends on IGameServerHost only.
// ============================================================================
#include "net/emitters/world_bootstrap_emitter.h"
#include "net/connection/native_connect_sequencer.h"   // IGameServerHost

#include <spdlog/spdlog.h>

#include <algorithm>
#include <thread>

namespace aoc { namespace net {

WorldBootstrapEmitter::WorldBootstrapEmitter(IGameServerHost& host,
                                              const std::string& client_key)
    : host_(host), client_key_(client_key) {}

bool WorldBootstrapEmitter::pace(uint32_t ms, const StopCheck& should_stop)
{
    auto left = std::chrono::milliseconds(ms);
    while (left.count() > 0) {
        if (should_stop && should_stop()) return true;
        const auto step = std::min(left, kStopSlice);
        std::this_thread::sleep_for(step);
        left -= step;
    }
    return should_stop && should_stop();
}

bool WorldBootstrapEmitter::emit_all(
    const sockaddr_in& addr,
    const std::vector<PacketEmissionSpec>& plan,
    const StopCheck& should_stop)
{
    spdlog::warn("[WorldBootstrap] === begin ({} entries in plan) ===",
                  plan.size());

    const uint32_t loaded_replay = host_.loaded_replay_packet_count();
    if (loaded_replay == 0) {
        spdlog::warn("[WorldBootstrap] WARNING: no replay loaded — Splice "
                      "entries will fail.  Pure-native paths only will run.");
    } else {
        spdlog::warn("[WorldBootstrap] replay holds {} packets", loaded_replay);
    }

    size_t emitted = 0, splice_ok = 0, splice_fail = 0;
    size_t native_ok = 0, native_fail = 0, skipped = 0;

    for (size_t i = 0; i < plan.size(); ++i) {
        const auto& spec = plan[i];

        // A stop (a reconnect retired this pass) sends nothing further: the
        // key now belongs to the new session's ClientState.
        if (should_stop && should_stop()) {
            spdlog::warn("[WorldBootstrap] stop requested before row {}/{} — "
                          "bootstrap abandoned", i, plan.size());
            return false;
        }

        // Pacing — sleep before emit, not after, so consecutive Skips
        // don't accumulate latency for the next real emit.
        if (spec.delay_ms_before > 0 && pace(spec.delay_ms_before, should_stop)) {
            spdlog::warn("[WorldBootstrap] stop requested before row {}/{} — "
                          "bootstrap abandoned", i, plan.size());
            return false;
        }

        const bool ok = dispatch_one(addr, spec, should_stop);
        switch (spec.mode) {
        case EmissionMode::Skip:
            ++skipped; break;
        case EmissionMode::Splice:
            (ok ? ++splice_ok : ++splice_fail); break;
        case EmissionMode::NativePc0:
        case EmissionMode::NativePc22:
        case EmissionMode::NativePawn78:
        case EmissionMode::NativePlayerPawn:
        case EmissionMode::NativeNpcs:
            (ok ? ++native_ok : ++native_fail); break;
        }
        if (ok) ++emitted;

        // Periodic progress log (every 25 entries to avoid spam)
        if ((i + 1) % 25 == 0) {
            spdlog::info("[WorldBootstrap] progress {}/{} (splice {}/{}, "
                          "native {}/{}, skipped {})",
                          i + 1, plan.size(),
                          splice_ok, splice_ok + splice_fail,
                          native_ok, native_ok + native_fail, skipped);
        }
    }

    // The last row may have been cut short by the stop (NPC loop): the pass
    // is not complete, and on_world_bootstrap_complete would fire
    // ClientRestart on the new session.
    if (should_stop && should_stop()) {
        spdlog::warn("[WorldBootstrap] stop requested — bootstrap abandoned");
        return false;
    }

    spdlog::warn("[WorldBootstrap] === complete: emitted={} splice={}/{} "
                  "native={}/{} skipped={} ===",
                  emitted, splice_ok, splice_ok + splice_fail,
                  native_ok, native_ok + native_fail, skipped);

    // Phase B.0e2 (2026-04-27) — let the host drain any post-bootstrap work
    // (e.g., queued SULV ACKs that were deferred to avoid colliding with
    // mid-splice captured chSeq values).  Default impl is a no-op.
    host_.on_world_bootstrap_complete(client_key_, addr);

    return true;  // Soft errors don't abort the whole bootstrap
}

bool WorldBootstrapEmitter::emit_due(const sockaddr_in& addr,
                                     const std::vector<PacketEmissionSpec>& plan,
                                     Cursor& cursor,
                                     std::chrono::steady_clock::time_point now)
{
    if (cursor.done) return true;
    if (cursor.row == 0 && !cursor.waiting)
        spdlog::warn("[WorldBootstrap] === begin ({} entries in plan, paced by the combat thread) ===", plan.size());
    while (cursor.row < plan.size()) {
        const auto& spec = plan[cursor.row];
        // Pacing as emit_all's: the delay runs from the moment the row is
        // reached, which is when the previous one was sent.
        if (!cursor.waiting) {
            cursor.waiting = true;
            cursor.due = now + std::chrono::milliseconds(spec.delay_ms_before);
        }
        if (now < cursor.due) return false;
        if (spec.mode == EmissionMode::NativeNpcs) {
            if (cursor.roster || roster_begin(cursor)) {
                bool npcs_done = false;
                roster_next(addr, cursor, npcs_done);
                if (!npcs_done) {
                    cursor.due = now + kNpcPace;
                    return false;
                }
                cursor.roster.reset();
            }
            ++cursor.emitted;
        } else if (dispatch_one(addr, spec, {})) {
            ++cursor.emitted;
        }
        cursor.waiting = false;
        ++cursor.row;
    }
    spdlog::warn("[WorldBootstrap] === complete: emitted={} of {} ===", cursor.emitted, plan.size());
    host_.on_world_bootstrap_complete(client_key_, addr);
    cursor.done = true;
    return true;
}

}} // namespace aoc::net
