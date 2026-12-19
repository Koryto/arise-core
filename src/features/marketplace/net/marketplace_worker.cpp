#include "features/marketplace/net/marketplace_worker.h"

#include <exception>
#include <spdlog/spdlog.h>
#include <vector>

namespace aoc::marketplace {

MarketplaceWorker::~MarketplaceWorker() { stop(); }

bool MarketplaceWorker::post(Job job) {
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (stopping_ || jobs_.size() >= kMaxQueuedJobs) return false;
        if (!job.is_write && queued_reads_ >= kMaxQueuedReads) return false;
        if (!job.is_write) ++queued_reads_;
        jobs_.push_back(std::move(job));
    }
    cv_.notify_one();
    return true;
}

bool MarketplaceWorker::step() {
    Job job;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (jobs_.empty()) return false;
        job = std::move(jobs_.front());
        jobs_.pop_front();
        if (!job.is_write) --queued_reads_;
    }
    run_job(job);
    return true;
}

void MarketplaceWorker::push_reply(Continuation reply) {
    if (!reply) return;
    std::lock_guard<std::mutex> lock(mu_);
    replies_.push_back(std::move(reply));
}

void MarketplaceWorker::run_job(Job& job) {
    Continuation reply;
    bool threw = false;
    try {
        if (job.run) reply = job.run();
    } catch (const std::exception& e) {
        spdlog::warn("[Marketplace] worker job '{}' threw ({}); its failure path answers", job.name, e.what());
        threw = true;
    } catch (...) {
        spdlog::warn("[Marketplace] worker job '{}' threw; its failure path answers", job.name);
        threw = true;
    }
    if (threw) {
        reply = nullptr;
        try {
            if (job.refused) reply = job.refused();
        } catch (...) {
            spdlog::warn("[Marketplace] worker job '{}': the failure path threw too", job.name);
        }
    }
    push_reply(std::move(reply));
}

void MarketplaceWorker::refuse_job(Job& job, const char* why) {
    spdlog::warn("[Marketplace] worker job '{}' refused: {}", job.name, why);
    Continuation reply;
    try {
        if (job.refused) reply = job.refused();
    } catch (...) {
        spdlog::warn("[Marketplace] worker job '{}': the refused path threw", job.name);
    }
    push_reply(std::move(reply));
}

size_t MarketplaceWorker::drain() {
    std::deque<Continuation> batch;
    {
        std::lock_guard<std::mutex> lock(mu_);
        batch.swap(replies_);
    }
    for (auto& c : batch) {
        try {
            c();
        } catch (const std::exception& e) {
            spdlog::warn("[Marketplace] a worker continuation threw: {}", e.what());
        } catch (...) {
            spdlog::warn("[Marketplace] a worker continuation threw");
        }
    }
    return batch.size();
}

void MarketplaceWorker::start() {
    std::lock_guard<std::mutex> lock(mu_);
    if (running_) return;
    running_ = true;
    stopping_ = false;
    thread_ = std::thread([this] { loop(); });
}

void MarketplaceWorker::loop() {
    for (;;) {
        Job job;
        {
            std::unique_lock<std::mutex> lock(mu_);
            cv_.wait(lock, [this] { return stopping_ || !jobs_.empty(); });
            if (stopping_) return;
            job = std::move(jobs_.front());
            jobs_.pop_front();
            if (!job.is_write) --queued_reads_;
        }
        run_job(job);
    }
}

void MarketplaceWorker::stop() {
    std::thread joinable;
    {
        std::lock_guard<std::mutex> lock(mu_);
        stopping_ = true;
        joinable = std::move(thread_);
        running_ = false;
    }
    cv_.notify_all();
    if (joinable.joinable()) joinable.join();
    // The thread is gone: what is still queued is answered here, on the stopping thread.
    std::vector<Job> left;
    {
        std::lock_guard<std::mutex> lock(mu_);
        for (auto& j : jobs_) left.push_back(std::move(j));
        jobs_.clear();
        queued_reads_ = 0;
    }
    for (auto& j : left) refuse_job(j, "the worker is stopping");
}

}  // namespace aoc::marketplace
