// MarketplaceWorker: the one background thread the settlement marketplace's database work runs on, so no read or write
// of the market waits on the game thread (docs/marketplace.md "Storage", docs/persistence.md).
// Shape copied from GatherableSpawnService (net/gathering/gatherable_spawns.h): step() runs one unit of work on the caller's
// thread, so a unit test never starts the thread; drain() hands the results back on the game thread.
//
// A job's body runs on the worker and returns a continuation; drain() runs the continuations, in order, on the thread that
// calls it. Nothing here touches a socket, the world or the clock.
#pragma once

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace aoc::marketplace {

class MarketplaceWorker {
public:
    /// Runs on the game thread inside drain().
    using Continuation = std::function<void()>;
    /// Runs on the worker (or, with step(), the caller) and returns what the game thread does with the result.
    using Body = std::function<Continuation()>;

    /// Queued reads allowed and queued jobs of both kinds allowed. OUR CHOICE (docs/marketplace.md:184): a full queue answers a read an
    /// empty window and a write SERVICE_MAINTENANCE, so a worker stuck on a dead database costs memory for 512 jobs at most.
    static constexpr size_t kMaxQueuedReads = 256;
    static constexpr size_t kMaxQueuedJobs = 512;

    struct Job {
        std::string name;  // for the log
        bool is_write = false;
        Body run;
        /// Used instead of `run` when the worker is stopped with the job still queued, and as the failure path when
        /// `run` throws. Returns its continuation like `run`. May be empty (then nothing is answered).
        Body refused;
    };

    MarketplaceWorker() = default;
    ~MarketplaceWorker();
    MarketplaceWorker(const MarketplaceWorker&) = delete;
    MarketplaceWorker& operator=(const MarketplaceWorker&) = delete;

    /// Queues `job`. False, and nothing run or kept, when the worker is stopping, a read finds the reads full, or any job finds
    /// the total full (a write is refused only by the total).
    bool post(Job job);

    /// Runs the oldest queued job on the calling thread and queues its continuation. False when nothing was queued.
    /// A body that throws is logged and its `refused` path stands in; the next step works.
    bool step();

    /// Runs the queued continuations on the calling thread, oldest first; returns how many. A throwing one is logged.
    size_t drain();

    /// Starts the thread; no-op while it runs. Usable again after stop().
    void start();
    /// Finishes the running job, answers every queued job through its `refused` path (logged), joins. Idempotent. The
    /// continuations wait for drain().
    void stop();

private:
    void loop();
    void run_job(Job& job);
    void refuse_job(Job& job, const char* why);
    void push_reply(Continuation reply);

    mutable std::mutex mu_;
    std::condition_variable cv_;
    std::deque<Job> jobs_;
    size_t queued_reads_ = 0;
    std::deque<Continuation> replies_;
    std::thread thread_;
    bool running_ = false;   // the thread was started and not yet stopped
    bool stopping_ = false;  // post refuses; the loop leaves
};

}  // namespace aoc::marketplace
