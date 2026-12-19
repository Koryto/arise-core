#pragma once
// Asynchronous playtime heartbeat writer (migration 81, docs/accounts.md "Playtime").
//
// Moves `player.playtime_touch` writes off the combat thread (which previously called
// `PlaytimeStore::touch` synchronously inside `GameServer::reap_idle_connections` and
// `GameServer::write_departing_position`, stalling the world tick on every database
// roundtrip). Mirrors `PositionWriter` (`net/character/position_writer.h`): opens a
// dedicated single-connection `Database` on a background thread so playtime heartbeats
// never contend with the shared pool or block the game loop.
//
// Coalescing: if the database stalls across multiple heartbeats, newly submitted
// character IDs merge into the pending set instead of growing an unbounded queue.
// Only pure playtime timestamps flow through here — never items or currency.
#include "features/players/storage/playtime_store.h"
#include "storage/postgres/connection.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

namespace aoc::storage::pg {

class PlaytimeWriter {
public:
    /// Delivery callback used by the worker thread; replaceable in tests without Postgres.
    using TouchFn = std::function<void(const std::vector<std::string>&)>;

    /// Cumulative counters since construction (atomic reads, safe from any thread).
    struct Stats {
        uint64_t batches_written = 0;     // non-empty touch calls that succeeded
        uint64_t characters_touched = 0;  // total character IDs delivered across successful batches
        uint64_t failures = 0;            // touch calls that threw (logged, never crashes the server)
    };

    /// Production constructor: opens a dedicated 1-connection pool to `database_url` and starts the worker thread.
    explicit PlaytimeWriter(const std::string& database_url);

    /// Test/custom constructor: delegates each batch to `touch_fn` on the worker thread (no Postgres connection).
    explicit PlaytimeWriter(TouchFn touch_fn);

    /// Stops the worker thread and flushes any remaining pending character IDs before destruction (`stop`).
    ~PlaytimeWriter();

    PlaytimeWriter(const PlaytimeWriter&) = delete;
    PlaytimeWriter& operator=(const PlaytimeWriter&) = delete;
    PlaytimeWriter(PlaytimeWriter&&) = delete;
    PlaytimeWriter& operator=(PlaytimeWriter&&) = delete;

    /// Enqueues a batch of online character IDs for the next background write. Non-blocking; ignores empty IDs.
    void submit(std::vector<std::string> character_ids);

    /// Enqueues a single character ID (e.g., on logout/departure) for the next background write.
    void submit_one(std::string character_id);

    /// Signals the worker thread to drain all remaining pending IDs and join. Safe to call more than once.
    void stop();

    /// Number of unique character IDs currently waiting to be picked up by the worker thread.
    size_t pending() const;

    /// Snapshot of cumulative write statistics.
    Stats stats() const;

private:
    void run();
    void deliver(std::vector<std::string> batch);

    std::unique_ptr<Database> database_;
    std::unique_ptr<PlaytimeStore> store_;
    TouchFn touch_fn_;

    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::unordered_set<std::string> pending_;
    bool stopping_ = false;

    std::atomic<uint64_t> batches_written_{0};
    std::atomic<uint64_t> characters_touched_{0};
    std::atomic<uint64_t> failures_{0};

    std::thread worker_;
};

}  // namespace aoc::storage::pg
