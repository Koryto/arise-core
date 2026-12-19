#pragma once
// Writes character positions off the game lock (docs/persistence.md "Positions").
//
// The game thread calls `submit` on every grounded move: a mutex-protected map write, no database. A thread of the
// writer's own swaps the map out every `interval` and stores everything in ONE statement (unnest into an upsert) on a
// connection of its own, with synchronous_commit off: a crash loses at most the last interval of walking, never an
// item or a coin, and those never come through here.
//
// What must not wait for the interval goes through `flush_now(id)`: the logout and teardown of a character, an
// Emberspring teleport, and the read of a position at login. It stores that character's pending entry before it returns.
// Every database write of the writer, the interval's and flush_now's, runs under one mutex, so an entry in flight is
// waited for rather than overtaken by an older one.
//
// The interval's batch commits with synchronous_commit off (a host crash loses up to ~600 ms of it on top of the
// interval). flush_now and the flush at stop() commit with it on, in a transaction of their own: when they return, the
// position is on disk.
#include "net/character/position_queue.h"
#include "storage/postgres/connection.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace aoc::net {

class PositionWriter {
public:
    struct Stats {
        uint64_t written = 0;     // rows stored
        uint64_t flushes = 0;     // statements that stored at least one row
        uint64_t failures = 0;    // statements that failed (their rows were queued again)
    };

    /// Opens a connection of its own to `url` and starts the thread. Throws what Database throws for an unreachable one.
    PositionWriter(const std::string& url, std::chrono::milliseconds interval);
    /// Stops the thread and stores everything still queued (`stop`).
    ~PositionWriter() { stop(); }
    PositionWriter(const PositionWriter&) = delete;
    PositionWriter& operator=(const PositionWriter&) = delete;

    /// The game thread's hand-off; false for a position the store would refuse. O(1), no database.
    bool submit(const std::string& id, const std::string& world, const CharacterPosition& position) {
        return queue_.put(id, world, position);
    }

    /// Stores one character's pending entry (after waiting for a flush in progress) before returning, committed with
    /// synchronous_commit on, so it survives a crash of the database host. True when there was nothing to store or it
    /// is stored; false when the write failed, the entry then stays queued.
    bool flush_now(const std::string& id);

    /// Stores everything pending in one statement, committed asynchronously (what the interval does). False when the
    /// write failed.
    bool flush_all() { return flush_all(false); }

    /// Stops the thread, then stores everything still queued durably (synchronous_commit on). Safe to call twice.
    void stop();

    size_t pending() const { return queue_.size(); }
    Stats stats() const;

private:
    void run();
    bool flush_all(bool durable);
    bool write(QueuedPositions batch, bool durable);  // flush_mutex_ held

    storage::pg::Database database_;
    std::chrono::milliseconds interval_;
    PositionQueue queue_;

    std::mutex flush_mutex_;
    std::atomic<uint64_t> written_{0}, flushes_{0}, failures_{0};

    std::mutex wake_mutex_;
    std::condition_variable wake_;
    bool stopping_ = false;
    std::thread thread_;
};

}  // namespace aoc::net
