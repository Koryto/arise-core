#pragma once

// A fork-join pool for the combat loop's per-connection phases (the load test's plan, docs/load-test.md): `run(n, job)`
// calls `job(i, worker)` once for every i in [0, n), spread over the pool's threads and the calling one, and returns
// when every call has. Whoever calls `run` holds whatever lock the phase needs; a job must not take it (the caller
// holds it until `run` returns, so a job that waits for it never ends).
//
// `worker` is 0 for the calling thread and 1 .. threads() for the pool's: a job that needs scratch space keeps one
// per worker. The i are handed out one at a time as threads come free, so a slow connection does not hold up the
// rest. A job that throws stops nothing else: every other call still runs, and the first exception is thrown from
// `run` once all have. With no threads at all, `run` calls every job in order on the calling thread.

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace aoc::util {

class TickWorkers {
public:
    using Job = std::function<void(size_t index, size_t worker)>;

    explicit TickWorkers(size_t threads);
    ~TickWorkers();
    TickWorkers(const TickWorkers&) = delete;
    TickWorkers& operator=(const TickWorkers&) = delete;

    size_t threads() const { return threads_.size(); }
    /// The calling thread and the pool's: how many workers a job's `worker` can name.
    size_t workers() const { return threads_.size() + 1; }

    void run(size_t count, const Job& job);

private:
    void serve(size_t worker);
    // Takes the next index of the current run and calls it, until none is left.
    void drain(size_t worker);

    std::vector<std::thread> threads_;
    std::mutex mu_;
    std::condition_variable wake_, done_;
    const Job* job_ = nullptr;
    size_t count_ = 0;
    size_t next_ = 0;        // the next index to hand out
    size_t finished_ = 0;    // calls that have returned
    uint64_t generation_ = 0;
    bool stopping_ = false;
    std::exception_ptr first_error_;
};

}  // namespace aoc::util
