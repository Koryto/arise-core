#include "features/guilds/storage/guild_progress_store.h"

#include "protocol/emit/guid_hex.h"

#include <spdlog/spdlog.h>

#include <exception>
#include <utility>

namespace aoc::storage::pg {

using aoc::protocol::emit::GuidHex;

GuildProgressStore::GuildProgressStore(const std::string& url, std::chrono::milliseconds interval) : writes_(url, 1), interval_(interval) {
    thread_ = std::thread([this] { run(); });
}

void GuildProgressStore::stop() {
    {
        std::lock_guard<std::mutex> lock(wake_mutex_);
        if (stopping_) return;
        stopping_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
    flush(true);
    const auto totals = stats();
    spdlog::info("[Guild] progress writer stopped: {} guilds in {} flushes, {} failed, {} left queued", totals.guilds_written, totals.flushes,
                 totals.failures, pending());
}

GuildProgressStore::Stats GuildProgressStore::stats() const { return {written_.load(), flushes_.load(), failures_.load()}; }

size_t GuildProgressStore::pending() const {
    std::lock_guard<std::mutex> lock(queue_mutex_);
    return pending_.size();
}

void GuildProgressStore::run() {
    std::unique_lock<std::mutex> lock(wake_mutex_);
    while (!stopping_) {
        if (wake_.wait_for(lock, interval_, [this] { return stopping_; })) break;
        lock.unlock();
        flush();
        lock.lock();
    }
}

GuildProgressStore::Snapshot GuildProgressStore::snapshot_of(const aoc::guilds::GuildRecord& guild) {
    return {guild.level, guild.xp, guild.skill_points_guild, guild.skill_points_utility, guild.capacity};
}

void GuildProgressStore::add(const aoc::guilds::GuildRecord& guild) {
    std::lock_guard<std::mutex> lock(queue_mutex_);
    pending_[GuidHex::format(guild.guid)] = snapshot_of(guild);
}

void GuildProgressStore::save_now(const aoc::guilds::GuildRecord& guild) {
    const auto guid = GuidHex::format(guild.guid);
    // After a flush in flight, and before the next one, so no older snapshot lands over this one.
    std::lock_guard<std::mutex> flushing(flush_mutex_);
    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        pending_.erase(guid);
    }
    const auto snapshot = snapshot_of(guild);
    std::string ranks = "{";
    for (const auto rank : guild.skill_ranks) ranks += (ranks.size() > 1 ? "," : "") + std::to_string(rank);
    // One call: the function writes the snapshot and replaces the skill ranks in its statement's transaction (migration 160).
    writes_.session().exec("select guild.progress_save($1, $2::smallint, $3::bigint, $4::integer, $5::integer, $6::integer, $7::numeric[])",
                           {guid, std::to_string(snapshot.level), std::to_string(snapshot.xp), std::to_string(snapshot.points_guild),
                            std::to_string(snapshot.points_utility), std::to_string(snapshot.capacity), ranks + "}"});
}

bool GuildProgressStore::flush(bool durable) {
    std::lock_guard<std::mutex> flushing(flush_mutex_);
    std::map<std::string, Snapshot> batch;
    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        batch.swap(pending_);
    }
    if (batch.empty()) return true;
    std::string guids = "{", levels = "{", xps = "{", guild_points = "{", utility_points = "{", capacities = "{";
    for (const auto& [guid, s] : batch) {
        const char* comma = guids.size() > 1 ? "," : "";
        guids += comma + guid;
        levels += comma + std::to_string(s.level);
        xps += comma + std::to_string(s.xp);
        guild_points += comma + std::to_string(s.points_guild);
        utility_points += comma + std::to_string(s.points_utility);
        capacities += comma + std::to_string(s.capacity);
    }
    for (auto* list : {&guids, &levels, &xps, &guild_points, &utility_points, &capacities}) *list += '}';
    try {
        auto session = writes_.session();
        // Local to this transaction, never the session's: save_now borrows the same session, and a skill purchase must stay written at once.
        Transaction transaction(session);
        session.exec(durable ? "set local synchronous_commit = on" : "set local synchronous_commit = off");
        // One statement whatever the number of guilds (guild.progress_flush, migration 160); a guild disbanded meanwhile matches no row.
        session.exec("select guild.progress_flush($1::text[], $2::smallint[], $3::bigint[], $4::integer[], $5::integer[], $6::integer[])",
                     {guids, levels, xps, guild_points, utility_points, capacities});
        transaction.commit();
    } catch (const std::exception& error) {
        failures_.fetch_add(1);
        spdlog::warn("[Guild] writing the progress of {} guilds failed, the snapshots stay queued: {}", batch.size(), error.what());
        std::lock_guard<std::mutex> lock(queue_mutex_);
        for (const auto& [guid, snapshot] : batch) pending_.emplace(guid, snapshot);  // a newer snapshot that arrived meanwhile wins
        return false;
    }
    written_.fetch_add(batch.size());
    flushes_.fetch_add(1);
    return true;
}

}  // namespace aoc::storage::pg
