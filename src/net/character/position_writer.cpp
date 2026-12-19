#include "net/character/position_writer.h"

#include <fmt/format.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <exception>
#include <optional>
#include <utility>
#include <vector>

namespace aoc::net {

namespace {

// A Postgres array literal element: quoted, with the two characters that need a backslash.
void append_text(std::string& out, const std::string& value) {
    out += '"';
    for (const char c : value) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    out += '"';
}

// A write this slow is said as a warning: a player feels a stall of a quarter second. Chosen, not read.
constexpr double kSlowWriteMs = 250.0;

}  // namespace

PositionWriter::PositionWriter(const std::string& url, std::chrono::milliseconds interval)
    : database_(url, 1), interval_(interval) {
    thread_ = std::thread([this] { run(); });
}

void PositionWriter::stop() {
    {
        std::lock_guard<std::mutex> lock(wake_mutex_);
        if (stopping_) return;
        stopping_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
    flush_all(true);
    const auto totals = stats();
    spdlog::info("[Position] writer stopped: {} positions in {} flushes, {} failed, {} left queued",
                 totals.written, totals.flushes, totals.failures, queue_.size());
}

PositionWriter::Stats PositionWriter::stats() const {
    return {written_.load(), flushes_.load(), failures_.load()};
}

void PositionWriter::run() {
    std::unique_lock<std::mutex> lock(wake_mutex_);
    while (!stopping_) {
        if (wake_.wait_for(lock, interval_, [this] { return stopping_; })) break;
        lock.unlock();
        flush_all();
        lock.lock();
    }
}

bool PositionWriter::flush_all(bool durable) {
    std::lock_guard<std::mutex> lock(flush_mutex_);
    return write(queue_.take(), durable);
}

bool PositionWriter::flush_now(const std::string& id) {
    const auto asked = std::chrono::steady_clock::now();
    std::lock_guard<std::mutex> lock(flush_mutex_);
    const auto locked = std::chrono::steady_clock::now();
    auto entry = queue_.take_one(id);
    if (!entry) return true;
    QueuedPositions one;
    one.emplace(id, std::move(*entry));
    const bool ok = write(std::move(one), true);
    // Its callers wait for it on the game's own thread (a death's respawn point, a teleport): a slow one stalls every
    // player, so it says which wait it was (#1128).
    const auto ms = [](auto from, auto to) { return std::chrono::duration<double, std::milli>(to - from).count(); };
    if (const double total = ms(asked, std::chrono::steady_clock::now()); total >= kSlowWriteMs)
        spdlog::warn("[Position] storing {}'s position at once took {:.0f} ms, {:.0f} of them waiting for the write "
                     "in flight", id, total, ms(asked, locked));
    return ok;
}

bool PositionWriter::write(QueuedPositions batch, bool durable) {
    if (batch.empty()) return true;
    const auto began = std::chrono::steady_clock::now();
    std::string ids = "{", worlds = "{", xs = "{", ys = "{", zs = "{";
    for (const auto& [id, entry] : batch) {
        if (ids.size() > 1) { ids += ','; worlds += ','; xs += ','; ys += ','; zs += ','; }
        append_text(ids, id);
        append_text(worlds, entry.world);
        xs += fmt::format("{}", entry.position[0]);
        ys += fmt::format("{}", entry.position[1]);
        zs += fmt::format("{}", entry.position[2]);
    }
    for (auto* array : {&ids, &worlds, &xs, &ys, &zs}) *array += '}';
    try {
        auto session = database_.session();
        // The interval's batch may be lost to a crash for its last moments: the commit does not wait for the disk. Per
        // session, and a reconnect forgets it, so it is said every time. A durable write (logout, teleport, shutdown)
        // overrides it for its own transaction and waits for the disk.
        if (!durable) session.exec("set synchronous_commit = off");
        std::optional<storage::pg::Transaction> transaction;
        if (durable) {
            transaction.emplace(session);
            session.exec("set local synchronous_commit = on");
        }
        // player.character_positions_save drops a character deleted while its position was queued (migration 149).
        session.exec("select player.character_positions_save($1::text[], $2::text[], $3::float8[], $4::float8[], $5::float8[])",
                     {ids, worlds, xs, ys, zs});
        if (transaction) transaction->commit();
    } catch (const std::exception& error) {
        failures_.fetch_add(1);
        spdlog::warn("[Position] writing {} positions failed, they stay queued: {}", batch.size(), error.what());
        queue_.requeue(std::move(batch));
        return false;
    }
    written_.fetch_add(batch.size());
    flushes_.fetch_add(1);
    const double took = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
    if (took >= kSlowWriteMs)
        spdlog::warn("[Position] wrote {} positions in {:.0f} ms ({})", batch.size(), took,
                     durable ? "durable" : "the interval's batch");
    else
        spdlog::debug("[Position] wrote {} positions in {:.1f} ms", batch.size(), took);
    return true;
}

}  // namespace aoc::net
