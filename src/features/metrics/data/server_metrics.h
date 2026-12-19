// The game server's own counters, read by the /metrics endpoint (features/metrics/net/metrics_endpoint.h).
// Every value is a relaxed atomic written by the thread that owns the thing counted; the scrape thread
// takes no game lock and only loads. Header-only so that aoc_connection (tunnel_io.h) can count without linking.
#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>

#include "features/metrics/data/tick_profile.h"
#include "storage/postgres/wait_ledger.h"

namespace aoc::metrics {

/// The upper bounds of arise_tick_seconds' buckets, seconds: dense round the 8 ms a pass may take at 60 Hz (the 16 ms tick
/// less its rest, kCombatRest), then the long tail a stall leaves. A mean hides the slow pass a player feels; a bucket does not.
inline constexpr std::array<double, 12> kTickBucketsS{0.002, 0.004, 0.006, 0.008, 0.010, 0.012,
                                                      0.016, 0.020, 0.033, 0.050, 0.100, 0.250};

struct ServerMetrics {
    // Gauges: stored by the combat thread each tick.
    std::atomic<uint64_t> players_online{0};   // characters in the world, bots excluded
    std::atomic<uint64_t> connections{0};      // UDP client sessions
    std::atomic<uint64_t> npc_actors{0};       // population_actors_.size(): spawned at startup, not "alive"
    std::atomic<uint64_t> lobby_streams{0};    // bound ICS lobby streams (xclient_service.h)

    // Counters.
    std::atomic<uint64_t> accounts_bound_total{0};
    std::atomic<uint64_t> udp_in_packets{0};
    std::atomic<uint64_t> udp_in_bytes{0};
    std::atomic<uint64_t> udp_out_packets{0};
    std::atomic<uint64_t> udp_out_bytes{0};
    std::atomic<uint64_t> udp_in_queue_dropped{0};   // refused by a full inbound queue (net/connection/inbound_queue.h)
    // Client RPC blocks whose handler threw, caught by dispatch_client_rpcs so the rest of the bunch and the packet ran
    // (net/rpc/rpc_handler_failure.h). Not a [Suspect] event: the failure is the server's, not the player's.
    std::atomic<uint64_t> rpc_handler_failures{0};
    std::atomic<uint64_t> tick_ns_sum{0};   // combat loop iteration time, nanoseconds
    std::atomic<uint64_t> tick_count{0};
    // Passes by the first bound of kTickBucketsS they fit under, not cumulative (the text adds them up); one over every
    // bound is counted in tick_count alone.
    std::array<std::atomic<uint64_t>, kTickBucketsS.size()> tick_bucket{};
    // The same passes' time split by part (`TickPart`, written by `ServerLoad::lap` on every server, live included),
    // nanoseconds: which part a slow tick is slow in.
    std::array<std::atomic<uint64_t>, kTickParts> tick_part_ns{};
    // The share of that which fell in passes longer than a tick (`ServerLoad::kSlowPass`): what the passes that cost a
    // tick are made of, which the totals above average away. Their number is the tick histogram's count over 0.016.
    std::array<std::atomic<uint64_t>, kTickParts> tick_slow_part_ns{};
    // The parts of a pass that threw and were cut short, one per part and pass (`TickStageGuard`,
    // features/metrics/net/tick_stage_guard.h): the rest of the pass ran.
    std::array<std::atomic<uint64_t>, kTickParts> tick_stage_failures{};
    // The game threads' waits on Postgres (storage/postgres/wait_ledger.h): what Stage 2 of docs/net-lock-inventory.md moves away.
    aoc::storage::pg::WaitLedger game_thread_db;
    std::atomic<uint64_t> log_warnings{0};
    std::atomic<uint64_t> log_errors{0};   // err + critical

    std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();

    /// One combat pass that took `ns`: the sum, the count and its bucket.
    void record_tick(uint64_t ns) {
        tick_ns_sum.fetch_add(ns, std::memory_order_relaxed);
        tick_count.fetch_add(1, std::memory_order_relaxed);
        for (size_t i = 0; i < kTickBucketsS.size(); ++i)
            if (ns <= static_cast<uint64_t>(kTickBucketsS[i] * 1e9 + 0.5)) {   // in whole nanoseconds: 8 ms is under 0.008
                tick_bucket[i].fetch_add(1, std::memory_order_relaxed);
                return;
            }
    }
};

inline ServerMetrics g_metrics;

}  // namespace aoc::metrics
