#include "features/nodes/storage/node_experience_store.h"

#include "features/nodes/data/node_experience.h"

#include <spdlog/spdlog.h>

#include <exception>
#include <stdexcept>
#include <string>
#include <utility>

namespace aoc::storage::pg {

NodeExperienceStore::NodeExperienceStore(Database& reads, const std::string& url, std::chrono::milliseconds interval)
    : reads_(reads), writes_(url, 1), interval_(interval) {
    thread_ = std::thread([this] { run(); });
}

void NodeExperienceStore::stop() {
    {
        std::lock_guard<std::mutex> lock(wake_mutex_);
        if (stopping_) return;
        stopping_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
    flush(true);
    const auto totals = stats();
    spdlog::info("[Nodes] experience writer stopped: {} nodes in {} flushes, {} failed, {} left queued",
                 totals.nodes_written, totals.flushes, totals.failures, pending());
}

NodeExperienceStore::Stats NodeExperienceStore::stats() const {
    return {written_.load(), flushes_.load(), failures_.load()};
}

size_t NodeExperienceStore::pending() const {
    std::lock_guard<std::mutex> lock(queue_mutex_);
    return pending_.size();
}

void NodeExperienceStore::run() {
    std::unique_lock<std::mutex> lock(wake_mutex_);
    while (!stopping_) {
        if (wake_.wait_for(lock, interval_, [this] { return stopping_; })) break;
        lock.unlock();
        flush();
        lock.lock();
    }
}

std::map<int64_t, int64_t> NodeExperienceStore::load_all() {
    auto session = reads_.session();
    std::map<int64_t, int64_t> out;
    const auto rows = session.exec("select node_guid, xp from node.node_experience");
    for (int row = 0; row < rows.rows(); ++row)
        out[static_cast<int64_t>(rows.identifier(row, 0))] = rows.integer(row, 1);
    return out;
}

void NodeExperienceStore::add(int64_t node, int64_t amount) {
    if (amount <= 0) throw std::invalid_argument("Node experience is only ever added to");
    std::lock_guard<std::mutex> lock(queue_mutex_);
    pending_[node] += amount;
}

void NodeExperienceStore::set(int64_t node, int64_t xp) {
    if (xp < 0) throw std::invalid_argument("Node experience cannot be negative");
    // After a flush in flight, and before the next one, so what was added before this is not added on top of it.
    std::lock_guard<std::mutex> flushing(flush_mutex_);
    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        pending_.erase(node);
    }
    auto session = writes_.session();
    session.exec("select node.experience_set($1::numeric, $2::bigint)",  // migration 177
                 {std::to_string(static_cast<uint64_t>(node)), std::to_string(xp)});
}

bool NodeExperienceStore::flush(bool durable) {
    std::lock_guard<std::mutex> flushing(flush_mutex_);
    std::map<int64_t, int64_t> batch;
    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        batch.swap(pending_);
    }
    if (batch.empty()) return true;
    std::string guids = "{", amounts = "{";
    for (const auto& [node, sum] : batch) {
        if (guids.size() > 1) { guids += ','; amounts += ','; }
        guids += std::to_string(static_cast<uint64_t>(node));
        amounts += std::to_string(sum);
    }
    guids += '}';
    amounts += '}';
    try {
        auto session = writes_.session();
        // Local to this transaction, never the session's: set() borrows the same session and must wait for the disk, as the
        // shutdown's durable flush does.
        Transaction transaction(session);
        session.exec(durable ? "set local synchronous_commit = on" : "set local synchronous_commit = off");
        // Migration 177: node.experience_add, one call whatever the number of nodes. The first row of a node is its sum kept at the cap; an existing
        // row adds in place and stays at the cap.
        session.exec(
            "select node.experience_add($1::numeric[], $2::bigint[], $3::bigint)",
            {guids, amounts, std::to_string(aoc::world::NodeExperience::kCap)});
        transaction.commit();
    } catch (const std::exception& error) {
        failures_.fetch_add(1);
        spdlog::warn("[Nodes] writing the experience of {} nodes failed, the sums stay queued: {}", batch.size(),
                     error.what());
        std::lock_guard<std::mutex> lock(queue_mutex_);
        for (const auto& [node, sum] : batch) pending_[node] += sum;
        return false;
    }
    written_.fetch_add(batch.size());
    flushes_.fetch_add(1);
    return true;
}

}  // namespace aoc::storage::pg
