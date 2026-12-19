// Holds the bodies of util/tick_workers.h; its file comment explains the pool.
#include "util/tick_workers.h"

namespace aoc::util {

TickWorkers::TickWorkers(size_t threads) {
    threads_.reserve(threads);
    for (size_t i = 0; i < threads; ++i) threads_.emplace_back([this, i] { serve(i + 1); });
}

TickWorkers::~TickWorkers() {
    {
        std::lock_guard<std::mutex> lock(mu_);
        stopping_ = true;
    }
    wake_.notify_all();
    for (auto& thread : threads_) thread.join();
}

void TickWorkers::drain(size_t worker) {
    std::unique_lock<std::mutex> lock(mu_);
    while (next_ < count_) {
        const size_t index = next_++;
        const Job* job = job_;
        lock.unlock();
        try {
            (*job)(index, worker);
        } catch (...) {
            std::lock_guard<std::mutex> error_lock(mu_);
            if (!first_error_) first_error_ = std::current_exception();
        }
        lock.lock();
        if (++finished_ == count_) done_.notify_all();
    }
}

void TickWorkers::serve(size_t worker) {
    uint64_t seen = 0;
    for (;;) {
        {
            std::unique_lock<std::mutex> lock(mu_);
            wake_.wait(lock, [&] { return stopping_ || generation_ != seen; });
            if (stopping_) return;
            seen = generation_;
        }
        drain(worker);
    }
}

void TickWorkers::run(size_t count, const Job& job) {
    if (count == 0) return;
    if (threads_.empty()) {
        for (size_t i = 0; i < count; ++i) job(i, 0);
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mu_);
        job_ = &job;
        count_ = count;
        next_ = 0;
        finished_ = 0;
        first_error_ = nullptr;
        ++generation_;
    }
    wake_.notify_all();
    drain(0);
    std::exception_ptr error;
    {
        std::unique_lock<std::mutex> lock(mu_);
        done_.wait(lock, [&] { return finished_ == count_; });
        // A pool thread woken late finds nothing left to take: `next_ == count_` until the next run sets it back.
        error = first_error_;
        first_error_ = nullptr;
        job_ = nullptr;
    }
    if (error) std::rethrow_exception(error);
}

}  // namespace aoc::util
