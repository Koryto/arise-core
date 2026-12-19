// util/tick_workers.h: every index runs once, on a worker the pool names, and the pool is used again and again.
#include "util/tick_workers.h"

#include <atomic>
#include <chrono>
#include <cassert>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

int main() {
    // No threads: every job in order, on the calling thread as worker 0.
    {
        aoc::util::TickWorkers none(0);
        assert(none.threads() == 0 && none.workers() == 1);
        std::vector<size_t> order;
        none.run(5, [&](size_t i, size_t worker) { assert(worker == 0); order.push_back(i); });
        assert((order == std::vector<size_t>{0, 1, 2, 3, 4}));
        none.run(0, [&](size_t, size_t) { assert(false); });
    }
    // Four threads: each index exactly once, every worker id below workers(), more than one worker at work.
    {
        aoc::util::TickWorkers pool(4);
        assert(pool.workers() == 5);
        std::vector<std::atomic<int>> hits(1000);
        std::vector<std::atomic<int>> by_worker(pool.workers());
        // The first worker to take a job holds it until another worker has taken one (10 s at most), so `busy >= 2`
        // does not hang on how fast the pool threads wake: on a loaded Windows runner the calling thread once ran all
        // 1000 before any of them did.
        std::atomic<long> first{-1};
        std::atomic<bool> second{false};
        pool.run(hits.size(), [&](size_t i, size_t worker) {
            assert(worker < pool.workers());
            ++hits[i];
            ++by_worker[worker];
            long unclaimed = -1;
            first.compare_exchange_strong(unclaimed, static_cast<long>(worker));
            if (first != static_cast<long>(worker)) {
                second = true;
                return;
            }
            const auto give_up = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (!second && std::chrono::steady_clock::now() < give_up) std::this_thread::yield();
        });
        for (const auto& hit : hits) assert(hit == 1);
        int busy = 0;
        for (const auto& count : by_worker) busy += count > 0;
        assert(busy >= 2);
        // Used again: ten thousand small runs, none losing or doubling a job.
        std::atomic<long> total{0};
        for (int r = 0; r < 10000; ++r) pool.run(7, [&](size_t i, size_t) { total += static_cast<long>(i) + 1; });
        assert(total == 10000L * 28);
        // A job that throws: every other job still runs, and the first exception comes out of run.
        std::atomic<int> ran{0};
        bool thrown = false;
        try {
            pool.run(50, [&](size_t i, size_t) {
                ++ran;
                if (i == 7 || i == 30) throw std::runtime_error("job " + std::to_string(i));
            });
        } catch (const std::runtime_error&) {
            thrown = true;
        }
        assert(thrown && ran == 50);
        // And the pool still works after it.
        std::atomic<int> after{0};
        pool.run(20, [&](size_t, size_t) { ++after; });
        assert(after == 20);
    }
    std::cout << "test_tick_workers: all passed\n";
    return 0;
}
