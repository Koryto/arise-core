#pragma once
// A node's experience (migration 37, node.node_experience), written the way positions are
// (net/character/position_writer.h, docs/persistence.md "Positions"): `add` is a mutex-protected map write, and a thread of
// the store's own sums the grants per node and, every `interval`, stores all of them in ONE statement (unnest into an
// upsert, `xp = least(xp + sum, cap)`) on a connection of its own, with synchronous_commit off. That is safe here because
// node experience is commutative, capped, and cannot turn into an item or a coin. A crash loses at most the last interval
// of it, so a node can come back at a level whose threshold its experience no longer reaches; its percent then clamps to 0
// (NodeExperience::percent) and the next grant carries on. A flush that fails queues its sums again. `stop` (and the
// destructor) store what is left durably.
//
// `set` and `load_all` are synchronous: a game master's level change is rare, and the load is once.
#include "features/nodes/storage/node_experience_repository.h"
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

class NodeExperienceStore final : public aoc::storage::INodeExperienceRepository {
public:
    struct Stats {
        uint64_t nodes_written = 0;  // rows stored
        uint64_t flushes = 0;        // statements that stored at least one row
        uint64_t failures = 0;       // statements that failed (their sums were queued again)
    };

    /// Reads through `reads`; opens a connection of its own to `url` for the writes and starts the thread. Throws what
    /// Database throws for an unreachable one.
    NodeExperienceStore(Database& reads, const std::string& url, std::chrono::milliseconds interval);
    ~NodeExperienceStore() { stop(); }
    NodeExperienceStore(const NodeExperienceStore&) = delete;
    NodeExperienceStore& operator=(const NodeExperienceStore&) = delete;

    std::map<int64_t, int64_t> load_all() override;
    void add(int64_t node, int64_t amount) override;
    void set(int64_t node, int64_t xp) override;

    /// Stores every pending sum in one statement, committed asynchronously (what the interval does). False when the
    /// write failed; the sums are then queued again.
    bool flush() { return flush(false); }

    /// Stops the thread, then stores what is still pending durably (synchronous_commit on). Safe to call twice.
    void stop();

    size_t pending() const;
    Stats stats() const;

private:
    void run();
    bool flush(bool durable);

    Database& reads_;
    Database writes_;
    std::chrono::milliseconds interval_;

    mutable std::mutex queue_mutex_;
    std::map<int64_t, int64_t> pending_;  // node -> experience granted since the last flush

    std::mutex flush_mutex_;  // every write of the store, so `set` is not overtaken by a flush in flight
    std::atomic<uint64_t> written_{0}, flushes_{0}, failures_{0};

    std::mutex wake_mutex_;
    std::condition_variable wake_;
    bool stopping_ = false;
    std::thread thread_;
};

}  // namespace aoc::storage::pg
