#pragma once
// A guild's progress -- level, XP, skill points, capacity -- written the way positions and node experience are (net/character/position_writer.h,
// features/nodes/storage/node_experience_store.h, docs/persistence.md "Guild progression"): `add` is a mutex-protected map write holding the guild's
// LATEST snapshot, and a thread of the store's own, on a connection of its own, stores every pending guild in ONE statement (unnest into an update) each
// `interval`, with synchronous_commit off. Safe here because progression cannot turn into an item or a coin and a snapshot is one row (level, XP and
// points always agree). A crash loses at most the last interval of it. A flush that fails queues its snapshots again (unless a newer one arrived).
//
// A skill purchase is the players' own spending and is written at once: `save_now` runs the caller's rows in a transaction with the guild's snapshot and
// drops that guild's pending snapshot, so an older one cannot land after it.
#include "features/guilds/data/guild_records.h"
#include "storage/postgres/connection.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <thread>

namespace aoc::storage::pg {

class GuildProgressStore {
public:
    struct Stats {
        uint64_t guilds_written = 0;  // rows stored
        uint64_t flushes = 0;         // statements that stored at least one row
        uint64_t failures = 0;        // statements that failed (their snapshots were queued again)
    };

    /// Opens a connection of its own to `url` for the writes and starts the thread. Throws what Database throws for an unreachable one.
    GuildProgressStore(const std::string& url, std::chrono::milliseconds interval);
    ~GuildProgressStore() { stop(); }
    GuildProgressStore(const GuildProgressStore&) = delete;
    GuildProgressStore& operator=(const GuildProgressStore&) = delete;

    /// The guild's progress as it stands now; replaces its pending snapshot. No database.
    void add(const aoc::guilds::GuildRecord& guild);

    /// The guild's progress and its whole set of purchased skill ranks, in one transaction, synchronously. Drops the guild's pending snapshot.
    /// Throws DatabaseError; nothing is stored then (and the pending snapshot is already dropped, the caller's registry still holds the live value).
    void save_now(const aoc::guilds::GuildRecord& guild);

    /// Stores every pending snapshot in one statement, committed asynchronously (what the interval does). False when the write failed.
    bool flush() { return flush(false); }

    /// Stops the thread, then stores what is still pending durably. Safe to call twice.
    void stop();

    size_t pending() const;
    Stats stats() const;

private:
    struct Snapshot {
        int level = 1;
        int64_t xp = 0;
        int64_t points_guild = 0, points_utility = 0;
        int64_t capacity = 0;
    };
    static Snapshot snapshot_of(const aoc::guilds::GuildRecord& guild);
    void run();
    bool flush(bool durable);

    Database writes_;
    std::chrono::milliseconds interval_;

    mutable std::mutex queue_mutex_;
    std::map<std::string, Snapshot> pending_;  // guild guid (32 hex digits) -> the latest

    std::mutex flush_mutex_;  // every write of the store, so a purchase is not overtaken by a flush in flight
    std::atomic<uint64_t> written_{0}, flushes_{0}, failures_{0};

    std::mutex wake_mutex_;
    std::condition_variable wake_;
    bool stopping_ = false;
    std::thread thread_;
};

}  // namespace aoc::storage::pg
