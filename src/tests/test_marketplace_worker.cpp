#ifdef NDEBUG
#undef NDEBUG
#endif
// MarketplaceWorker (features/marketplace/net/marketplace_worker.h), no database: jobs run in the order posted; reads stop at
// 256 queued and jobs at 512, a write still goes in when the reads are full; stop() lets the running job finish and answers each
// queued one through its refused path, once; a throwing job answers through refused and the next job runs; drain() runs the
// continuations on the calling thread; start/stop repeat.
#include "features/marketplace/net/marketplace_worker.h"

#include <cassert>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using aoc::marketplace::MarketplaceWorker;
using Job = MarketplaceWorker::Job;

namespace {

Job make(std::string name, bool write, MarketplaceWorker::Body run, MarketplaceWorker::Body refused = nullptr) {
    Job j;
    j.name = std::move(name);
    j.is_write = write;
    j.run = std::move(run);
    j.refused = std::move(refused);
    return j;
}

Job noop(bool write) {
    return make("noop", write, [] { return MarketplaceWorker::Continuation{}; });
}

void fifo_order() {
    MarketplaceWorker w;
    std::vector<int> ran, answered;
    for (int i = 0; i < 5; ++i)
        assert(w.post(make("j", i % 2 == 1, [&, i] {
            ran.push_back(i);
            return MarketplaceWorker::Continuation([&, i] { answered.push_back(i); });
        })));
    assert(ran.empty());
    while (w.step()) {}
    assert((ran == std::vector<int>{0, 1, 2, 3, 4}));
    assert(answered.empty());
    assert(w.drain() == 5);
    assert((answered == std::vector<int>{0, 1, 2, 3, 4}));
    assert(w.drain() == 0);
    assert(!w.step());
}

void bounds() {
    MarketplaceWorker w;
    for (size_t i = 0; i < MarketplaceWorker::kMaxQueuedReads; ++i) assert(w.post(noop(false)));
    assert(!w.post(noop(false)));  // reads are full
    // a write is still accepted with the reads full, up to the total
    for (size_t i = MarketplaceWorker::kMaxQueuedReads; i < MarketplaceWorker::kMaxQueuedJobs; ++i) assert(w.post(noop(true)));
    assert(!w.post(noop(true)));  // the total is full
    assert(!w.post(noop(false)));
    // a refused post ran nothing and kept nothing
    int ran = 0;
    assert(!w.post(make("x", true, [&] { ++ran; return MarketplaceWorker::Continuation{}; })));
    assert(ran == 0);
    assert(w.step());  // the oldest is a read: one read slot and one total slot free
    assert(w.post(noop(false)));
    assert(!w.post(noop(true)));  // the total is full again
}

void bounds_slot_reuse() {
    MarketplaceWorker w;
    for (size_t i = 0; i < MarketplaceWorker::kMaxQueuedReads; ++i) assert(w.post(noop(false)));
    assert(!w.post(noop(false)));
    assert(w.step());
    assert(w.post(noop(false)));
    assert(!w.post(noop(false)));  // the freed slot is taken: the reads are full again
}

void throwing_job_then_next() {
    MarketplaceWorker w;
    int failed = 0, next = 0;
    assert(w.post(make("boom", true, []() -> MarketplaceWorker::Continuation { throw std::runtime_error("db"); },
                       [&] { return MarketplaceWorker::Continuation([&] { ++failed; }); })));
    assert(w.post(make("ok", true, [&] { return MarketplaceWorker::Continuation([&] { ++next; }); })));
    assert(w.step());
    assert(w.step());
    assert(w.drain() == 2);
    assert(failed == 1 && next == 1);

    // the same on the real thread: it survives
    MarketplaceWorker t;
    t.start();
    assert(t.post(make("boom", false, []() -> MarketplaceWorker::Continuation { throw 7; },
                       [&] { return MarketplaceWorker::Continuation([&] { ++failed; }); })));
    assert(t.post(make("ok", false, [&] { return MarketplaceWorker::Continuation([&] { ++next; }); })));
    for (int i = 0; i < 2000 && failed + next < 4; ++i) {
        t.drain();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    assert(failed == 2 && next == 2);
}

void drain_on_calling_thread() {
    MarketplaceWorker w;
    w.start();
    std::thread::id worker_id, drain_id;
    const std::thread::id me = std::this_thread::get_id();
    bool answered = false;
    assert(w.post(make("t", false, [&] {
        worker_id = std::this_thread::get_id();
        return MarketplaceWorker::Continuation([&] {
            drain_id = std::this_thread::get_id();
            answered = true;
        });
    })));
    for (int i = 0; i < 2000 && !answered; ++i) {
        w.drain();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    assert(answered);
    assert(worker_id != me);
    assert(drain_id == me);
}

void stop_with_queued_jobs() {
    MarketplaceWorker w;
    std::mutex m;
    std::condition_variable cv;
    bool started = false, release = false;
    int body_runs = 0, completed = 0, refused_b = 0, refused_c = 0, refused_running = 0;
    w.start();
    assert(w.post(make("running", true,
                       [&] {
                           std::unique_lock<std::mutex> lock(m);
                           started = true;
                           cv.notify_all();
                           cv.wait(lock, [&] { return release; });
                           ++body_runs;
                           return MarketplaceWorker::Continuation([&] { ++completed; });
                       },
                       [&] { return MarketplaceWorker::Continuation([&] { ++refused_running; }); })));
    assert(w.post(make("b", false, [&] { ++body_runs; return MarketplaceWorker::Continuation{}; },
                       [&] { return MarketplaceWorker::Continuation([&] { ++refused_b; }); })));
    assert(w.post(make("c", true, [&] { ++body_runs; return MarketplaceWorker::Continuation{}; },
                       [&] { return MarketplaceWorker::Continuation([&] { ++refused_c; }); })));
    {
        std::unique_lock<std::mutex> lock(m);
        cv.wait(lock, [&] { return started; });
    }
    std::thread stopper([&] { w.stop(); });
    // stop is waiting on the running job: posts are refused from now on
    for (int i = 0; i < 5000 && w.post(noop(false)); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    assert(!w.post(noop(false)));
    {
        std::lock_guard<std::mutex> lock(m);
        release = true;
    }
    cv.notify_all();
    stopper.join();
    assert(body_runs == 1);  // only the running one
    w.drain();
    assert(completed == 1 && refused_b == 1 && refused_c == 1 && refused_running == 0);
    assert(w.drain() == 0);  // each answered once
    w.stop();                // idempotent
    assert(!w.step());       // nothing was left queued
}

void start_stop_repeat() {
    MarketplaceWorker w;
    w.stop();
    w.stop();
    for (int round = 0; round < 3; ++round) {
        w.start();
        w.start();
        int answered = 0;
        assert(w.post(make("r", false, [&] { return MarketplaceWorker::Continuation([&] { ++answered; }); })));
        for (int i = 0; i < 2000 && answered == 0; ++i) {
            w.drain();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        assert(answered == 1);
        w.stop();
        w.stop();
        assert(!w.post(noop(false)));
    }
}

}  // namespace

int main() {
    fifo_order();
    bounds();
    bounds_slot_reuse();
    throwing_job_then_next();
    drain_on_calling_thread();
    stop_with_queued_jobs();
    start_stop_repeat();
    std::cout << "test_marketplace_worker: all passed\n";
    return 0;
}
