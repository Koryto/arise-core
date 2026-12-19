#include "features/players/storage/playtime_writer.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <exception>
#include <utility>

namespace aoc::storage::pg {

namespace {

// Matches PositionWriter's slow-write threshold (net/character/position_writer.cpp): warns when a playtime touch
// takes long enough that it would have visibly stalled the combat thread before this writer existed.
constexpr double kSlowTouchMs = 250.0;

}  // namespace

PlaytimeWriter::PlaytimeWriter(const std::string& database_url)
    : database_(std::make_unique<Database>(database_url, 1)),
      store_(std::make_unique<PlaytimeStore>(*database_)),
      touch_fn_([this](const std::vector<std::string>& ids) { store_->touch(ids); }) {
    worker_ = std::thread([this] { run(); });
}

PlaytimeWriter::PlaytimeWriter(TouchFn touch_fn)
    : touch_fn_(std::move(touch_fn)) {
    worker_ = std::thread([this] { run(); });
}

PlaytimeWriter::~PlaytimeWriter() {
    stop();
}

void PlaytimeWriter::submit(std::vector<std::string> character_ids) {
    if (character_ids.empty()) return;
    bool added = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_) return;
        for (auto& id : character_ids) {
            if (id.empty()) continue;
            pending_.insert(std::move(id));
            added = true;
        }
    }
    if (added) wake_.notify_one();
}

void PlaytimeWriter::submit_one(std::string character_id) {
    if (character_id.empty()) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_) return;
        pending_.insert(std::move(character_id));
    }
    wake_.notify_one();
}

void PlaytimeWriter::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_) return;
        stopping_ = true;
    }
    wake_.notify_all();
    if (worker_.joinable()) worker_.join();
    const auto totals = stats();
    spdlog::info("[Playtime] writer stopped: {} touches in {} batches, {} failed",
                 totals.characters_touched, totals.batches_written, totals.failures);
}

size_t PlaytimeWriter::pending() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return pending_.size();
}

PlaytimeWriter::Stats PlaytimeWriter::stats() const {
    return {
        batches_written_.load(std::memory_order_relaxed),
        characters_touched_.load(std::memory_order_relaxed),
        failures_.load(std::memory_order_relaxed),
    };
}

void PlaytimeWriter::run() {
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        wake_.wait(lock, [this] { return stopping_ || !pending_.empty(); });
        if (pending_.empty()) {
            // Only reachable when stopping_ is true and no work remains.
            break;
        }
        std::vector<std::string> batch;
        batch.reserve(pending_.size());
        for (const auto& id : pending_) batch.push_back(id);
        pending_.clear();
        lock.unlock();

        // Deterministic ordering keeps Postgres row-lock acquisition order consistent across concurrent sessions.
        std::sort(batch.begin(), batch.end());
        deliver(std::move(batch));

        lock.lock();
    }
}

void PlaytimeWriter::deliver(std::vector<std::string> batch) {
    if (batch.empty() || !touch_fn_) return;
    const auto started = std::chrono::steady_clock::now();
    try {
        touch_fn_(batch);
        batches_written_.fetch_add(1, std::memory_order_relaxed);
        characters_touched_.fetch_add(batch.size(), std::memory_order_relaxed);
        const double elapsed_ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        if (elapsed_ms >= kSlowTouchMs) {
            spdlog::warn("[Playtime] touched {} character(s) in {:.0f} ms", batch.size(), elapsed_ms);
        } else {
            spdlog::debug("[Playtime] touched {} character(s) in {:.1f} ms", batch.size(), elapsed_ms);
        }
    } catch (const std::exception& error) {
        // A database blip must not crash the writer or stall the server; the next heartbeat touches again.
        failures_.fetch_add(1, std::memory_order_relaxed);
        spdlog::warn("[Playtime] the heartbeat for {} character(s) could not be stored: {}",
                     batch.size(), error.what());
    }
}

}  // namespace aoc::storage::pg
